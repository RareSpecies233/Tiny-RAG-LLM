from typing import List, Literal, Optional

from pydantic import BaseModel, Field


class ChatMessage(BaseModel):
    role: Literal["user", "assistant", "system"]
    content: str


class ProviderConfig(BaseModel):
    base_url: str = Field(..., description="OpenAI-compatible base URL")
    api_key: str = Field(..., description="Provider API key")
    model: str = Field(..., description="Model name")
    temperature: float = Field(default=0.2, ge=0.0, le=2.0)


class IndexRequest(BaseModel):
    documents: List[str] = Field(default_factory=list)
    chunk_size: int = Field(default=500, ge=100, le=2000)
    overlap: int = Field(default=80, ge=0, le=500)


class IndexResponse(BaseModel):
    chunks: int


class DocumentMeta(BaseModel):
    id: str
    name: str
    size: int


class DocumentsResponse(BaseModel):
    documents: List[DocumentMeta] = Field(default_factory=list)


class UploadDocumentsResponse(BaseModel):
    uploaded: List[DocumentMeta] = Field(default_factory=list)
    chunks: int


class DeleteDocumentResponse(BaseModel):
    deleted_id: str
    chunks: int


class ChatRequest(BaseModel):
    question: str
    provider: ProviderConfig
    history: List[ChatMessage] = Field(default_factory=list)
    top_k: int = Field(default=4, ge=1, le=10)
    system_prompt: Optional[str] = None


class ChatResponse(BaseModel):
    answer: str
    contexts: List[str] = Field(default_factory=list)
