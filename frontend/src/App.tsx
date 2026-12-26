import { useCallback, useEffect, useRef, useState, type ReactNode } from "react"
import { LayoutGroup, MotionConfig, motion } from "motion/react"
import { useReducedMotion } from "./components/useMotionPreference"
import {
  Box, Boxes, FolderOpen, House, Images, Layers3, Minus, PanelLeft, Puzzle,
  Settings, SlidersHorizontal, Sparkles, Square, Terminal, Type, Workflow, X,
} from "lucide-react"
import { ThemePicker } from "./components/ThemePicker"
import { selectionSpring } from "./components/motion"
import { RouteSurfaces } from "./components/RouteSurfaces"
import { TaskProgress } from "./components/TaskProgress"
import { receive, sendCommand, subscribe } from "./bridge/client"
import { applyTheme, environmentBlocked, getLauncherState, useLauncher } from "./state/launcher"
import { SettingsPage } from "./features/settings/SettingsPage"
import { AiSettingsPage } from "./features/settings/AiSettingsPage"
import { AgentsPage } from "./features/agents/AgentsPage"
import { AdvancedPage, PatchesPage } from "./features/settings/AdvancedPage"
import { EnvironmentPage } from "./features/settings/EnvironmentPage"
import { MaterialsPage } from "./features/materials/MaterialsPage"
import { OutputGallery } from "./features/materials/OutputGallery"
import { requestAttention } from "./features/settings/AttentionControl"
import { VersionPage } from "./features/versions/VersionPage"
import { LoraPage } from "./features/lora/LoraPage"
import { ModelPage } from "./features/models/ModelPage"
import { HomePage } from "./features/home/HomePage"
import { CanvasPage } from "./features/canvas/CanvasPage"
import { Button } from "./components/ui/button"
import type { LauncherState } from "./bridge/contracts"
import "./application.css"

