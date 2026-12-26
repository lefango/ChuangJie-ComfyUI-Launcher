import { useEffect, useMemo, useRef, useState } from "react"
import { AnimatePresence, motion } from "motion/react"
import {
  AlertCircle,
  Check,
  CheckCircle2,
  ChevronsUpDown,
  Copy,
  Image as ImageIcon,
  LayoutTemplate,
  MessageSquareText,
  PanelLeft,
  PanelLeftClose,
  Plus,
  Send,
  Trash2,
  X,
} from "lucide-react"
import { Popover as PopoverPrimitive } from "radix-ui"
import assistantMarkUrl from "../../assets/ai-assistant.svg"
import { PresenceDialog } from "../../components/motion"
import { Button } from "../../components/ui/button"
import { useReducedMotion } from "../../components/useMotionPreference"
import type { MaterialItem } from "../materials/storage"
import { MaterialPickerDialog } from "./MaterialPickerDialog"
import { TemplateDialog } from "./TemplateDialog"
import "./agent-dialogs.css"
import { chatAi, useAiConfigs, type AiChatMessage, type AiModelConfig } from "../settings/ai-client"
import { usePageVisibility } from "../versions/parts"
import { loadPromptTemplates, savePromptTemplates, type PromptTemplate } from "./template-storage"

type AgentMessage = { id: string; role: "user" | "assistant" | "error"; content: string; createdAt: number }
type AgentConversation = { id: string; title: string; messages: AgentMessage[]; createdAt: number; updatedAt: number }
type AgentWorkspace = { conversations: AgentConversation[]; activeId: string }
type AgentStats = {
  conversationId: string
  tokens: number
  elapsedMs: number
  tokensPerSecond: number
  estimated: boolean
}

const workspaceStorageKey = "chuangjie.agents.workspace.v1"

function normalizeTimestamp(value: unknown, fallback: number) {
  const parsed = typeof value === "number" ? value : Number(value)
  return Number.isFinite(parsed) && parsed > 0 ? parsed : fallback
}

function normalizeMessage(value: unknown): AgentMessage | null {
  if (!value || typeof value !== "object" || Array.isArray(value)) return null
  const raw = value as Record<string, unknown>
  const role = raw.role
  if (role !== "user" && role !== "assistant" && role !== "error") return null
  const content = typeof raw.content === "string" ? raw.content.trim() : ""
  if (!content) return null
  const createdAt = normalizeTimestamp(raw.createdAt, Date.now())
  const id = typeof raw.id === "string" && raw.id ? raw.id : crypto.randomUUID()
  return { id, role, content, createdAt }
}

function normalizeConversation(value: unknown): AgentConversation | null {
  if (!value || typeof value !== "object" || Array.isArray(value)) return null
  const raw = value as Record<string, unknown>
  const messages = Array.isArray(raw.messages)
    ? raw.messages.map(normalizeMessage).filter((message): message is AgentMessage => message !== null)
    : []
  if (!messages.length) return null
  const createdAt = normalizeTimestamp(raw.createdAt, messages[0].createdAt)
  const updatedAt = Math.max(normalizeTimestamp(raw.updatedAt, createdAt), messages[messages.length - 1].createdAt)
  const firstPrompt = messages.find(message => message.role === "user")?.content ?? "新对话"
  const title = typeof raw.title === "string" && raw.title.trim() ? raw.title.trim() : conversationTitle(firstPrompt)
  const id = typeof raw.id === "string" && raw.id ? raw.id : crypto.randomUUID()
  return { id, title, messages, createdAt, updatedAt }
}

function loadWorkspace(): AgentWorkspace {
  try {
    const raw = localStorage.getItem(workspaceStorageKey)
    if (!raw) return { conversations: [], activeId: "" }
    const parsed = JSON.parse(raw) as Record<string, unknown>
    const conversations = Array.isArray(parsed.conversations)
      ? parsed.conversations
          .map(normalizeConversation)
          .filter((conversation): conversation is AgentConversation => conversation !== null)
          .sort((a, b) => b.updatedAt - a.updatedAt)
      : []
    const requestedId = typeof parsed.activeId === "string" ? parsed.activeId : ""
    const activeId = conversations.some(conversation => conversation.id === requestedId) ? requestedId : ""
    return { conversations, activeId }
  } catch {
    return { conversations: [], activeId: "" }
  }
}

