import math
import re
from collections import Counter
from dataclasses import dataclass
from typing import Dict, List, Tuple


TOKEN_RE = re.compile(r"[A-Za-z0-9_]+|[\u4e00-\u9fff]")


@dataclass
class ChunkDoc:
    text: str
    tokens: List[str]
    tf: Counter


class SimpleRAGStore:
    def __init__(self) -> None:
        self.docs: List[ChunkDoc] = []
        self.doc_freq: Dict[str, int] = {}
        self.avg_doc_len: float = 0.0

    def clear(self) -> None:
        self.docs.clear()
        self.doc_freq.clear()
        self.avg_doc_len = 0.0

    def _tokenize(self, text: str) -> List[str]:
        return TOKEN_RE.findall(text.lower())

    def _split_chunks(self, text: str, chunk_size: int, overlap: int) -> List[str]:
        text = text.strip()
        if not text:
            return []
        if len(text) <= chunk_size:
            return [text]

        step = max(1, chunk_size - overlap)
        chunks: List[str] = []
        start = 0
        while start < len(text):
            end = start + chunk_size
            piece = text[start:end].strip()
            if piece:
                chunks.append(piece)
            start += step
        return chunks

    def index_documents(self, documents: List[str], chunk_size: int = 500, overlap: int = 80) -> int:
        self.clear()

        for document in documents:
            for chunk in self._split_chunks(document, chunk_size, overlap):
                tokens = self._tokenize(chunk)
                if not tokens:
                    continue
                tf = Counter(tokens)
                self.docs.append(ChunkDoc(text=chunk, tokens=tokens, tf=tf))

        if not self.docs:
            return 0

        for doc in self.docs:
            unique_tokens = set(doc.tokens)
            for token in unique_tokens:
                self.doc_freq[token] = self.doc_freq.get(token, 0) + 1

        total_len = sum(len(doc.tokens) for doc in self.docs)
        self.avg_doc_len = total_len / len(self.docs)
        return len(self.docs)

    def _idf(self, token: str) -> float:
        n_docs = len(self.docs)
        freq = self.doc_freq.get(token, 0)
        return math.log(1 + (n_docs - freq + 0.5) / (freq + 0.5))

    def retrieve(self, query: str, top_k: int = 4) -> List[str]:
        if not self.docs:
            return []

        query_tokens = self._tokenize(query)
        if not query_tokens:
            return []

        k1 = 1.5
        b = 0.75

        scored: List[Tuple[int, float]] = []
        for idx, doc in enumerate(self.docs):
            score = 0.0
            doc_len = len(doc.tokens)
            for token in query_tokens:
                tf = doc.tf.get(token, 0)
                if tf == 0:
                    continue
                idf = self._idf(token)
                numerator = tf * (k1 + 1)
                denominator = tf + k1 * (1 - b + b * doc_len / max(self.avg_doc_len, 1e-6))
                score += idf * (numerator / denominator)
            if score > 0:
                scored.append((idx, score))

        if not scored:
            return []

        scored.sort(key=lambda item: item[1], reverse=True)
        return [self.docs[idx].text for idx, _ in scored[:top_k]]