export const routes = ["canvas", "home", "versions", "plugins", "python", "torch", "git", "materials", "material-output", "models", "model-clip", "model-vae", "model-lora", "agents", "settings", "ai", "advanced", "environment", "patches", "console"] as const
const versions = [["versions", "ComfyUI 内核"], ["environment", "环境设置"], ["python", "Python"], ["torch", "CUDA"], ["git", "Git"]]
const pages = [
  { id: "home", label: "启动台", icon: House },
  { id: "canvas", label: "工作画布", icon: Workflow },
  { id: "agents", label: "智能体", icon: Sparkles },
  { id: "models", label: "模型管理", icon: Box },
  { id: "materials", label: "素材管理", icon: Images },
  { id: "plugins", label: "插件管理", icon: Puzzle },
  { id: "versions", label: "环境管理", icon: Boxes },
  { id: "console", label: "控制台", icon: Terminal },
  { id: "settings", label: "设置", icon: Settings },
]
const settingsPages = [["settings", "常规设置"], ["ai", "AI 设置"], ["advanced", "高级选项"]]
const compactWindow = window.matchMedia("(max-width: 1050px)")
const mobileWindow = window.matchMedia("(max-width: 700px)")
const advanced = [["advanced", "启动参数"], ["patches", "补丁管理"]]
const legacyAiRoutes = new Set(["ai-local", "ai-local-catalog", "ai-local-models", "ai-local-vision", "ai-local-settings"])
const modelNavigation = [
  { route: "model-lora", label: "LoRA", detail: "LoRA", folder: "loras", folderLabel: "LoRA", icon: Layers3 },
  { route: "models", label: "diffusion_models", detail: "（基础模型）", folder: "diffusion_models", folderLabel: "基础模型", icon: Box },
  { route: "model-clip", label: "text_encoders", detail: "（CLIP 文本编码器）", folder: "text_encoders", folderLabel: "文本编码器", icon: Type },
  { route: "model-vae", label: "VAE", detail: "VAE", folder: "vae", folderLabel: "VAE", icon: SlidersHorizontal },
] as const
const modelRoutes = new Set<string>(["models", "model-lora", "model-clip", "model-vae"])
function canonical(route: string) {
  if (legacyAiRoutes.has(route)) return "ai"
  const alias: Record<string, string> = { mirrors: "settings", lora: "model-lora", "plugin-install": "plugins", packages: "environment", dependencies: "environment" }
  const value = alias[route] ?? route
  return (routes as readonly string[]).includes(value) ? value : "home"
}
function groupFor(route: string) {
  if (versions.some(([id]) => id === route)) return "versions"
  if (advanced.some(([id]) => id === route)) return "settings"
  if (route === "ai") return "settings"
  if (route === "agents") return "agents"
  if (route.startsWith("model")) return "models"
  if (route === "material-output") return "materials"
  return route
}
export function App() { const reduced = useReducedMotion(); return <MotionConfig reducedMotion={reduced ? "always" : "never"}><Launcher /></MotionConfig> }
function Launcher() {
  const state = useLauncher(), reduced = useReducedMotion()
  const [route, setRoute] = useState(() => canonical(location.hash.replace(/^#\/?/, "") || "home"))
  const routeRef = useRef(route)
  const [expanded, setExpanded] = useState(!compactWindow.matches)
  const [mobile, setMobile] = useState(mobileWindow.matches)
  const railToggle = useRef<HTMLButtonElement>(null)
  const sidebar = useRef<HTMLElement>(null)
  const drawerOpen = mobile && expanded

  useEffect(() => {
    function resize() {
      setMobile(mobileWindow.matches)
      setExpanded(!compactWindow.matches)
    }
    compactWindow.addEventListener("change", resize)
    mobileWindow.addEventListener("change", resize)
    return () => {
      compactWindow.removeEventListener("change", resize)
      mobileWindow.removeEventListener("change", resize)
    }
  }, [])
  useEffect(() => {
    if (drawerOpen) sidebar.current?.querySelector<HTMLButtonElement>("[aria-current]")?.focus()
  }, [drawerOpen])
  const [toast, setToast] = useState("")
  const timer = useRef<ReturnType<typeof setTimeout> | undefined>(undefined)
  const notify = useCallback((message: string) => {
    clearTimeout(timer.current); setToast(String(message))
    timer.current = setTimeout(() => setToast(""), 2800)
  }, [])
  const navigate = useCallback((requested: string) => {
    const next = canonical(requested), changed = routeRef.current !== next
    routeRef.current = next; setRoute(next); history.replaceState(null, "", `#/${next}`)
    if (mobileWindow.matches) {
      setExpanded(false)
      if (sidebar.current?.contains(document.activeElement)) railToggle.current?.focus()
    }
    if (requested === "mirrors") requestAnimationFrame(() => {
      document.getElementById("mirrorSources")?.scrollIntoView({ block: "start" })
    })
    if (changed) {
      if (next === "versions") sendCommand("kernel.refresh", { background: true })
      if (next === "environment" && !environmentBlocked(getLauncherState())) sendCommand("packages.refresh")
      if (["python", "torch", "git"].includes(next)) sendCommand("components.refresh", { component: next, background: true })
      if (next === "advanced") requestAttention(getLauncherState())
    }
    requestAnimationFrame(() => {
      const focused = document.activeElement
      if (!focused?.closest(".route-surface[inert]")) return
      const target = modelRoutes.has(next)
        ? document.querySelector<HTMLButtonElement>(`#page-${next} .model-nav-item[aria-current="page"]`)
        : document.querySelector<HTMLButtonElement>("#versionTabs [aria-selected=true], #tabs [aria-selected=true]")
      const fallback = mobileWindow.matches ? railToggle.current : sidebar.current?.querySelector<HTMLButtonElement>("[aria-current]")
      const focusTarget = target ?? fallback
      focusTarget?.focus({ preventScroll: true })
    })
  }, [])
  useEffect(() => {
    window.launcherUi = { version: "react-v3", navigate, setTheme: applyTheme, receive, appendLog: line => receive({ type: "log", line }) }
    const unsubscribe = subscribe(message => { if (message.type === "toast") notify(message.message ?? ""); if (message.type === "navigate" && typeof message.page === "string") navigate(message.page) })
    const hash = () => navigate(location.hash.replace(/^#\/?/, ""))
    const requested = location.hash.replace(/^#\/?/, "")
    if (requested && (requested === "mirrors" || canonical(requested) !== requested)) hash()
    window.addEventListener("hashchange", hash)
    return () => { unsubscribe(); clearTimeout(timer.current); window.removeEventListener("hashchange", hash); delete window.launcherUi }
  }, [navigate, notify])
  useEffect(() => { if (state.environment && (route === "advanced" || route === "versions")) requestAttention(state) }, [state.currentProfileId, state.environment?.pythonPath, state.taskBusy, state.launchState, route])
  const group = groupFor(route)
  const heading = pages.find(item => item.id === group)?.label
  const settingsTab = route === "patches" ? "advanced" : route
  function pageContent(id: string): ReactNode {
    if (id === "canvas") return <CanvasPage state={state} active={route === id} notify={notify} />
    if (id === "home") return <HomePage state={state} active={route === id} navigate={navigate} />
    if (id === "settings") return <SettingsPage state={state} />
    if (id === "agents") return <AgentsPage navigate={navigate} />
    if (id === "ai") return <AiSettingsPage />
    if (id === "advanced") return <AdvancedPage state={state} />
    if (id === "environment") return <EnvironmentPage state={state} navigate={navigate} notify={notify} />
    if (id === "patches") return <PatchesPage state={state} />
    if (id === "materials") return <MaterialsWorkspace current={id} navigate={navigate}><MaterialsPage /></MaterialsWorkspace>
    if (id === "material-output") return <MaterialsWorkspace current={id} navigate={navigate}><OutputGallery active={route === id} /></MaterialsWorkspace>
    if (id === "model-lora") return <LoraPage state={state} active={route === id} notify={notify} />
    if (id === "models") return <ModelPage scope="model" state={state} active={route === id} />
    if (id === "model-clip") return <ModelPage scope="clip" state={state} active={route === id} />
    if (id === "model-vae") return <ModelPage scope="vae" state={state} active={route === id} />
    if (id === "plugins" || versions.some(([key]) => key === id)) return <VersionPage route={id} state={state} notify={notify} navigate={navigate} />
    if (id === "console") return <Console state={state} active={route === id} />
    return null
  }
  function page(id: string): ReactNode {
    const sub = versions.some(([key]) => key === id) ? versions : advanced.some(([key]) => key === id) ? advanced : []
    const content = pageContent(id)
    return <>{!!sub.length && <div className="subtabs-container"><Tabs secondary id={id === route ? "versionTabs" : `subtabs-${id}`} values={sub} selected={id} navigate={navigate} label="功能分类" /></div>}{modelRoutes.has(id) ? <ModelWorkspace current={id} navigate={navigate}>{content}</ModelWorkspace> : content}</>
  }
  function closeDrawer() {
    setExpanded(false)
    railToggle.current?.focus()
  }
  const nativeFrame = document.documentElement.dataset.windowFrame === "native"
  const navigationToggle = <button className="navigation-toggle" ref={railToggle} aria-controls="mainNavigation" aria-expanded={expanded}
    aria-label={expanded ? "收起导航" : "展开导航"} onClick={() => setExpanded(value => !value)}>
    <PanelLeft size={19} />
  </button>
  const themePicker = <ThemePicker theme={state.theme} id="workspaceTheme" />
  return <div className="launcher" data-reduced-motion={reduced} data-expanded={expanded}
    onKeyDown={event => { if (drawerOpen && event.key === "Escape") closeDrawer() }}>
    {drawerOpen && <button className="navigation-shade" aria-label="关闭导航" onClick={closeDrawer} tabIndex={-1} />}
    <aside ref={sidebar} className="rail" id="mainNavigation" inert={mobile && !expanded}>
      <div className="rail-brand-row">
        <button className="brand" aria-label="创界启动台" onClick={() => navigate("home")}>
          <img src="./chuangjie.svg" alt="" />
          <span><strong>创界</strong><small>ComfyUI 启动器</small></span>
        </button>
        <button className="navigation-close" aria-label="关闭导航" onClick={closeDrawer}><X size={20} /></button>
      </div>
      <LayoutGroup id="rail-selection">
        <nav aria-label="主导航">
          {pages.map(({ id, label, icon: Icon }) => {
            const current = id === group
            return <button key={id} type="button" className="rail-button" data-route={id}
              aria-label={label} title={expanded ? undefined : label} aria-current={current ? "page" : undefined}
              onClick={() => navigate(id)}>
              {current && <motion.span className="rail-selected" layoutId="rail"
                transition={reduced ? { duration: 0 } : selectionSpring} />}
              <Icon size={19} strokeWidth={1.75} /><span>{label}</span>
            </button>
          })}
        </nav>
      </LayoutGroup>
      <div className="rail-version">v<span id="appVersion">{state.appVersion}</span></div>
    </aside>
    <header className="titlebar" id="windowDragRegion" inert={drawerOpen}>
      {!nativeFrame && navigationToggle}
      <strong className="workspace-heading">{heading}</strong>
      {!nativeFrame && themePicker}
      <div className="window-controls">
        {[
          { command: "minimize", label: "最小化窗口", icon: Minus },
          { command: "maximize", label: "最大化窗口", icon: Square },
          { command: "close", label: "关闭窗口", icon: X },
        ].map(({ command, label, icon: Icon }) => <button key={command}
          className={command === "close" ? "window-close" : ""} aria-label={label}
          data-command={"window." + command} onClick={() => sendCommand("window." + command)}>
          <Icon size={command === "maximize" ? 13 : 17} />
        </button>)}
      </div>
    </header>
    <main className="workspace-pages" inert={drawerOpen}>
      {group === "settings" && <Tabs id="tabs" values={settingsPages} selected={settingsTab} navigate={navigate} label="设置分类" />}
      <LayoutGroup id="secondary-navigation">
        <RouteSurfaces route={route} routes={routes}>{page}</RouteSurfaces>
      </LayoutGroup>
    </main>
    <footer className="statusbar" inert={drawerOpen}>
      {nativeFrame && navigationToggle}
      <span className="status-left"><span id="statusDot" className={"status-dot " + state.launchState.toLowerCase()} />
        <span id="statusText" role="status" title={state.status}>{state.status}</span></span>
      {nativeFrame && themePicker}
      <button className="log-link" onClick={() => navigate("console")}><Terminal size={14} />运行日志</button>
    </footer>
    <motion.div id="toast" className={`toast ${toast ? "visible" : ""}`} role="status" initial={false} animate={{ opacity: toast ? 1 : 0, y: reduced || toast ? 0 : 5 }} transition={{ duration: reduced ? 0 : 0.16 }} aria-hidden={!toast}>{toast}</motion.div><TaskProgress />
  </div>
}
function MaterialsWorkspace({ current, navigate, children }: { current: string; navigate: (route: string) => void; children: ReactNode }) {
  return <div className="materials-workspace">
    <Tabs id={`materialTabs-${current}`} values={[["materials", "图片库"], ["material-output", "输出图片"]]} selected={current} navigate={navigate} label="素材管理分类" />
    <div className="materials-workspace-content">{children}</div>
  </div>
}
function ModelWorkspace({ current, navigate, children }: { current: string; navigate: (route: string) => void; children: ReactNode }) {
  const reduced = useReducedMotion()
  const model = modelNavigation.find(item => item.route === current)
  const folder = model ? `mods\\${model.folder}` : ""
  const folderPath = `启动器根目录\\${folder}`
  return <div className="model-workspace">
    <aside className="model-category-sidebar" aria-label="模型分类">
      <div className="model-sidebar-heading"><span>模型分类</span></div>
      <nav className="model-sidebar-nav" aria-label="模型分类" onKeyDown={event => {
        if (!["ArrowUp", "ArrowDown", "Home", "End"].includes(event.key)) return
        event.preventDefault()
        const activeIndex = modelNavigation.findIndex(item => item.route === current)
        const nextIndex = event.key === "Home" ? 0 : event.key === "End" ? modelNavigation.length - 1 : (activeIndex + (event.key === "ArrowDown" ? 1 : -1) + modelNavigation.length) % modelNavigation.length
        navigate(modelNavigation[nextIndex].route)
      }}>
        {modelNavigation.map(item => {
          const selected = item.route === current
          const Icon = item.icon
          return <button key={item.route} type="button" className={`model-nav-item ${selected ? "selected" : ""}`} data-model-route={item.route} aria-current={selected ? "page" : undefined} onClick={() => navigate(item.route)}>
            {selected && <motion.span className="model-nav-selection" layoutId={`model-nav-selection-${current}`} transition={reduced ? { duration: 0 } : selectionSpring} />}
            <Icon size={18} strokeWidth={1.7} />
            <span className="model-nav-copy"><strong>{item.label}</strong>{item.label !== item.detail && <small>{item.detail}</small>}</span>
          </button>
        })}
      </nav>
      {model && <div className="model-sidebar-footer">
        <span>本地模型目录</span>
        <button type="button" onClick={() => sendCommand("folder.open", { folder })}><FolderOpen size={15} />打开{model.folderLabel}文件夹</button>
        <small title={folderPath}>{folderPath}</small>
      </div>}
    </aside>
    <div className="model-workspace-content">{children}</div>
  </div>
}
function Tabs({ id, values, selected, navigate, label, secondary = false }: { id: string; values: string[][]; selected: string; navigate: (route: string) => void; label: string; secondary?: boolean }) {
  const reduced = useReducedMotion()
  const nav = <nav className="primary-tabs" id={id} role="tablist" aria-label={label} onKeyDown={event => {
    if (!["ArrowLeft", "ArrowRight", "Home", "End"].includes(event.key)) return
    event.preventDefault(); const current = values.findIndex(([key]) => key === selected)
    const next = event.key === "Home" ? 0 : event.key === "End" ? values.length - 1 : (current + (event.key === "ArrowRight" ? 1 : -1) + values.length) % values.length
    navigate(values[next][0]); event.currentTarget.querySelectorAll<HTMLButtonElement>("button")[next]?.focus()
  }}>{values.map(([key, name]) => <button className={`primary-tab ${key === selected ? "selected" : ""}`} key={key} role="tab" aria-selected={key === selected} aria-controls={`page-${key}`} tabIndex={key === selected ? 0 : -1} onClick={() => navigate(key)}>{key === selected && (!secondary || id === "versionTabs") && <motion.span className="tab-selection" layoutId={secondary ? "secondary-selection" : "selection"} transition={reduced ? { duration: 0 } : selectionSpring} />}<span>{name}</span></button>)}</nav>
  return secondary ? nav : <LayoutGroup id={id}>{nav}</LayoutGroup>
}
function Console({ state, active }: { state: LauncherState; active: boolean }) {
  const output = useRef<HTMLPreElement>(null)
  useEffect(() => { if (active) requestAnimationFrame(() => { const viewport = output.current?.closest(".route-surface"); if (viewport) viewport.scrollTop = viewport.scrollHeight }) }, [active, state.logs])
  const actions = [
    { command: "clear", label: "清空显示", id: "clearLog" },
    { command: "save", label: "保存日志", id: "saveLog" },
    { command: "cancel", label: "取消当前任务", disabled: !state.taskBusy },
    { command: "stop", label: "终止 ComfyUI", disabled: !state.running && !["Starting", "Stopping"].includes(state.launchState) },
  ]
  return <div className="standard-page console-page">
    <header><h1><Terminal size={20} />运行日志</h1>
      <div className="launcher-inline-actions">
        {actions.map(({ command, label, disabled, id }) => <Button key={command} variant="outline" id={id}
          data-command={"console." + command} disabled={disabled} onClick={() => sendCommand("console." + command)}>{label}</Button>)}
      </div>
    </header>
    <pre className="console-preview" ref={output} id="consoleOutput">{state.logs.length ? state.logs.join("\n") : "等待新的运行日志…"}</pre>
  </div>
}