function conversationTitle(text: string) {
  const normalized = text.replace(/\s+/g, " ").trim()
  if (!normalized) return "新对话"
  return normalized.length > 30 ? `${normalized.slice(0, 30)}…` : normalized
}

function modelName(config: AiModelConfig | null) {
  if (!config) return "未连接模型"
  return config.name.trim() || config.model.trim() || "在线模型"
}

function errorText(error: unknown) {
  return error instanceof Error ? error.message : String(error || "未知错误")
}

function startOfDay(timestamp: number) {
  const date = new Date(timestamp)
  return new Date(date.getFullYear(), date.getMonth(), date.getDate()).getTime()
}

function dayLabel(timestamp: number, now = Date.now()) {
  const today = startOfDay(now)
  if (timestamp >= today) return "今天"
  if (timestamp >= today - 86_400_000) return "昨天"
  return new Intl.DateTimeFormat("zh-CN", { month: "long", day: "numeric" }).format(new Date(timestamp))
}

function AssistantMark({ size = 24 }: { size?: number }) {
  return <span className="agents-assistant-mark" aria-hidden style={{
    width: size,
    height: size,
    maskImage: `url("${assistantMarkUrl}")`,
    WebkitMaskImage: `url("${assistantMarkUrl}")`,
  }} />
}

