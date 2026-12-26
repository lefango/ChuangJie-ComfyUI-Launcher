import { useEffect, useRef, useState } from "react"
import { LoaderCircle } from "lucide-react"
import { Button } from "../../components/ui/button"
import { sendCommand } from "../../bridge/client"
import type { LauncherState } from "../../bridge/contracts"

// Shared across both controls. One explicit request, even during rapid navigation.
let pending: { key: string; at: number; action: string } | null = null
let lastRequested: { key: string; at: number } | null = null
const keyFor = (state: LauncherState) => `${state.currentProfileId}|${state.environment?.pythonPath.toLowerCase()}|${state.environment?.comfyPath.toLowerCase()}`
export function requestAttention(state: LauncherState, manual = false, action = "check") {
  if (!state.environment || state.switchingEnvironment || state.taskBusy || ["Starting", "Stopping"].includes(state.launchState)) return false
  const key = keyFor(state)
  if (pending?.key === key && Date.now() - pending.at < 30000) return false
  if (!manual && lastRequested?.key === key && Date.now() - lastRequested.at < 5000) return false
  if ((state.attention?.loading && pending?.key === key && Date.now() - pending.at < 30000) || (action === "install" && state.running)) return false
  pending = { key, at: Date.now(), action }
  if (!sendCommand(`attention.${action}`)) { pending = null; return false }
  lastRequested = { key, at: Date.now() }
  return true
}
export function AttentionControl({ state }: { state: LauncherState }) {
  const [, rerender] = useState(0)
  const seen = useRef(state.attention)
  useEffect(() => {
    if (seen.current !== state.attention && state.attention && !state.attention.loading) pending = null
    seen.current = state.attention
  }, [state.attention])
  useEffect(() => { const timer = setInterval(() => rerender(value => value + 1), 1000); return () => clearInterval(timer) }, [])
  const value = state.attention
  const waiting = pending?.key === keyFor(state) && Date.now() - pending.at < 30000
  const expired = pending?.key === keyFor(state) && !waiting
  const blocked = !state.environment || state.taskBusy || ["Starting", "Stopping"].includes(state.launchState) || waiting || (!!value?.loading && !expired)
  function run(action: string) { requestAttention(state, true, action); rerender(value => value + 1) }
  return <div className="attention-management">
    <p className="attention-status" data-attention-status role="status">{[
      value?.checked ? `SageAttention：${value.available ? "可用" : "不可用，需要安装 / 修复"}` : "SageAttention：未检测。",
      value?.version && `SageAttention 版本：${value.version}`, value?.tritonVersion && `triton-windows 版本：${value.tritonVersion}`,
      state.environment && `当前解释器：${state.environment.pythonPath}`, waiting && "正在处理，等待宿主验证结果。",
      value?.message, value?.error && `检测 / 准备失败：${value.error}`, expired && "检测超时，请重新检测。",
    ].filter(Boolean).join("\n")}</p>
    <div className="launcher-inline-actions"><Button variant="outline" data-command="attention.check" disabled={blocked} onClick={() => run("check")}>{waiting && <LoaderCircle className="spinner" />}检测 SageAttention</Button>
      <Button variant="outline" data-command="attention.install" disabled={blocked || state.running} onClick={() => run("install")}>安装 / 修复 SageAttention</Button></div>
    <p className="attention-help">选择 Sage 启动时，启动器直接复用已安装组件，不再每次启动检测或下载；只有 ComfyUI 因缺少 SageAttention / Triton 启动失败时才提示安装。Windows 组件来自 woct0rdho 维护的 SageAttention 与 triton-windows，安装到独立组件目录，不替换 PyTorch。</p>
  </div>
}
