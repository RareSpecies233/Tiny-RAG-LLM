<script setup>
import { onMounted, ref } from 'vue'

const backendUrl = ref('http://127.0.0.1:8000')
const baseUrl = ref('https://api.openai.com/v1')
const apiKey = ref('')
const model = ref('gpt-4o-mini')
const systemPrompt = ref('你是一个有帮助的中文助手。')

const selectedFiles = ref([])
const documents = ref([])
const chunks = ref(0)
const question = ref('')
const loading = ref(false)
const uploading = ref(false)
const deletingId = ref('')
const contexts = ref([])

const messages = ref([
  {
    role: 'assistant',
    content: '你好，我是一个支持 RAG 的对话助手。请先上传知识库文档，再开始提问。'
  }
])

function formatSize(size) {
  if (size < 1024) return `${size} B`
  if (size < 1024 * 1024) return `${(size / 1024).toFixed(1)} KB`
  return `${(size / (1024 * 1024)).toFixed(1)} MB`
}

async function refreshDocuments() {
  try {
    const res = await fetch(`${backendUrl.value}/api/documents`)
    if (!res.ok) {
      throw new Error(await res.text())
    }
    const data = await res.json()
    documents.value = data.documents || []

    const health = await fetch(`${backendUrl.value}/api/health`)
    if (health.ok) {
      const healthData = await health.json()
      chunks.value = healthData.chunks || 0
    }
  } catch (error) {
    alert(`读取文档列表失败：${error.message || error}`)
  }
}

function onFileChange(event) {
  selectedFiles.value = Array.from(event.target.files || [])
}

async function uploadDocuments() {
  if (!selectedFiles.value.length) {
    alert('请先选择文档文件')
    return
  }

  uploading.value = true
  try {
    const formData = new FormData()
    selectedFiles.value.forEach((file) => formData.append('files', file))

    const res = await fetch(`${backendUrl.value}/api/documents/upload`, {
      method: 'POST',
      body: formData
    })

    if (!res.ok) {
      const err = await res.text()
      throw new Error(err)
    }

    const data = await res.json()
    chunks.value = data.chunks || 0
    selectedFiles.value = []
    const fileInput = document.getElementById('doc-upload-input')
    if (fileInput) fileInput.value = ''
    await refreshDocuments()
    alert(`上传成功：${(data.uploaded || []).length} 个文件，当前 ${chunks.value} 个片段`)
  } catch (error) {
    alert(`上传失败：${error.message || error}`)
  } finally {
    uploading.value = false
  }
}

async function deleteDocument(docId) {
  deletingId.value = docId
  try {
    const res = await fetch(`${backendUrl.value}/api/documents/${docId}`, {
      method: 'DELETE'
    })

    if (!res.ok) {
      const err = await res.text()
      throw new Error(err)
    }

    const data = await res.json()
    chunks.value = data.chunks || 0
    await refreshDocuments()
  } catch (error) {
    alert(`删除失败：${error.message || error}`)
  } finally {
    deletingId.value = ''
  }
}

async function sendMessage() {
  const text = question.value.trim()
  if (!text || loading.value) return
  if (!apiKey.value.trim()) {
    alert('请先填写云端 API Key')
    return
  }

  messages.value.push({ role: 'user', content: text })
  question.value = ''
  loading.value = true

  const history = messages.value
    .filter((m) => m.role === 'user' || m.role === 'assistant')
    .slice(-10)
    .map((m) => ({ role: m.role, content: m.content }))

  try {
    const res = await fetch(`${backendUrl.value}/api/chat`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        question: text,
        history,
        top_k: 4,
        system_prompt: systemPrompt.value,
        provider: {
          base_url: baseUrl.value,
          api_key: apiKey.value,
          model: model.value,
          temperature: 0.2
        }
      })
    })

    if (!res.ok) {
      const err = await res.text()
      throw new Error(err)
    }

    const data = await res.json()
    contexts.value = data.contexts || []
    messages.value.push({ role: 'assistant', content: data.answer || '模型未返回内容' })
  } catch (error) {
    messages.value.push({ role: 'assistant', content: `请求失败：${error.message || error}` })
  } finally {
    loading.value = false
  }
}

onMounted(() => {
  refreshDocuments()
})
</script>

<template>
  <div class="container">
    <h1>RAG 大模型对话系统</h1>

    <section class="panel">
      <h2>模型配置（可自定义）</h2>
      <div class="grid">
        <label>
          后端地址
          <input v-model="backendUrl" placeholder="http://127.0.0.1:8000" />
        </label>
        <label>
          API Base URL
          <input v-model="baseUrl" placeholder="https://api.openai.com/v1" />
        </label>
        <label>
          API Key
          <input v-model="apiKey" type="password" placeholder="sk-..." />
        </label>
        <label>
          模型名
          <input v-model="model" placeholder="gpt-4o-mini" />
        </label>
      </div>
      <label>
        系统提示词
        <textarea v-model="systemPrompt" rows="2" />
      </label>
    </section>

    <section class="panel">
      <h2>知识库（RAG）</h2>
      <div class="kb-actions">
        <input
          id="doc-upload-input"
          type="file"
          accept=".epub,.pdf,.doc,.docx,.txt,.md,.markdown,.html,.htm,.csv,.tsv,.json,.jsonl,.xml,.yaml,.yml,.ini,.cfg,.conf,.log,.rst,.sql,.py,.js,.ts,.java,.c,.cpp,.go,.rs,.sh"
          multiple
          @change="onFileChange"
        />
        <button :disabled="uploading" @click="uploadDocuments">
          {{ uploading ? '上传中...' : '上传文档' }}
        </button>
      </div>
      <p class="hint">支持 EPUB/PDF/DOC/DOCX/TXT 及常见文本文件（MD/HTML/CSV/JSON/XML/YAML 等），当前索引片段：{{ chunks }}</p>

      <div class="doc-list">
        <div v-if="!documents.length" class="doc-item empty">暂无上传文档</div>
        <div v-for="doc in documents" :key="doc.id" class="doc-item">
          <div>
            <div class="doc-name">{{ doc.name }}</div>
            <div class="doc-size">{{ formatSize(doc.size) }}</div>
          </div>
          <button
            class="danger-btn"
            :disabled="deletingId === doc.id"
            @click="deleteDocument(doc.id)"
          >
            {{ deletingId === doc.id ? '删除中...' : '删除' }}
          </button>
        </div>
      </div>

      <button class="secondary-btn" @click="refreshDocuments">
        刷新列表
      </button>
    </section>

    <section class="panel">
      <h2>聊天</h2>
      <div class="chat-box">
        <div
          v-for="(msg, idx) in messages"
          :key="idx"
          class="msg"
          :class="msg.role"
        >
          <b>{{ msg.role === 'user' ? '你' : '助手' }}：</b>{{ msg.content }}
        </div>
      </div>

      <div class="input-row">
        <input
          v-model="question"
          placeholder="输入你的问题"
          @keyup.enter="sendMessage"
        />
        <button :disabled="loading" @click="sendMessage">
          {{ loading ? '发送中...' : '发送' }}
        </button>
      </div>

      <div v-if="contexts.length" class="context-box">
        <h3>命中上下文</h3>
        <ol>
          <li v-for="(ctx, idx) in contexts" :key="idx">{{ ctx }}</li>
        </ol>
      </div>
    </section>
  </div>
</template>
