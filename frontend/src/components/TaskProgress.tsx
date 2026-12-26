import { useEffect, useState } from "react"
import { subscribe, sendCommand } from "../bridge/client"
import type { HostMessage } from "../bridge/contracts"
import { PresenceDialog } from "./motion"
import { Button } from "./ui/button"

const stages = new Set(["准备 Python", "安装 Python", "准备 Git", "配置 Git", "准备 ComfyUI 内核", "创建独立运行环境", "下载并安装 PyTorch", "下载并安装 ComfyUI 依赖", "验证依赖与版本", "执行环境健康检查"])
export function TaskProgress() {
  const [tasks, setTasks] = useState<Map<string, HostMessage>>(() => new Map())
  useEffect(() => subscribe(message => {
    if (message.type !== "progress" && message.type !== "progressDone") return
    const operation = typeof message.operation === "string" ? message.operation : "initialization"
    setTasks(previous => {
      const next = new Map(previous)
      if (message.type === "progressDone") next.delete(operation)
      else {
        const percent = Number.isFinite(message.percent) ? Math.min(100, Math.max(0, Math.floor(message.percent))) : null
        const value = operation === "initialization" ? Math.max(next.get(operation)?.percent ?? 0, percent ?? 0) : percent
        next.delete(operation); next.set(operation, { ...message, operation, percent: value })
      }
      return next
    })
  }), [])
  const current = [...tasks.values()].at(-1)
  const operation = current?.operation ?? "initialization"
  const componentUpdate = operation === "componentUpdate"
  const updating = operation !== "initialization", percent = current?.percent
  const title = operation === "launcherUpdate" ? `启动器更新 ${current?.version ?? ""}`.trim() : operation === "pluginUpdate" ? current?.title ?? "插件更新" : updating ? current?.title ?? "环境组件管理" : "ComfyUI 首次初始化"
  const detail = updating ? String(current?.detail ?? "正在处理").slice(0, 120) : percent === 100 ? "初始化完成" : stages.has(current?.detail) ? current?.detail : "正在初始化环境"
  const speed = Number.isFinite(current?.bytesPerSecond) && current!.bytesPerSecond >= 0 ? `${(current!.bytesPerSecond / 1048576).toFixed(1)} MiB/s` : "—"
  const seconds = current?.remainingSeconds
  const eta = Number.isFinite(seconds) && seconds >= 0 ? seconds < 60 ? `${Math.ceil(seconds)}秒` : `${Math.ceil(seconds / 60)}分` : "计算中"
  return <><div id="dependencyProgress" hidden={!current} aria-hidden="true" />
    <PresenceDialog open={!!current} onOpenChange={() => {}} title={title} description={detail} busy className="launcher-runtime-progress-card">
      <div id="dependencyName" className="progress-title" hidden={componentUpdate}>{title}</div><p id="dependencyDetail" className="progress-detail" hidden={componentUpdate}>{detail}</p>
      <div id="dependencyTrack" className="progress-track" role="progressbar" aria-label={updating ? "更新进度" : "首次初始化总进度"} aria-valuemin={0} aria-valuemax={100} aria-valuenow={percent ?? undefined}><div id="dependencyFill" className={percent === null ? "indeterminate" : ""} style={{ width: percent === null ? "35%" : `${percent ?? 0}%` }} /></div>
      {(!componentUpdate || percent !== null || speed !== "—") && <div className="progress-meta"><strong id="dependencyPercent">{percent === null ? "正在处理…" : `${operation === "pluginUpdate" ? "当前阶段" : componentUpdate ? "当前文件" : updating ? "下载进度" : "总进度"} ${percent ?? 0}%`}</strong><span id="dependencySpeed">下载速度 {speed}</span><span id="dependencyEta">预计剩余 {eta}</span></div>}
      <div className="dialog-actions"><Button id="progressCancel" variant="outline" data-command="progress.cancel" disabled={current?.cancellable === false} onClick={() => sendCommand("progress.cancel", { operation })}>取消</Button></div>
    </PresenceDialog></>
}
