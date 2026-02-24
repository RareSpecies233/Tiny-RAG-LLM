#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

if ! command -v brew >/dev/null 2>&1; then
  echo "[ERROR] Homebrew 未安装，请先安装 Homebrew。"
  exit 1
fi

MISSING=()
for cmd in clang++ pkg-config; do
  if ! command -v "$cmd" >/dev/null 2>&1; then
    MISSING+=("$cmd")
  fi
done

if [ ${#MISSING[@]} -gt 0 ]; then
  echo "[ERROR] 缺少命令: ${MISSING[*]}"
  echo "可执行: brew install llvm pkg-config"
  exit 1
fi

for formula in crow nlohmann-json tinyxml2 libzip curl; do
  if ! brew list --versions "$formula" >/dev/null 2>&1; then
    echo "[INFO] 安装依赖: $formula"
    brew install "$formula"
  fi
done

if ! command -v pdftotext >/dev/null 2>&1; then
  echo "[INFO] 安装 PDF 解析工具 poppler (提供 pdftotext)"
  brew install poppler
fi

if ! command -v antiword >/dev/null 2>&1; then
  echo "[INFO] 安装 DOC 解析工具 antiword"
  brew install antiword
fi

mkdir -p bin uploads docs
[ -f uploads/metadata.json ] || echo '[]' > uploads/metadata.json

CXX="clang++"
CXXFLAGS=(
  -std=c++20
  -O2
  -Wall
  -Wextra
  -pedantic
  -Wno-nullability-extension
)

if [ -d /opt/homebrew/include ]; then
  CXXFLAGS+=( -I/opt/homebrew/include )
fi
if [ -d /usr/local/include ]; then
  CXXFLAGS+=( -I/usr/local/include )
fi

LDFLAGS=(
  -lzip
  -ltinyxml2
  -lcurl
)

if [ -d /opt/homebrew/lib ]; then
  LDFLAGS+=( -L/opt/homebrew/lib )
fi
if [ -d /usr/local/lib ]; then
  LDFLAGS+=( -L/usr/local/lib )
fi

set -x
"$CXX" "${CXXFLAGS[@]}" src/main.cpp -o bin/rag_backend_cpp "${LDFLAGS[@]}"
set +x

echo
echo "Build 完成: $SCRIPT_DIR/bin/rag_backend_cpp"
echo "运行方式:"
echo "  cd $SCRIPT_DIR"
echo "  ./bin/rag_backend_cpp"
