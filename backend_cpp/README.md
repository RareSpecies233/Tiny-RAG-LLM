# C++ 后端（独立于 Python）

该目录是 **完全独立** 的 C++ 版后端实现，接口与前端当前调用保持兼容：

服务框架优先使用：`Crow`（头文件库）。

- `GET /api/health`
- `GET /api/documents`
- `POST /api/documents/upload`
- `DELETE /api/documents/{document_id}`
- `POST /api/index`
- `POST /api/chat`

## 目录说明

- `src/main.cpp`：C++ 后端源码
- `buildmacOS.sh`：macOS 编译脚本（不使用 CMake）
- `docs/`：C++ 后端本地知识库目录（与 Python 后端分离）
- `uploads/`：C++ 后端上传文件目录和 `metadata.json`（与 Python 后端分离）
- `bin/rag_backend_cpp`：编译后可执行文件

## macOS 编译

```bash
cd backend_cpp
chmod +x buildmacOS.sh
./buildmacOS.sh
```

脚本会自动检查并安装 Homebrew 依赖：

- `crow`
- `nlohmann-json`
- `tinyxml2`
- `libzip`
- `curl`
- `poppler`（提供 `pdftotext`）
- `antiword`（用于 `.doc`）

## 运行

```bash
cd backend_cpp
./bin/rag_backend_cpp
```

默认监听：`http://127.0.0.1:8000`

## 前端对接

前端中将“后端地址”设置为：

`http://127.0.0.1:8000`

即可直接切换到 C++ 后端。

## 与 Python 后端分离说明

- Python 后端仍在 `backend/`
- C++ 后端在 `backend_cpp/`
- 两边的文档和上传数据目录分别独立，互不影响
