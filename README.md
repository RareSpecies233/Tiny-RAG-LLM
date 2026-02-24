# RAG 大模型对话系统（Vue3 + Python）

这是一个最小可用的 RAG 对话系统：
- 前端：Vue3 聊天界面
- 后端：FastAPI
- 模型：OpenAI 兼容云端 API（用户可自定义 `base_url`、`api_key`、`model`）
- 检索：本地 BM25（上传文档后自动分块并检索）

## 项目结构

- `frontend/`：Vue3 页面
- `backend/`：Python FastAPI 服务
- `backend/docs/`：可选本地文档（启动时自动索引 `.txt/.md`）

## 后端实现（已分离）

- Python 后端文档：`backend/`（沿用当前 README 的 Python 说明）
- C++ 后端文档：`backend_cpp/README.md`（独立构建与运行说明）

> Python 与 C++ 后端的文档目录和上传目录分别独立，互不影响。

## 1) 启动后端

```bash
cd backend
python -m venv .venv
# Windows:
.venv\Scripts\activate
pip install -r requirements.txt
uvicorn app.main:app --reload --port 8000
```

后端健康检查：
- `GET http://127.0.0.1:8000/api/health`

## 2) 启动前端

```bash
cd frontend
npm install
npm run dev
```

默认地址：
- 前端：`http://127.0.0.1:5173`
- 后端：`http://127.0.0.1:8000`

## 3) 使用方式

1. 在前端填写云端模型配置：
   - API Base URL（例如 `https://api.openai.com/v1`）
   - API Key
   - 模型名（例如 `gpt-4o-mini`）
2. 在“知识库（RAG）”上传文档（支持 `epub/pdf/doc/docx/txt` 及常见文本文件：`md/html/csv/json/xml/yaml` 等）。
3. 在文档列表中可查看已上传文档并删除不需要的文档。
4. 在聊天框输入问题并发送。
5. 页面会显示模型回答和命中的文档片段。

## API 简述

### GET `/api/documents`
返回已上传文档列表。

### POST `/api/documents/upload`
`multipart/form-data` 上传文档：
- 字段名：`files`
- 支持：`.epub`、`.pdf`、`.doc`、`.docx`、`.txt` 以及常见文本扩展名（`.md/.html/.csv/.json/.xml/.yaml` 等）

> 说明：`.doc`（旧版 Word）依赖系统安装 `antiword`。如果未安装，后端会提示该文件无法解析。

### DELETE `/api/documents/{document_id}`
删除指定文档，并自动重建索引。

### POST `/api/index`（兼容保留）
仍支持通过 JSON 直接索引文本数组（调试用途）。

### POST `/api/chat`
请求体：
```json
{
  "question": "问题",
  "history": [{ "role": "user", "content": "..." }],
  "top_k": 4,
  "system_prompt": "可选",
  "provider": {
    "base_url": "https://api.openai.com/v1",
    "api_key": "sk-...",
    "model": "gpt-4o-mini",
    "temperature": 0.2
  }
}
```