export function AgentsPage({ navigate }: { navigate: (route: string) => void }) {
  const { root: pageRoot, active: pageActive } = usePageVisibility("agents")
  const [initialWorkspace] = useState(loadWorkspace)
  const [conversations, setConversations] = useState(initialWorkspace.conversations)
  const [activeId, setActiveId] = useState(initialWorkspace.activeId)
  const [sidebarOpen, setSidebarOpen] = useState(() =>
    typeof window === "undefined" ? true : window.matchMedia("(min-width: 901px)").matches,
  )
  useEffect(() => {
    const desktop = window.matchMedia("(min-width: 901px)")
    function syncSidebar() { setSidebarOpen(desktop.matches) }
    desktop.addEventListener("change", syncSidebar)
    return () => desktop.removeEventListener("change", syncSidebar)
  }, [])
  const [pickerOpen, setPickerOpen] = useState(false)
  const [templatesOpen, setTemplatesOpen] = useState(false)
  const [modelMenuOpen, setModelMenuOpen] = useState(false)
  const [deleteTarget, setDeleteTarget] = useState<AgentConversation | null>(null)
  const [selected, setSelected] = useState<MaterialItem[]>([])
  const [promptTemplates, setPromptTemplates] = useState(loadPromptTemplates)
  const [selectedTemplateId, setSelectedTemplateId] = useState("")
  const [modelId, setModelId] = useState("")
  const [draft, setDraft] = useState("")
  const [pendingId, setPendingId] = useState("")
  const [stats, setStats] = useState<AgentStats | null>(null)
  const [copiedId, setCopiedId] = useState("")
  const activeIdRef = useRef(activeId)
  const threadRef = useRef<HTMLDivElement>(null)
  const inputRef = useRef<HTMLTextAreaElement>(null)
  const copyTimer = useRef<number | undefined>(undefined)
  const reduced = useReducedMotion()
  const { configs, defaultId, loaded, loading: configLoading, error: configError, refresh } = useAiConfigs()
  const onlineModels = useMemo(() => configs.filter(config => config.enabled), [configs])
  const activeModel = useMemo(
    () => onlineModels.find(config => config.id === modelId) ?? onlineModels.find(config => config.id === defaultId) ?? onlineModels[0] ?? null,
    [onlineModels, modelId, defaultId],
  )
  const canChat = !!activeModel
  const activeConversation = useMemo(
    () => conversations.find(conversation => conversation.id === activeId) ?? null,
    [conversations, activeId],
  )
  const messages = activeConversation?.messages ?? []
  const history = useMemo<AiChatMessage[]>(
    () =>
      messages.flatMap(message =>
        message.role === "error" ? [] : [{ role: message.role, content: message.content }],
      ),
    [messages],
  )
  const selectedPromptTemplate = useMemo(
    () => promptTemplates.find(template => template.id === selectedTemplateId) ?? null,
    [promptTemplates, selectedTemplateId],
  )
  const busy = pendingId !== ""
  const pendingHere = pendingId !== "" && pendingId === activeId
  const turns = messages.filter(message => message.role === "user").length
  const activeStats = stats?.conversationId === activeId ? stats : null
  const groupedConversations = useMemo(() => {
    const groups = new Map<string, AgentConversation[]>()
    const ordered = [...conversations].sort((a, b) => b.updatedAt - a.updatedAt)
    for (const conversation of ordered) {
      const label = dayLabel(conversation.updatedAt)
      const items = groups.get(label) ?? []
      items.push(conversation)
      groups.set(label, items)
    }
    return [...groups.entries()]
  }, [conversations])
  const statusText = configLoading || !loaded
    ? "正在连接在线模型…"
    : activeModel
      ? `${modelName(activeModel)} 在线`
      : configError
        ? "模型配置读取失败"
        : "尚未启用在线模型"
  const assistantName = modelName(activeModel)

  useEffect(() => {
    activeIdRef.current = activeId
  }, [activeId])

  useEffect(() => {
    try {
      localStorage.setItem(workspaceStorageKey, JSON.stringify({ conversations, activeId }))
    } catch {
      // Keep the conversation usable even when local storage is unavailable.
    }
  }, [conversations, activeId])

  useEffect(() => {
    if (modelId && !onlineModels.some(config => config.id === modelId)) setModelId("")
  }, [modelId, onlineModels])

  useEffect(() => {
    if (selectedTemplateId && !promptTemplates.some(template => template.id === selectedTemplateId)) {
      setSelectedTemplateId("")
    }
  }, [promptTemplates, selectedTemplateId])

  useEffect(() => {
    if (!sidebarOpen) setModelMenuOpen(false)
  }, [sidebarOpen])

  useEffect(() => {
    if (pageActive) return
    setModelMenuOpen(false)
    setPickerOpen(false)
    setTemplatesOpen(false)
    setDeleteTarget(null)
  }, [pageActive])

  useEffect(() => {
    const input = inputRef.current
    if (!input) return
    input.style.height = "0px"
    input.style.height = `${Math.min(180, Math.max(42, input.scrollHeight))}px`
  }, [draft])

  useEffect(() => {
    const thread = threadRef.current
    if (!thread) return
    thread.scrollTo({ top: thread.scrollHeight, behavior: reduced ? "auto" : "smooth" })
  }, [messages.length, pendingHere, activeId, reduced])

  useEffect(() => {
    return () => {
      if (copyTimer.current) window.clearTimeout(copyTimer.current)
    }
  }, [])

  function compactSidebar() {
    if (!window.matchMedia("(min-width: 901px)").matches) setSidebarOpen(false)
  }

  function newChat() {
    if (busy) return
    setActiveId("")
    setDraft("")
    setSelected([])
    setSelectedTemplateId("")
    setStats(null)
    compactSidebar()
    requestAnimationFrame(() => inputRef.current?.focus())
  }

  function selectConversation(id: string) {
    if (id === activeId) {
      compactSidebar()
      return
    }
    setActiveId(id)
    setDraft("")
    setSelected([])
    setSelectedTemplateId("")
    setStats(null)
    compactSidebar()
  }

  function requestDeleteConversation(conversation: AgentConversation) {
    if (busy) return
    setModelMenuOpen(false)
    setDeleteTarget(conversation)
  }

  function confirmDeleteConversation() {
    if (!deleteTarget || busy) return
    const id = deleteTarget.id
    setConversations(current => current.filter(conversation => conversation.id !== id))
    if (activeId === id) {
      setActiveId("")
      setDraft("")
      setSelectedTemplateId("")
      setStats(null)
    }
    setDeleteTarget(null)
  }

  async function copyMessage(id: string, content: string) {
    try {
      await navigator.clipboard.writeText(content)
      setCopiedId(id)
      if (copyTimer.current) window.clearTimeout(copyTimer.current)
      copyTimer.current = window.setTimeout(() => setCopiedId(""), 1800)
    } catch {
      // Clipboard access can be unavailable in hardened hosts; leave the message untouched.
    }
  }

  async function send() {
    const text = draft.trim()
    if (!text || busy || !activeModel) return
    const createdAt = Date.now()
    const userMessage: AgentMessage = { id: crypto.randomUUID(), role: "user", content: text, createdAt }
    const targetId = activeConversation?.id ?? crypto.randomUUID()
    const nextHistory: AiChatMessage[] = [...history, { role: "user", content: text }]
    activeIdRef.current = targetId
    setConversations(current =>
      activeConversation
        ? current.map(conversation =>
            conversation.id === targetId
              ? {
                  ...conversation,
                  title: conversation.title.trim() || conversationTitle(text),
                  messages: [...conversation.messages, userMessage],
                  updatedAt: createdAt,
                }
              : conversation,
          )
        : [
            {
              id: targetId,
              title: conversationTitle(text),
              messages: [userMessage],
              createdAt,
              updatedAt: createdAt,
            },
            ...current,
          ],
    )
    setActiveId(targetId)
    setDraft("")
    setPendingId(targetId)
    setStats(null)
    setSelected([])
    try {
      const result = await chatAi(activeModel, nextHistory, selectedPromptTemplate?.content ?? "")
      if (!result.ok) throw new Error(result.error || "请求失败")
      const content = result.content || "（空回复）"
      const assistantMessage: AgentMessage = {
        id: crypto.randomUUID(),
        role: "assistant",
        content,
        createdAt: Date.now(),
      }
      setConversations(current =>
        current.map(conversation =>
          conversation.id === targetId
            ? { ...conversation, messages: [...conversation.messages, assistantMessage], updatedAt: assistantMessage.createdAt }
            : conversation,
        ),
      )
      if (activeIdRef.current === targetId) {
        const tokens = result.completionTokens
        setStats({
          conversationId: targetId,
          tokens,
          elapsedMs: result.elapsedMs,
          tokensPerSecond: result.elapsedMs > 0 ? tokens / (result.elapsedMs / 1000) : 0,
          estimated: result.tokensEstimated,
        })
      }
    } catch (error) {
      const message: AgentMessage = {
        id: crypto.randomUUID(),
        role: "error",
        content: `请求失败：${errorText(error)}`,
        createdAt: Date.now(),
      }
      setConversations(current =>
        current.map(conversation =>
          conversation.id === targetId
            ? { ...conversation, messages: [...conversation.messages, message], updatedAt: message.createdAt }
            : conversation,
        ),
      )
      if (activeIdRef.current === targetId) setDraft(text)
    } finally {
      setPendingId("")
    }
  }

  function saveTemplateList(next: PromptTemplate[]) {
    try {
      savePromptTemplates(next)
      setPromptTemplates(next)
      return true
    } catch {
      return false
    }
  }

  return <div ref={pageRoot} className={`agents-app ${sidebarOpen ? "sidebar-open" : "sidebar-closed"}`}>
    <button className="agents-sidebar-scrim" type="button" aria-label="关闭会话侧栏" onClick={() => setSidebarOpen(false)} />
    <aside className="agents-sidebar" aria-label="会话侧栏">
      <header className="agents-sidebar-head">
        <span className="agents-brand-mark"><AssistantMark size={19} /></span>
        <span className="agents-brand-copy"><strong>创界智能体</strong><small>AI 创作助手</small></span>
      </header>
      <button className="agents-new-chat" type="button" onClick={newChat} disabled={busy}>
        <Plus size={17} /><span>新对话</span>
      </button>
      <div className="agents-conversation-list" aria-label="历史对话">
        {groupedConversations.map(([label, items]) => <section key={label} className="agents-conversation-group">
          <h2>{label}</h2>
          {items.map(conversation => <div
            key={conversation.id}
            className={`agents-conversation-row ${conversation.id === activeId ? "active" : ""}`}
          >
            <button
              className="agents-conversation-item"
              type="button"
              aria-current={conversation.id === activeId ? "page" : undefined}
              title={conversation.title}
              onClick={() => selectConversation(conversation.id)}
            >
              <MessageSquareText size={15} />
              <span>{conversation.title}</span>
            </button>
            <button
              className="agents-conversation-delete"
              type="button"
              aria-label={`删除对话：${conversation.title}`}
              title="删除对话"
              disabled={busy}
              onClick={() => requestDeleteConversation(conversation)}
            >
              <Trash2 size={14} />
            </button>
          </div>)}
        </section>)}
        {!conversations.length && <div className="agents-history-empty">
          <MessageSquareText size={20} />
          <span>还没有历史对话</span>
          <small>发送第一条消息后会自动保存在这里。</small>
        </div>}
      </div>
      <div className="agents-sidebar-bottom">
        <PopoverPrimitive.Root open={modelMenuOpen} onOpenChange={setModelMenuOpen}>
          <PopoverPrimitive.Trigger asChild>
            <button
              id="agentModelCard"
              className="agents-model-card"
              type="button"
              title="切换在线模型"
              aria-label="切换在线模型"
              disabled={busy}
            >
              <span className={`agents-status-dot ${canChat ? "ready" : ""}`} />
              <span>
                <strong>{modelName(activeModel)}</strong>
                <small>{activeModel?.model || (configLoading || !loaded ? "正在读取模型配置…" : "尚未启用在线模型")}</small>
              </span>
              <ChevronsUpDown size={15} />
            </button>
          </PopoverPrimitive.Trigger>
          <PopoverPrimitive.Portal>
            <PopoverPrimitive.Content
              id="agentModelMenu"
              className="agents-model-menu"
              side="top"
              align="start"
              sideOffset={8}
              collisionPadding={12}
              asChild
            >
              <motion.div
                initial={{ opacity: 0, y: reduced ? 0 : 6, scale: reduced ? 1 : 0.985 }}
                animate={{ opacity: 1, y: 0, scale: 1 }}
                exit={{ opacity: 0, y: reduced ? 0 : 4, scale: reduced ? 1 : 0.99 }}
                transition={{ duration: reduced ? 0 : 0.16 }}
              >
                <div className="agents-model-menu-head"><strong>选择在线模型</strong></div>
                {onlineModels.length
                  ? <div className="agents-model-menu-list" role="group" aria-label="在线模型">
                      {onlineModels.map(config => {
                        const active = config.id === activeModel?.id
                        return <button
                          key={config.id}
                          type="button"
                          aria-pressed={active}
                          data-model-id={config.id}
                          className={`agents-model-option ${active ? "active" : ""}`}
                          onClick={() => {
                            setModelId(config.id)
                            setModelMenuOpen(false)
                          }}
                        >
                          <span className={`agents-status-dot ${active ? "ready" : ""}`} />
                          <span>
                            <strong>{modelName(config)}</strong>
                            <small>{config.model || "未填写模型名称"}</small>
                          </span>
                          {active && <CheckCircle2 size={15} aria-hidden />}
                          {!active && config.id === defaultId && <em>默认</em>}
                        </button>
                      })}
                    </div>
                  : <p className="agents-model-menu-empty" role="status">
                      {configLoading || !loaded
                        ? "正在读取模型配置…"
                        : configError
                          ? `模型配置读取失败：${configError}`
                          : "还没有启用的在线模型，请到 AI 设置中添加。"}
                    </p>}
              </motion.div>
            </PopoverPrimitive.Content>
          </PopoverPrimitive.Portal>
        </PopoverPrimitive.Root>
      </div>
    </aside>
    <section className="agents-main">
      <header className="agents-topbar">
        <div className="agents-topbar-title">
          <button
            className="agents-sidebar-toggle"
            type="button"
            aria-label={sidebarOpen ? "收起会话侧栏" : "展开会话侧栏"}
            aria-expanded={sidebarOpen}
            onClick={() => setSidebarOpen(value => !value)}
          >
            {sidebarOpen ? <PanelLeftClose size={18} /> : <PanelLeft size={18} />}
          </button>
          <div>
            <h1>{activeConversation?.title || "创界智能体"}</h1>
            <span className="agents-presence"><span className={`agents-status-dot ${canChat ? "ready" : ""}`} />{statusText}</span>
          </div>
        </div>
      </header>
      <div className="agents-thread" ref={threadRef} role="log" aria-live="polite" aria-relevant="additions text" aria-busy={busy}>
        {messages.length || pendingHere
          ? <div className="agents-thread-inner">
              <AnimatePresence initial={false}>
                {messages.map(message => <motion.article
                  key={message.id}
                  className={`agents-message-row ${message.role}`}
                  initial={{ opacity: 0, y: reduced ? 0 : 7 }}
                  animate={{ opacity: 1, y: 0 }}
                  transition={{ duration: reduced ? 0 : 0.2 }}
                >
                  {message.role === "assistant" && <span className="agent-avatar"><AssistantMark size={18} /></span>}
                  <div className="agents-message-stack">
                    {message.role === "assistant" && <div className="agents-message-head"><strong>{assistantName}</strong></div>}
                    {message.role === "error"
                      ? <div className="agent-error"><AlertCircle size={17} /><span>{message.content}</span></div>
                      : <div className={`agent-message ${message.role}`}>{message.content}</div>}
                    {message.role === "assistant" && <div className="agents-message-actions">
                      <button type="button" onClick={() => void copyMessage(message.id, message.content)} aria-label="复制回复">
                        {copiedId === message.id ? <Check size={14} /> : <Copy size={14} />}
                        <span>{copiedId === message.id ? "已复制" : "复制"}</span>
                      </button>
                    </div>}
                  </div>
                </motion.article>)}
                {pendingHere && <motion.div
                  className="agents-message-row assistant pending"
                  initial={{ opacity: 0, y: reduced ? 0 : 5 }}
                  animate={{ opacity: 1, y: 0 }}
                  exit={{ opacity: 0 }}
                  transition={{ duration: reduced ? 0 : 0.16 }}
                >
                  <span className="agent-avatar"><AssistantMark size={18} /></span>
                  <div className="agents-message-stack">
                    <div className="agents-message-head"><strong>{assistantName}</strong></div>
                    <div className="agents-typing" role="status"><span /><span /><span /><em>正在思考</em></div>
                  </div>
                </motion.div>}
              </AnimatePresence>
            </div>
          : <div className="agents-welcome">
              <img className="agents-emblem" src="./chuangjie.svg" alt="" />
              <h2>{configLoading || !loaded ? "正在连接在线模型…" : !activeModel ? "先连接一个在线模型" : "今天想创作什么？"}</h2>
              <p>{configLoading || !loaded
                ? "正在读取启动器中的 AI 配置，请稍候。"
                : !activeModel
                  ? configError
                    ? `在线 AI 配置读取失败：${configError}`
                    : "在 AI 设置中添加并启用模型后，就可以在这里开始多轮对话。"
                  : "告诉我画面里的主角、场景或氛围，我来帮你写提示词、梳理工作流。"}</p>
              {(configLoading || !loaded) && <div className="agents-welcome-loading" aria-hidden><span /><span /><span /></div>}
              {!configLoading && loaded && !activeModel && <div className="agents-welcome-actions">
                {configError && <button type="button" onClick={() => void refresh()}>重新读取</button>}
                <button type="button" className="primary" onClick={() => navigate("ai")}>前往 AI 设置</button>
              </div>}
            </div>}
      </div>
      <div className="agents-composer-dock">
        <form className="agents-composer" onSubmit={event => { event.preventDefault(); void send() }}>
          {(selectedPromptTemplate || selected.length > 0) && <div className="agents-attachment-list">
            {selectedPromptTemplate && <div className="agents-attachment-chip agents-template-chip" key={selectedPromptTemplate.id}>
              <span className="agents-attachment-thumb"><LayoutTemplate size={15} /></span>
              <span><strong>{selectedPromptTemplate.name}</strong><small>提示词模板</small></span>
              <button type="button" aria-label="清除提示词模板" title="清除模板" onClick={() => setSelectedTemplateId("")}><X size={14} /></button>
            </div>}
            {selected.map(item => <div className="agents-attachment-chip" key={item.id}>
            <span className="agents-attachment-thumb">
              {item.cover ? <img src={item.cover} alt="" /> : <ImageIcon size={15} />}
            </span>
            <span><strong>{item.name}</strong><small>已选素材</small></span>
            <button type="button" aria-label={`移除素材：${item.name}`} title="移除素材" onClick={() => setSelected(current => current.filter(entry => entry.id !== item.id))}><X size={14} /></button>
            </div>)}
          </div>}
          <textarea
            id="agentInput"
            ref={inputRef}
            aria-label="对话输入"
            rows={1}
            autoComplete="off"
            placeholder={configLoading || !loaded
              ? "正在读取在线 AI 配置…"
              : !activeModel
                ? "请先在 AI 设置中启用在线模型。"
                : "给创界智能体发送消息…"}
            value={draft}
            disabled={busy}
            onChange={event => setDraft(event.target.value)}
            onKeyDown={event => {
              if (event.key === "Enter" && !event.shiftKey && !event.nativeEvent.isComposing) {
                event.preventDefault()
                void send()
              }
            }}
          />
          <div className="agents-composer-toolbar">
            <div className="agents-composer-tools">
              <button type="button" aria-haspopup="dialog" onClick={() => setPickerOpen(true)} title="打开素材"><ImageIcon size={16} /><span>素材</span></button>
              <button type="button" aria-haspopup="dialog" onClick={() => setTemplatesOpen(true)} title="打开模板"><LayoutTemplate size={16} /><span>模板</span></button>
            </div>
            <button
              id="agentSend"
              type="submit"
              className="agents-send"
              aria-label="发送"
              title="发送"
              disabled={!canChat || busy || !draft.trim()}
            >
              {busy ? <span className="agents-send-busy" aria-hidden /> : <Send size={17} />}
            </button>
          </div>
        </form>
        <div className="agents-composer-meta">
          <span>AI 可能会犯错，请核查重要信息。Enter 发送，Shift + Enter 换行。</span>
          <div className="agents-stats" role="status">
            <span data-agent-stat="turns">第 {turns} 轮</span>
            <span data-agent-stat="elapsed">耗时 {activeStats ? `${(activeStats.elapsedMs / 1000).toFixed(2)} 秒` : "—"}</span>
            <span data-agent-stat="tokens">Tokens {activeStats ? activeStats.tokens : "—"}{activeStats?.estimated ? "（估算）" : ""}</span>
            <span data-agent-stat="speed">速度 {activeStats ? `${activeStats.tokensPerSecond.toFixed(2)} tokens/s` : "—"}</span>
          </div>
        </div>
      </div>
    </section>
    <MaterialPickerDialog open={pickerOpen} selected={selected} onOpenChange={setPickerOpen} onConfirm={setSelected} />
    <TemplateDialog open={templatesOpen} onOpenChange={setTemplatesOpen} templates={promptTemplates}
      selectedTemplateId={selectedTemplateId} onSave={saveTemplateList}
      onSelect={template => setSelectedTemplateId(template?.id ?? "")} />
    <PresenceDialog
      open={!!deleteTarget}
      onOpenChange={open => { if (!open) setDeleteTarget(null) }}
      title="删除对话"
      description={deleteTarget ? `是否删除对话“${deleteTarget.title}”？此操作会从本机历史记录中移除该对话，无法撤销。` : undefined}
      className="confirm-dialog"
    >
      <div className="dialog-actions">
        <Button id="agentDeleteCancel" variant="outline" type="button" onClick={() => setDeleteTarget(null)}>取消</Button>
        <Button id="agentDeleteConfirm" className="destructive" type="button" onClick={confirmDeleteConversation}>删除</Button>
      </div>
    </PresenceDialog>
  </div>
}
