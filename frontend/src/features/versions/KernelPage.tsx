import { useEffect, useState } from "react"
import { Braces, Check, Download, FolderPlus } from "lucide-react"
import { sendCommand } from "../../bridge/client"
import { PresenceDialog } from "../../components/motion"
import { Button } from "../../components/ui/button"
import { EnvironmentTools } from "./EnvironmentTools"
import { blocked, stableVersions, type PageProps } from "./model"
import { EmptyRow, RefreshButton, usePageVisibility } from "./parts"
import "./environment-workspace.css"

const beijing = new Intl.DateTimeFormat("sv-SE", {
  timeZone: "Asia/Shanghai", dateStyle: "short", timeStyle: "medium", hourCycle: "h23",
})

export function KernelPage({ state, notify, navigate }: PageProps & { navigate?: (route: string) => void }) {
  const { root, active } = usePageVisibility("versions")
  return <div ref={root} className="versions-feature environment-workspace">
    <KernelWorkspace key={state.currentProfileId} state={state} notify={notify} active={active} />
    {navigate && <EnvironmentTools state={state} active={active} navigate={navigate} />}
  </div>
}

function KernelWorkspace({ state, notify, active }: PageProps & { active: boolean }) {
  const [selection, setSelection] = useState("")
  const [confirm, setConfirm] = useState(false)
  const versions = state.environment ? stableVersions(state.versions) : []
  const current = versions.find(item => item.isCurrent)
  const selected = versions.find(item => item.name === selection) ?? current ?? versions[0]
  const working = state.taskBusy || state.switchingEnvironment || ["Starting", "Stopping"].includes(state.launchState)
  const disabled = blocked(state) || !selected || selected.isCurrent
  useEffect(() => { setConfirm(false) }, [active, selected?.name, current?.name])
  function switchVersion() {
    setConfirm(false)
    if (!active || disabled) return
    if (!sendCommand("kernel.switch", { revision: selected.name, profileId: state.currentProfileId })) notify("未能提交版本切换。")
  }
  function installFirstEnvironment() {
    if (!active || state.environment || working) return
    if (!sendCommand("kernel.installFirst")) notify("未能开始 ComfyUI 环境初始化。")
  }
  return <>
    <section className="workspace-panel workspace-binding">
      <span className="workspace-icon"><Braces size={19} /></span>
      <div><h1>{state.environment?.name ?? "尚未添加 ComfyUI 环境"}</h1><p>{state.environment?.comfyPath ?? "首次使用可安装并初始化 ComfyUI，也可以添加本机已有环境。"}</p></div>
      <div className="workspace-actions">
        {!state.environment && <Button data-command="kernel.installFirst" disabled={working || state.running} onClick={installFirstEnvironment}><Download size={16} />安装并初始化 ComfyUI</Button>}
        <Button variant="outline" disabled={working || state.running} onClick={() => sendCommand("environment.add")}><FolderPlus size={16} />添加本机环境</Button>
      </div>
    </section>
    <section className="workspace-panel" aria-labelledby="kernelHeading">
      <header className="workspace-panel-heading">
        <div><h2 id="kernelHeading">ComfyUI 内核</h2><p className="kernel-version-count">{versions.length} 个稳定版本 · 上下滚动查看</p>
          <p id="kernelSummary">当前版本 <strong>{state.environment ? current?.name ?? "待读取" : "—"}</strong></p>
        </div>
        <RefreshButton id="refreshVersions" label="刷新版本列表" disabled={working || !state.environment || !state.currentProfileId} onClick={() => sendCommand("kernel.refresh")} />
      </header>
      <div className="kernel-list" role="region" aria-label="ComfyUI 版本列表">
        <table className="kernel-table">
          <thead><tr><th scope="col">内核版本</th><th scope="col">发布时间 / Git 提交时间<span className="kernel-zone">（北京时间）</span></th><th scope="col" aria-label="选择" /></tr></thead>
          <tbody id="versionRows">
            {!versions.length && <EmptyRow columns={3}>{state.environment ? "暂无正式版，请刷新列表。" : "初始化环境后，这里会显示可切换的 ComfyUI 正式版。"}</EmptyRow>}
            {versions.map(item => {
              const checked = selected?.name === item.name
              const published = item.publishedAt && Number.isFinite(Date.parse(item.publishedAt)) ? item.publishedAt : null
              const commit = /T.*(?:Z|[+-]\d{2}:\d{2})$/i.test(item.date) && Number.isFinite(Date.parse(item.date)) ? item.date : null
              const timestamp = published ?? commit
              return <tr key={item.name} className={checked ? "is-selected" : undefined} onClick={() => setSelection(item.name)}>
                <td><button type="button" className="kernel-version-button" aria-pressed={checked}>{item.name}</button>
                  {item.isCurrent && <span className="kernel-current-label">当前</span>}</td>
                <td>{timestamp ? <><time dateTime={timestamp}>{beijing.format(new Date(timestamp))}</time>{!published && <span className="kernel-zone">（Git 提交时间）</span>}</> : "—"}</td>
                <td><span className="kernel-tick" aria-hidden="true"><Check size={14} strokeWidth={3} /></span></td>
              </tr>
            })}
          </tbody>
        </table>
      </div>
      {!state.environment && <p className="workspace-hint">首次初始化会安装 ComfyUI、Python 和运行依赖。安装盘至少需要 15 GB 可用空间。</p>}
      <footer className="kernel-select-footer">
        <span aria-live="polite">{state.running ? "请先停止 ComfyUI 再切换版本" : selected ? `已选择 ${selected.name}` : "请选择版本"}</span>
        <Button data-command="kernel.switch" disabled={disabled} onClick={() => setConfirm(true)}>切换版本</Button>
      </footer>
      <PresenceDialog open={active && confirm && !disabled} onOpenChange={setConfirm} title="确认切换内核版本"
        description={`${state.environment?.name} · ${current?.name ?? "当前版本"} → ${selected?.name}`}>
        <p>将自动检查依赖，仅补装或更新必要的软件包。切换失败时会尝试恢复原版本。</p>
        <div className="dialog-actions"><Button variant="outline" onClick={() => setConfirm(false)}>取消</Button>
          <Button disabled={disabled} onClick={switchVersion}>确认切换</Button></div>
      </PresenceDialog>
    </section>
  </>
}
