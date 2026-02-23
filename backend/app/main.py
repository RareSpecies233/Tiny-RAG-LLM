import json
import mimetypes
import re
import subprocess
import uuid
from html import unescape
from io import BytesIO
from pathlib import Path, PurePosixPath
from typing import List
from xml.etree import ElementTree as ET
from zipfile import ZipFile

from dotenv import load_dotenv
from fastapi import FastAPI, File, HTTPException, UploadFile
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel

try:
    from docx import Document
except Exception:
    Document = None

try:
    from pypdf import PdfReader
except Exception:
    PdfReader = None

from .llm_client import chat_completion
from .rag import SimpleRAGStore
from .schemas import (
    ChatMessage,
    ChatRequest,
    ChatResponse,
    DeleteDocumentResponse,
    DocumentMeta,
    DocumentsResponse,
    IndexRequest,
    IndexResponse,
    UploadDocumentsResponse,
)

load_dotenv()

app = FastAPI(title="RAG Chat Backend")
rag_store = SimpleRAGStore()

TEXT_EXTENSIONS = {
    ".txt",
    ".md",
    ".markdown",
    ".html",
    ".htm",
    ".csv",
    ".tsv",
    ".json",
    ".jsonl",
    ".xml",
    ".yaml",
    ".yml",
    ".ini",
    ".cfg",
    ".conf",
    ".log",
    ".rst",
    ".sql",
    ".py",
    ".js",
    ".ts",
    ".java",
    ".c",
    ".cpp",
    ".go",
    ".rs",
    ".sh",
}
ALLOWED_EXTENSIONS = TEXT_EXTENSIONS | {".pdf", ".doc", ".docx", ".epub"}

app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],
    allow_credentials=True,
    allow_methods=["*"],
    allow_headers=["*"],
)


def load_local_documents() -> List[str]:
    docs_dir = Path(__file__).resolve().parent.parent / "docs"
    if not docs_dir.exists():
        return []

    documents: List[str] = []
    for file in docs_dir.rglob("*"):
        if not file.is_file():
            continue
        if not is_supported_file(file):
            continue

        text = extract_text_from_path(file)
        if text.strip():
            documents.append(text)
    return documents


def _decode_text_bytes(raw_bytes: bytes) -> str:
    for encoding in ("utf-8", "utf-8-sig", "gb18030", "gbk", "big5", "latin-1"):
        try:
            return raw_bytes.decode(encoding)
        except UnicodeDecodeError:
            continue
    return raw_bytes.decode("utf-8", errors="ignore")


def extract_text_from_pdf(raw_bytes: bytes) -> str:
    if PdfReader is None:
        raise ValueError("缺少 PDF 解析依赖，请安装 pypdf")
    reader = PdfReader(BytesIO(raw_bytes))
    pages: List[str] = []
    for page in reader.pages:
        pages.append(page.extract_text() or "")
    return "\n".join(pages).strip()


def extract_text_from_docx(raw_bytes: bytes) -> str:
    if Document is None:
        raise ValueError("缺少 DOCX 解析依赖，请安装 python-docx")
    doc = Document(BytesIO(raw_bytes))
    lines = [p.text for p in doc.paragraphs if p.text and p.text.strip()]
    return "\n".join(lines).strip()


