// Wire names follow the existing System.Text.Json (Web) contract.
export type Theme = "gold" | "aurora" | "nebula" | "light"

export const themeNames: Record<Theme, string> = {
  gold: "黑曜鎏金",
  aurora: "极光冰境",
  nebula: "绮紫星轨",
  light: "云水青瓷",
}

export function normalizeTheme(theme: unknown): Theme {
  const value = String(theme ?? "").trim().toLowerCase()
  if (value === "aurora" || value === "nebula" || value === "light") return value
  return "gold"
}

export type LaunchDestination = "canvas" | "browser"
export type TelaMode = "full-reference" | "text-to-video" | "first-last-frame"
export type TelaAssetKind = "image" | "video" | "audio"
export interface TelaModelInfo { id: string; name: string; family: string; capabilities: string[]; isUpscaler: boolean }
export interface TelaReleaseOption { version: string; variant: string; size?: number | null; local?: boolean }
export interface TelaOutput { jobId: string; name: string; url: string }
export interface TelaState {
  installed: boolean; available: boolean; ready: boolean; version: string; variant: string; message: string; busy: boolean
  jobId: string | null; jobStatus: string; jobMessage: string; progress: number; output: TelaOutput | null; previewUrl: string | null
  updateMessage: string; updateBusy: boolean; updatePercent: number | null; assets: TelaReleaseOption[]
  models: TelaModelInfo[]
}

export interface Environment {
  id: string; name: string; rootPath: string; comfyPath: string; pythonPath: string; gitPath: string
}
export interface GitReference {
  name: string; commitHash: string; subject: string; date: string; kind: string; isCurrent: boolean; publishedAt?: string | null; shortHash?: string
}
export interface PluginInfo {
  name: string; displayName?: string; displayRemote?: string; enabled: boolean; isGit: boolean; remote: string; updatedAt?: string
}
export interface PythonPackage { name: string; version: string }
export interface ComponentOption {
  id: string; version: string; detail: string; source: string; packages?: string[]; indexUrl?: string; pythonTag?: string; cuda?: string
}
export interface ComponentDetection {
  pythonPath: string; pythonVersion: string; basePythonPath: string; pythonTag: string; platform: string; isVenv: boolean
  gitPath: string; gitVersion: string; torchVersion: string; torchVisionVersion: string; torchAudioVersion: string
  cudaRuntime: string; driverVersion: string; driverCuda: string; gpuComputeCapabilities: string[]; gpuNames: string[]
  toolkitVersion: string; cudaAvailable: boolean; packages: PythonPackage[]; warnings: string[]
}
export interface ComponentPageState {
  component: string; key: string; detection?: ComponentDetection | null; options: ComponentOption[]; hasCatalog: boolean
  loading: boolean; error?: string | null; detectedAt?: string | null; catalogAt?: string | null; catalogCompatibility?: string | null
}
export interface AttentionState {
  profileId: string; pythonPath: string; available?: boolean; version?: string; tritonVersion?: string
  loading?: boolean; message?: string; error?: string
  checked?: boolean
}
export interface LauncherState {
  mirrors?: import("../features/settings/MirrorSources").Mirrors
  appVersion: string; theme: string; status: string; running: boolean; launchState: string; taskBusy: boolean
  comfyAddress: string | null
  currentProfileId: string | null; environment: Environment | null; profiles: Environment[]
  switchingEnvironment?: boolean
  launch: Record<string, string | number | boolean | string[]>
  settings: { autoOpenBrowser: boolean; autoUpdatePlugins: boolean; browserPath: string; launchDestination: LaunchDestination; network: Record<string, string> }
  launcherUpdate: { message: string; busy: boolean }
  tela: TelaState
  componentPages: Record<string, ComponentPageState>; attention: AttentionState | null; canRollbackComponents: boolean
  versions: GitReference[]; plugins: PluginInfo[]; packages: PythonPackage[]
  diagnostics: { name: string; passed: boolean; detail: string }[]; logs: string[]; requiredPluginName: string
}
// Event-specific data is validated by its consumer. Unknown events stay forward compatible.
// eslint-disable-next-line @typescript-eslint/no-explicit-any
export interface HostMessage { type: string; [key: string]: any }
export interface WebViewBridge {
  postMessageWithAdditionalObjects?(message: { command: string; payload: Record<string, unknown> }, files: File[]): void
  postMessage(message: { command: string; payload: Record<string, unknown> }): void
  addEventListener(type: "message", listener: (event: MessageEvent) => void): void
  removeEventListener(type: "message", listener: (event: MessageEvent) => void): void
}
declare global {
  interface Window {
    chrome?: { webview?: WebViewBridge }
    launcherNativeWindowFrame?: boolean
    launcherInitialTheme?: string
    launcherUi?: { navigate: (route: string) => void; setTheme: (theme: string) => void; receive: (message: unknown) => void; appendLog: (line: string) => void; version: string }
  }
}
