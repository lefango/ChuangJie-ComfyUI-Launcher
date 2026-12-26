import { useSyncExternalStore } from "react"
import { version } from "../../package.json"
import { subscribe } from "../bridge/client"
import { normalizeTheme, type ComponentPageState, type HostMessage, type LauncherState } from "../bridge/contracts"

export function applyTheme(theme: unknown) {
  const value = normalizeTheme(theme)
  document.documentElement.dataset.theme = value
  document.documentElement.classList.toggle("dark", value !== "light")
  try { localStorage.setItem("chuangjie-launcher-theme", value) } catch { /* Host config remains authoritative. */ }
  if (current.theme !== value) {
    current = { ...current, theme: value }
    notifyListeners()
  }
}
const timestamp = (value: unknown) => Date.parse(String(value ?? "")) || 0
export function mergeComponentPages(previous: Record<string, ComponentPageState>, incoming: Record<string, ComponentPageState> = {}) {
  const merged = { ...previous }
  for (const component of ["python", "torch", "packages", "git"]) {
    let next = incoming[component]
    if (!next || typeof next !== "object" || (next.component && next.component !== component)) continue
    if (!Array.isArray(next.options)) next = { ...next, options: [], hasCatalog: false, error: next.error || "版本目录数据无效，请刷新 / 重试" }
    const old = previous[component]
    if (!old || old.key !== next.key) { merged[component] = { ...next }; continue }
    const olderDetection = timestamp(next.detectedAt) < timestamp(old.detectedAt)
    const olderCatalog = timestamp(next.catalogAt) < timestamp(old.catalogAt)
    if (next.detectedAt && next.catalogAt && olderDetection && olderCatalog) continue
    const page = { ...old, ...next }
    if (olderDetection || (!next.detection && !next.detectedAt)) { page.detection = old.detection; page.detectedAt = old.detectedAt }
    if (olderCatalog || (!next.hasCatalog && !next.options.length)) { page.options = old.options; page.catalogAt = old.catalogAt }
    if (next.hasCatalog !== false && olderCatalog) { page.hasCatalog = old.hasCatalog; page.catalogCompatibility = old.catalogCompatibility }
    merged[component] = page
  }
  return merged
}
export const initialState: LauncherState = {
  appVersion: version, theme: normalizeTheme(window.launcherInitialTheme), status: "正在连接宿主…", running: false, launchState: "Stopped", taskBusy: false, comfyAddress: null,
  currentProfileId: null, environment: null, profiles: [], launch: {},
  settings: { autoOpenBrowser: true, autoUpdatePlugins: true, browserPath: "", launchDestination: "canvas", network: {} }, launcherUpdate: { message: "尚未检查；可手动检查新版本", busy: false },
  tela: { installed: false, available: false, ready: false, version: "", variant: "", message: "Tela 尚未安装", busy: false,
    jobId: null, jobStatus: "idle", jobMessage: "", progress: 0, output: null, previewUrl: null,
    updateMessage: "尚未检查 Tela 版本", updateBusy: false, updatePercent: null, assets: [], models: [] },
  componentPages: {}, attention: null, canRollbackComponents: false, versions: [], plugins: [], packages: [], diagnostics: [], logs: [], requiredPluginName: "ComfyUI-ChuangJie",
}
function pathKey(value: unknown) { return String(value ?? "").trim().replace(/\//g, "\\").replace(/\\+$/, "").toLowerCase() }
function attentionMatches(state: LauncherState, value: HostMessage) {
  return !!state.environment && value.profileId === state.currentProfileId && pathKey(value.pythonPath) === pathKey(state.environment.pythonPath)
}
export function reduceHost(state: LauncherState, message: HostMessage): LauncherState {
  switch (message.type) {
    case "environmentSwitching": return { ...state, switchingEnvironment: true }
    case "environmentSelected": return { ...state, switchingEnvironment: false }
    case "snapshot": {
      if (!message.state || typeof message.state !== "object" || Array.isArray(message.state)) return state
      const next = { ...state, ...message.state } as LauncherState
      if (message.state.tela && typeof message.state.tela === "object") next.tela = { ...state.tela, ...message.state.tela }
      if (message.state.settings && typeof message.state.settings === "object" && !Array.isArray(message.state.settings)) {
        const incoming = message.state.settings
        next.settings = { ...state.settings, ...incoming,
          network: { ...state.settings.network, ...(incoming.network && typeof incoming.network === "object" ? incoming.network : {}) } }
      }
      const changed = state.currentProfileId !== next.currentProfileId || ["comfyPath", "pythonPath", "gitPath"].some(key => pathKey(state.environment?.[key as keyof NonNullable<LauncherState["environment"]>]) !== pathKey(next.environment?.[key as keyof NonNullable<LauncherState["environment"]>]))
      next.componentPages = mergeComponentPages(changed ? {} : state.componentPages, message.state.componentPages)
      if (next.attention && !attentionMatches(next, { type: "attention", ...next.attention })) next.attention = null
      for (const key of ["versions", "plugins", "packages", "diagnostics", "logs", "profiles"] as const) if (!Array.isArray(next[key])) next[key] = []
      return next
    }
    case "status": return { ...state, status: String(message.message ?? ""), running: !!message.running, launchState: message.launchState ?? (message.running ? "Running" : "Stopped"), taskBusy: !!message.taskBusy,
      comfyAddress: message.comfyAddress === null ? null : typeof message.comfyAddress === "string" ? message.comfyAddress : state.comfyAddress }
    case "launcherUpdate": return { ...state, launcherUpdate: { message: String(message.message ?? ""), busy: !!message.busy } }
    case "tela.status": return { ...state, tela: { ...state.tela, installed: !!message.installed, available: !!message.available, ready: !!message.ready,
      version: String(message.version ?? ""), variant: String(message.variant ?? ""), message: String(message.message ?? state.tela.message),
      assets: Array.isArray(message.assets) ? message.assets : state.tela.assets } }
    case "tela.job": {
      const status = String(message.status ?? "idle")
      const starting = status === "submitting"
      return { ...state, tela: { ...state.tela, jobId: typeof message.id === "string" ? message.id : null, jobStatus: status,
        jobMessage: String(message.message ?? ""), progress: Number(message.progress ?? 0),
        busy: ["submitting", "queued", "in_progress", "cancelling"].includes(status),
        previewUrl: starting ? null : state.tela.previewUrl, output: starting ? null : state.tela.output } }
    }
    case "tela.preview": return message.jobId === state.tela.jobId && typeof message.url === "string" && message.url.startsWith("data:image/png;base64,")
      ? { ...state, tela: { ...state.tela, previewUrl: message.url } } : state
    case "tela.output": return typeof message.jobId === "string" && message.jobId === state.tela.jobId && typeof message.name === "string" && typeof message.url === "string" && message.url.startsWith("https://outputs.launcher.local/")
      ? { ...state, tela: { ...state.tela, output: { jobId: message.jobId, name: message.name, url: message.url } } } : state
    case "tela.models.result": return { ...state, tela: { ...state.tela, models: Array.isArray(message.models) ? message.models : state.tela.models } }
    case "tela.update": return { ...state, tela: { ...state.tela, updateMessage: String(message.message ?? state.tela.updateMessage), updateBusy: !!message.busy,
      updatePercent: typeof message.percent === "number" ? message.percent : null,
      version: String(message.version ?? state.tela.version), variant: String(message.variant ?? state.tela.variant),
      assets: Array.isArray(message.assets) ? message.assets : state.tela.assets } }
    case "attention": {
      if (!attentionMatches(state, message) || !message.state || typeof message.state !== "object") return state
      const value = { profileId: message.profileId, pythonPath: message.pythonPath, ...message.state }
      return attentionMatches(state, { type: "attention", ...value }) ? { ...state, attention: value } : state
    }
    case "components": return message.profileId === state.currentProfileId && (!message.currentProfileId || message.currentProfileId === state.currentProfileId) ? { ...state, componentPages: mergeComponentPages(state.componentPages, message.pages) } : state
    case "versions": return Array.isArray(message.items) ? { ...state, versions: message.items } : state
    case "diagnostics": return Array.isArray(message.items) ? { ...state, diagnostics: message.items } : state
    case "logs": return Array.isArray(message.logs) ? { ...state, logs: message.logs.map(String) } : state
    case "log": {
      if (typeof message.line !== "string") return state
      const logs = [...state.logs, message.line]
      if (logs.length > 4000) logs.splice(0, 1000)
      return { ...state, logs }
    }
    default: return state
  }
}
let current = initialState
const listeners = new Set<() => void>()
let frame = 0
function notifyListeners() {
  if (!frame) frame = requestAnimationFrame(() => { frame = 0; listeners.forEach(listener => listener()) })
}
subscribe(message => {
  const next = reduceHost(current, message)
  if (next === current) return
  current = next
  if (message.type === "snapshot") applyTheme(current.theme)
  notifyListeners()
})
export function useLauncher() { return useSyncExternalStore(listener => { listeners.add(listener); return () => { listeners.delete(listener) } }, () => current) }
export function getLauncherState() { return current }
export function environmentBlocked(state: LauncherState) { return !state.environment || state.switchingEnvironment || state.taskBusy || state.running || ["Starting", "Stopping"].includes(state.launchState) }
