import type { HostMessage } from "./contracts"

const listeners = new Set<(message: HostMessage) => void>()
let switchingEnvironment = false
function needsEnvironment(command: string, payload: Record<string, unknown>) {
  return /^(components|attention|packages|plugins|kernel|folder|patches)\./.test(command)
    || ["environment.save", "environment.remove", "environment.check", "environment.exportSnapshot", "launcher.start", "settings.reset", "settings.showLaunchCommand"].includes(command)
    || (command === "settings.setValue" && payload.scope === "launch")
}
export function receive(value: unknown) {
  if (!value || typeof value !== "object" || Array.isArray(value)) return
  const message = value as HostMessage
  if (typeof message.type !== "string") return
  if (message.type === "environmentSelected") switchingEnvironment = false
  for (const listener of [...listeners]) listener(message)
}
function receiveEvent(event: MessageEvent) { receive(event.data) }
// This module is evaluated once. React effect replay cannot install a second host listener.
window.chrome?.webview?.addEventListener("message", receiveEvent)
if (import.meta.hot) import.meta.hot.dispose(() => window.chrome?.webview?.removeEventListener("message", receiveEvent))
export function subscribe(listener: (message: HostMessage) => void) {
  listeners.add(listener)
  return () => { listeners.delete(listener) }
}
export function sendCommand(command: string, payload: Record<string, unknown> = {}): boolean {
  const bridge = window.chrome?.webview
  if (!bridge) {
    receive({ type: "toast", message: "请在创界启动器中运行此操作。" })
    return false
  }
  if (switchingEnvironment && (needsEnvironment(command, payload) || command === "environment.select")) {
    receive({ type: "toast", message: "正在切换环境，请等待当前环境更新。" })
    return false
  }
  if (command === "environment.select") {
    switchingEnvironment = true
    receive({ type: "environmentSwitching" })
  }
  try { bridge.postMessage({ command, payload }) }
  catch (error) {
    if (command === "environment.select") receive({ type: "environmentSelected" })
    throw error
  }
  return true
}

export function sendCommandWithFiles(command: string, payload: Record<string, unknown>, files: File[]): boolean {
  const bridge = window.chrome?.webview
  if (!bridge?.postMessageWithAdditionalObjects) {
    receive({ type: "toast", message: "当前宿主不支持直接传入本地文件。" })
    return false
  }
  try { bridge.postMessageWithAdditionalObjects({ command, payload }, files); return true }
  catch (error) { receive({ type: "toast", message: error instanceof Error ? error.message : "本地文件传入失败。" }); return false }
}
