import type { ComponentDetection, ComponentOption, ComponentPageState, GitReference, LauncherState, PluginInfo } from "../../bridge/contracts"
import { environmentBlocked } from "../../state/launcher"

export type Component = "python" | "torch" | "packages" | "git"
export type PageProps = { state: LauncherState; notify: (message: string) => void }

export const componentCopy: Record<Component, { title: string; description: string }> = {
  python: { title: "Python 版本管理", description: "检测当前解释器与虚拟环境；安装或切换时由启动器准备兼容的独立环境。" },
  torch: { title: "CUDA 运行环境", description: "选择 CUDA 版本后，启动器会在当前 ComfyUI 的独立 Python 环境中安装匹配的 PyTorch 依赖。显卡驱动与系统 CUDA Toolkit 信息供查看。" },
  packages: { title: "依赖包管理", description: "读取当前解释器实际安装的软件包，支持搜索、指定版本安装、更新及卸载。PyTorch 配套依赖由 CUDA 页面管理。" },
  git: { title: "Git 版本管理", description: "检测启动器实际使用的 Git 路径与版本，安装和切换由启动器私有工具目录管理，不修改系统 Git。" },
}

export const timestamp = (value?: string | null) => Date.parse(value ?? "") || 0
export function prettyDate(value?: string | null) {
  if (!value) return "—"
  const date = new Date(value)
  if (Number.isNaN(date.getTime())) return value
  const pad = (number: number) => String(number).padStart(2, "0")
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())} ${pad(date.getHours())}:${pad(date.getMinutes())}:${pad(date.getSeconds())}`
}

// A dialog/request belongs to both the profile and its actual component paths.
export function environmentKey(state: LauncherState) {
  return JSON.stringify([state.currentProfileId, state.environment?.comfyPath, state.environment?.pythonPath, state.environment?.gitPath])
}
export const blocked = (state: LauncherState) => !state.currentProfileId || environmentBlocked(state)
export function detected(page?: ComponentPageState) { return !!(page?.detection && timestamp(page.detectedAt)) }
export function componentReady(state: LauncherState, component: Component) {
  const page = state.componentPages[component]
  return !blocked(state) && detected(page) && !page?.loading && page?.hasCatalog === true
}
export function componentBlockReason(state: LauncherState, component: Component) {
  const page = state.componentPages[component]
  if (!state.environment || !state.currentProfileId) return "请先选择或添加 ComfyUI 环境。"
  if (state.running || ["Starting", "Stopping"].includes(state.launchState)) return "请先停止 ComfyUI，再修改组件。"
  if (state.taskBusy) return "请等待当前任务完成。"
  if (!detected(page)) return "请等待当前环境检测完成。"
  if (page?.loading) return "正在更新检测与版本目录，请稍候。"
  if (page?.hasCatalog !== true) return "兼容目录尚未验证，请刷新 / 重试后再安装。"
  return ""
}

export function stableVersions(items: GitReference[]) {
  return items.filter(item => item.kind === "稳定版" && /^v?\d+(\.\d+){1,3}$/.test(item.name ?? ""))
}
export function pluginName(plugin: PluginInfo) { return plugin.displayName ?? plugin.name.replace(/\.disabled$/i, "") }
export function requiredPlugin(plugin: PluginInfo, requiredName: string) {
  return [pluginName(plugin), plugin.name.replace(/\.disabled$/i, "")].some(name => name.toLowerCase() === (requiredName || "ComfyUI-ChuangJie").toLowerCase())
}
export function repositoryLink(remote: string) {
  const value = remote.trim().replace(/^git@github\.com:/i, "https://github.com/").replace(/\.git\/?$/i, "")
  try { const url = new URL(value); return ["https:", "http:"].includes(url.protocol) ? url.href : null } catch { return null }
}

export function detectionRows(component: Component, d: ComponentDetection): [string, string][] {
  if (component === "python") return [["Python 版本", d.pythonVersion], ["实际解释器", d.pythonPath], ["基础解释器", d.basePythonPath], ["虚拟环境", d.isVenv ? "是" : "否"], ["兼容标签 / 平台", [d.pythonTag, d.platform].filter(Boolean).join(" / ")]]
  if (component === "git") return [["Git 版本", d.gitVersion], ["实际 Git 路径", d.gitPath]]
  if (component === "torch") return [["实际解释器", d.pythonPath], ["PyTorch", d.torchVersion], ["torchvision", d.torchVisionVersion], ["torchaudio", d.torchAudioVersion], ["配套 CUDA 运行时", d.cudaRuntime || "未检测到 CUDA 运行时"], ["CUDA 可用", d.cudaAvailable ? "是" : "否"], ["系统 CUDA Toolkit", d.toolkitVersion || "未检测到"], ["显卡驱动", d.driverVersion || "未检测到"], ["显卡", (d.gpuNames ?? []).join(" / ") || "未检测到"], ["GPU 计算能力", (d.gpuComputeCapabilities ?? []).join(" / ") || "未检测到"], ["驱动支持 CUDA", d.driverCuda || "未检测到"]]
  return [["实际解释器", d.pythonPath], ["Python 版本", d.pythonVersion], ["已安装包", String((d.packages ?? []).length)]]
}
export function isCurrentComponent(component: Component, option: ComponentOption, page?: ComponentPageState) {
  const actual = page?.detection
  if (!actual || !detected(page)) return false
  const exact = (a?: string, b?: string) => !!a && !!b && a.trim() === b.trim()
  if (component === "python") return exact(option.version, actual.pythonVersion)
  if (component === "git") return exact(option.version, actual.gitVersion)
  if (component !== "torch" || !Array.isArray(option.packages) || !exact(option.version, actual.torchVersion)) return false
  const pinned = new Map(option.packages.map(value => value.split("==") as [string, string]))
  if (pinned.size !== 3 || !exact(pinned.get("torch"), actual.torchVersion) || !exact(pinned.get("torchvision"), actual.torchVisionVersion) || !exact(pinned.get("torchaudio"), actual.torchAudioVersion)) return false
  return option.cuda === "cpu" ? !actual.cudaRuntime : exact(option.cuda, actual.cudaRuntime)
}
export function cudaOptions(page?: ComponentPageState) {
  const options = new Map<string, ComponentOption>()
  for (const option of page?.options ?? []) {
    const cuda = option.cuda
    if (!option.id || !cuda || !/^\d+\.\d+$/.test(cuda)) continue
    if (!options.has(cuda) || isCurrentComponent("torch", option, page)) options.set(cuda, option)
  }
  return [...options.values()]
}
export function componentSummary(state: LauncherState, component: Component) {
  const page = state.componentPages[component]
  if (!state.environment || !state.currentProfileId) return "请先选择或添加 ComfyUI 环境"
  if (!detected(page) || !page?.detection) return "可用版本 · 当前版本检测中"
  const detection = page.detection
  if (component === "packages") return `已安装软件包 · 共 ${(detection.packages ?? []).length} 个`
  if (component === "torch") {
    if (!detection.cudaRuntime) return "当前未检测到 CUDA 运行时"
    return `当前 CUDA ${detection.cudaRuntime}${detection.cudaAvailable ? "" : " · GPU 加速不可用"}`
  }
  const version = component === "python" ? detection.pythonVersion : detection.gitVersion
  if (!version) return "可用版本 · 未检测到当前版本"
  return `可用版本 · 当前启用 ${version}`
}
export function componentFeedback(state: LauncherState, component: Component) {
  const page = state.componentPages[component]
  const messages: string[] = []
  if (page?.loading) messages.push("正在更新检测与版本列表，已有缓存继续显示。")
  if (page?.error) messages.push(`加载失败：${page.error}。请点击“刷新列表”重试。`)
  if (page && !page.hasCatalog && page.options.length) messages.push("兼容目录尚未验证，历史选项仅供查看，请刷新后再安装。")
  if (detected(page)) messages.push(...(page?.detection?.warnings ?? []))
  return messages.join("\n")
}
export function packageName(value: string) { return value.trim().split(/[=<>!~\[;\s]/, 1)[0].toLowerCase().replace(/[-_.]+/g, "-") }
export function isTorchPackage(value: string) { return ["torch", "torchvision", "torchaudio"].includes(packageName(value)) }
export function isEnvironmentTool(value: string) { return ["pip", "setuptools", "wheel", "distribute", "ensurepip", "virtualenv"].includes(packageName(value)) }
export function validPackage(value: string) { return /^[A-Za-z0-9][A-Za-z0-9._-]*(?:==[A-Za-z0-9][A-Za-z0-9.!+_-]*)?$/.test(value) }
export function packageIssue(value: string): "torch" | "protected" | "invalid" | "" {
  if (isEnvironmentTool(value)) return "protected"
  if (isTorchPackage(value)) return "torch"
  return validPackage(value) ? "" : "invalid"
}

export function componentStatus(state: LauncherState, component: Component, page = state.componentPages[component]) {
  const messages: string[] = []
  if (!state.environment) messages.push("请先选择或添加 ComfyUI 环境。")
  else if (!page) messages.push("正在加载环境检测与版本目录。")
  if (page?.loading) messages.push("正在加载 / 后台更新；已有缓存继续显示。")
  if (detected(page)) messages.push(`最近检测（缓存） ${prettyDate(page.detectedAt)}`)
  else if (state.environment) messages.push("检测尚未完成，不能作为当前安装状态。")
  if (page?.catalogAt) messages.push(`版本目录缓存 ${prettyDate(page.catalogAt)}`)
  if (page && !page.hasCatalog && page.options.length) messages.push("兼容条件已变化或目录未验证；历史选项仅供查看，请刷新后再安装。")
  if (page?.error) messages.push(`加载失败：${page.error}。保留有效缓存，请点击刷新 / 重试。`)
  if (detected(page)) messages.push(...(page.detection?.warnings ?? []))
  return messages.join("\n") || "等待环境信息，请刷新 / 重试。"
}
export function componentEmpty(state: LauncherState, component: Component, page = state.componentPages[component], search = "") {
  if (!state.environment) return "请先选择或添加环境。"
  if (component === "packages" && detected(page)) return search ? "没有匹配的软件包。" : "成功读取，当前环境没有已安装软件包。"
  if (page?.hasCatalog) return component === "torch" ? "当前 Python、显卡和驱动没有匹配的 CUDA 版本。" : "无适用版本。"
  return page?.error ? "获取失败，请点击刷新 / 重试。" : "正在加载检测与可用版本。"
}