def extract_text_from_doc(path: Path) -> str:
    antiword = shutil_which("antiword")
    if antiword is None:
        raise ValueError("DOC 需系统安装 antiword 才能解析")

    result = subprocess.run(
        [antiword, str(path)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if result.returncode != 0:
        detail = result.stderr.decode("utf-8", errors="ignore").strip()
        raise ValueError(f"DOC 解析失败: {detail or 'antiword 执行异常'}")
    return result.stdout.decode("utf-8", errors="ignore").strip()


def _strip_markup_to_text(markup: str) -> str:
    text = re.sub(r"<script[\s\S]*?</script>", " ", markup, flags=re.IGNORECASE)
    text = re.sub(r"<style[\s\S]*?</style>", " ", text, flags=re.IGNORECASE)
    text = re.sub(r"<[^>]+>", " ", text)
    text = unescape(text)
    text = re.sub(r"[ \t\r\f\v]+", " ", text)
    text = re.sub(r"\n{3,}", "\n\n", text)
    return text.strip()


def _normalize_zip_path(base: str, relative_path: str) -> str:
    base_parent = PurePosixPath(base).parent
    normalized = (base_parent / relative_path).as_posix()
    while normalized.startswith("./"):
        normalized = normalized[2:]
    return normalized


def extract_text_from_epub(path: Path) -> str:
    with ZipFile(path) as epub_zip:
        try:
            container_xml = epub_zip.read("META-INF/container.xml")
        except KeyError as exc:
            raise ValueError("EPUB 缺少 META-INF/container.xml") from exc

        container_root = ET.fromstring(container_xml)
        rootfile_el = container_root.find(".//{*}rootfile")
        if rootfile_el is None:
            raise ValueError("EPUB 缺少 rootfile 信息")

        opf_path = rootfile_el.attrib.get("full-path", "")
        if not opf_path:
            raise ValueError("EPUB rootfile 路径为空")

        try:
            opf_xml = epub_zip.read(opf_path)
        except KeyError as exc:
            raise ValueError("EPUB OPF 文件不存在") from exc

        opf_root = ET.fromstring(opf_xml)

        manifest_by_id: dict[str, str] = {}
        for item in opf_root.findall(".//{*}manifest/{*}item"):
            item_id = item.attrib.get("id")
            href = item.attrib.get("href")
            if item_id and href:
                manifest_by_id[item_id] = _normalize_zip_path(opf_path, href)

        spine_paths: List[str] = []
        for itemref in opf_root.findall(".//{*}spine/{*}itemref"):
            ref_id = itemref.attrib.get("idref")
            if ref_id and ref_id in manifest_by_id:
                spine_paths.append(manifest_by_id[ref_id])

        if not spine_paths:
            for info in epub_zip.infolist():
                lower_name = info.filename.lower()
                if lower_name.endswith((".xhtml", ".html", ".htm")):
                    spine_paths.append(info.filename)

        text_parts: List[str] = []
        for internal_path in spine_paths:
            try:
                markup = epub_zip.read(internal_path).decode("utf-8", errors="ignore")
            except KeyError:
                continue
            body_text = _strip_markup_to_text(markup)
            if body_text:
                text_parts.append(body_text)

        if not text_parts:
            raise ValueError("EPUB 未提取到可用文本")

        return "\n\n".join(text_parts).strip()


def looks_like_text_file(path: Path) -> bool:
    mime_type, _ = mimetypes.guess_type(str(path))
    if mime_type and mime_type.startswith("text/"):
        return True
    return path.suffix.lower() in TEXT_EXTENSIONS


def is_supported_file(path: Path) -> bool:
    return path.suffix.lower() in ALLOWED_EXTENSIONS or looks_like_text_file(path)


def shutil_which(cmd: str) -> str | None:
    import shutil

    return shutil.which(cmd)


def extract_text_from_path(path: Path) -> str:
    suffix = path.suffix.lower()
    raw_bytes = path.read_bytes()

    if suffix == ".pdf":
        return extract_text_from_pdf(raw_bytes)
    if suffix == ".docx":
        return extract_text_from_docx(raw_bytes)
    if suffix == ".doc":
        return extract_text_from_doc(path)
    if suffix == ".epub":
        return extract_text_from_epub(path)

    if looks_like_text_file(path):
        return _decode_text_bytes(raw_bytes)

    raise ValueError(f"不支持的文件类型: {path.name}")


def get_uploads_dir() -> Path:
    uploads_dir = Path(__file__).resolve().parent.parent / "uploads"
    uploads_dir.mkdir(parents=True, exist_ok=True)
    return uploads_dir


def _safe_filename(name: str) -> str:
    sanitized = re.sub(r"[^\w\-.\u4e00-\u9fff]+", "_", name.strip())
    return sanitized or "document"


class StoredDocument(BaseModel):
    id: str
    name: str
    path: str
    size: int


def _meta_file_path() -> Path:
    return get_uploads_dir() / "metadata.json"


def load_stored_documents() -> List[StoredDocument]:
    meta_file = _meta_file_path()
    if not meta_file.exists():
        return []

    try:
        return [
            StoredDocument.model_validate(item)
            for item in json.loads(meta_file.read_text(encoding="utf-8"))
        ]
    except Exception:
        return []


def save_stored_documents(documents: List[StoredDocument]) -> None:
    meta_file = _meta_file_path()
    payload = [doc.model_dump() for doc in documents]
    meta_file.write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")


def rebuild_index_from_stored_documents() -> int:
    documents = load_stored_documents()
    all_contents: List[str] = load_local_documents()
    for doc in documents:
        path = Path(doc.path)
        if not path.exists():
            continue

        try:
            text = extract_text_from_path(path)
            if text.strip():
                all_contents.append(text)
        except Exception:
            continue

    return rag_store.index_documents(all_contents)


@app.on_event("startup")
def startup_index() -> None:
    rebuild_index_from_stored_documents()


@app.get("/api/health")
def health() -> dict:
    return {
        "status": "ok",
        "chunks": len(rag_store.docs),
        "documents": len(load_stored_documents()),
    }


@app.get("/api/documents", response_model=DocumentsResponse)
def list_documents() -> DocumentsResponse:
    docs = load_stored_documents()
    return DocumentsResponse(
        documents=[DocumentMeta(id=doc.id, name=doc.name, size=doc.size) for doc in docs]
    )


@app.post("/api/documents/upload", response_model=UploadDocumentsResponse)
async def upload_documents(files: List[UploadFile] = File(...)) -> UploadDocumentsResponse:
    if not files:
        raise HTTPException(status_code=400, detail="请至少上传一个文件")

    uploads_dir = get_uploads_dir()
    stored_docs = load_stored_documents()
    uploaded: List[DocumentMeta] = []

    for upload in files:
        file_name = upload.filename or ""
        suffix = Path(file_name).suffix.lower()
        guessed_mime, _ = mimetypes.guess_type(file_name)
        is_text_mime = bool(guessed_mime and guessed_mime.startswith("text/"))
        if suffix not in ALLOWED_EXTENSIONS and not is_text_mime:
            raise HTTPException(status_code=400, detail=f"不支持的文件类型: {upload.filename}")

        content = await upload.read()
        if not content:
            continue

        doc_id = uuid.uuid4().hex
        safe_name = _safe_filename(Path(file_name or f"{doc_id}.txt").name)
        save_path = uploads_dir / f"{doc_id}_{safe_name}"
        save_path.write_bytes(content)

        try:
            parsed_text = extract_text_from_path(save_path)
        except Exception as exc:
            save_path.unlink(missing_ok=True)
            raise HTTPException(status_code=400, detail=f"文件无法解析: {file_name}，{exc}") from exc

        if not parsed_text.strip():
            save_path.unlink(missing_ok=True)
            raise HTTPException(status_code=400, detail=f"文件内容为空或无法提取文本: {file_name}")

        item = StoredDocument(
            id=doc_id,
            name=file_name or safe_name,
            path=str(save_path),
            size=len(content),
        )
        stored_docs.append(item)
        uploaded.append(DocumentMeta(id=item.id, name=item.name, size=item.size))

    save_stored_documents(stored_docs)
    chunks = rebuild_index_from_stored_documents()
    return UploadDocumentsResponse(uploaded=uploaded, chunks=chunks)


@app.delete("/api/documents/{document_id}", response_model=DeleteDocumentResponse)
def delete_document(document_id: str) -> DeleteDocumentResponse:
    docs = load_stored_documents()
    target = next((doc for doc in docs if doc.id == document_id), None)
    if target is None:
        raise HTTPException(status_code=404, detail="文档不存在")

    path = Path(target.path)
    if path.exists():
        path.unlink()

    docs = [doc for doc in docs if doc.id != document_id]
    save_stored_documents(docs)
    chunks = rebuild_index_from_stored_documents()
    return DeleteDocumentResponse(deleted_id=document_id, chunks=chunks)


@app.post("/api/index", response_model=IndexResponse)
def index_docs(request: IndexRequest) -> IndexResponse:
    chunks = rag_store.index_documents(
        request.documents,
        chunk_size=request.chunk_size,
        overlap=request.overlap,
    )
    return IndexResponse(chunks=chunks)


@app.post("/api/chat", response_model=ChatResponse)
async def chat(request: ChatRequest) -> ChatResponse:
    contexts = rag_store.retrieve(request.question, top_k=request.top_k)

    context_block = "\n\n".join(
        f"[文档片段 {idx + 1}]\n{ctx}" for idx, ctx in enumerate(contexts)
    )

    system_prompt = request.system_prompt or "你是一个检索增强问答助手。"
    if context_block:
        system_prompt = (
            system_prompt
            + "\n请优先依据提供的文档片段回答。如果文档中没有信息，请明确说明。"
            + f"\n\n{context_block}"
        )

    messages: List[ChatMessage] = [ChatMessage(role="system", content=system_prompt)]
    messages.extend(request.history)
    messages.append(ChatMessage(role="user", content=request.question))

    try:
        answer = await chat_completion(request.provider, messages)
    except Exception as exc:
        raise HTTPException(status_code=500, detail=f"模型调用失败: {exc}") from exc

    return ChatResponse(answer=answer, contexts=contexts)
