import { useEffect, useState } from "react"
import { Box, Clock3, Cpu, Download, FileText, FolderCog, PackagePlus, Plus, ShieldCheck, Terminal } from "lucide-react"
import { sendCommand } from "../../bridge/client"
import type { LauncherState } from "../../bridge/contracts"
import { PresenceDialog } from "../../components/motion"
import { Button } from "../../components/ui/button"
import { environmentBlocked } from "../../state/launcher"
import { requestAttention } from "../settings/AttentionControl"

type ToolDialog = { kind: "install"; name: string; command: () => void } | { kind: "terminal" }

export function EnvironmentTools({ state, active, navigate }: { state: LauncherState; active: boolean; navigate: (route: string) => void }) {
  const [dialog, setDialog] = useState<ToolDialog | null>(null)
  const blocked = environmentBlocked(state)
  const target = state.switchingEnvironment ? null : state.environment
  const detection = target ? state.componentPages.torch?.detection ?? state.componentPages.python?.detection : undefined
  const installed = state.componentPages.packages?.detection?.packages ?? state.packages
  const packageVersion = (name: string) => installed.find(item => item.name.toLowerCase().replaceAll("_", "-") === name)?.version
  useEffect(() => {
    setDialog(null)
  }, [active, state.currentProfileId])
  const installedDependencies = () => {
    navigate("environment")
    requestAnimationFrame(() => document.getElementById("packageSearch")?.focus())
  }
  const tools = [
    { title: "已安装依赖", detail: "查看包名、版本及卸载入口", icon: Box, disabled: !target, run: installedDependencies },
    { title: "安装依赖", detail: "指定包名与版本", icon: PackagePlus, disabled: blocked, run: () => {
      navigate("environment")
      requestAnimationFrame(() => document.getElementById("packageName")?.focus())
    } },
    { title: "安装 Wheel", detail: "选择本地 .whl 文件", icon: Download, disabled: blocked, run: () => sendCommand("packages.installWheel") },
    { title: "安装 Requirements", detail: "安装 ComfyUI 内核依赖", icon: FileText, disabled: blocked, run: () => setDialog({ kind: "install", name: "requirements.txt", command: () => sendCommand("packages.installRequirements") }) },
    { title: "环境诊断", detail: "检查解释器与依赖", icon: ShieldCheck, disabled: blocked, run: () => {
      sendCommand("environment.check")
      navigate("environment")
    } },
    { title: "Python 命令行", detail: "查看当前解释器启动命令", icon: Terminal, disabled: !target, run: () => setDialog({ kind: "terminal" }) },
  ]
  const acceleration = [
    { name: "Torch", detail: "PyTorch / CUDA 运行时", version: detection?.torchVersion, action: "管理 Torch", run: () => navigate("torch") },
    { name: "Triton", detail: "Windows GPU 计算组件", version: state.attention?.tritonVersion, action: "安装 / 修复", run: () => setDialog({ kind: "install", name: "Triton 与 SageAttention", command: () => requestAttention(state, true, "install") }) },
    { name: "SageAttention", detail: "注意力计算加速组件", version: state.attention?.version, action: "安装 / 修复", run: () => setDialog({ kind: "install", name: "SageAttention 与 Triton", command: () => requestAttention(state, true, "install") }) },
    { name: "xformers", detail: "注意力与模型计算组件", version: packageVersion("xformers"), action: "安装", run: () => installPackage("xformers") },
    { name: "llama-cpp", detail: "llama-cpp-python 推理组件", version: packageVersion("llama-cpp-python"), action: "安装", run: () => installPackage("llama-cpp-python") },
  ]

  function installPackage(name: string) {
    setDialog({ kind: "install", name, command: () => sendCommand("packages.install", { package: name }) })
  }
  return <>
    <section className="workspace-panel">
      <header className="workspace-panel-heading"><h2>当前环境概览</h2><Button variant="outline" onClick={() => navigate("environment")}><FolderCog size={16} />环境设置</Button></header>
      <dl className="workspace-overview">
        <div><dt>环境名称</dt><dd>{target?.name ?? "未配置环境"}</dd></div>
        <div><dt>Python</dt><dd>{[detection?.pythonVersion, detection?.platform].filter(Boolean).join(" · ") || "—"}</dd></div>
        <div><dt>PyTorch / CUDA</dt><dd>{[detection?.torchVersion, detection?.cudaRuntime && `CUDA ${detection.cudaRuntime}`].filter(Boolean).join(" · ") || "—"}</dd></div>
        <div><dt>依赖状态</dt><dd>{!target ? "未配置环境" : state.componentPages.packages?.detection?.packages ? `已检测 · ${installed.length} 个软件包` : "待检测"}</dd></div>
      </dl>
    </section>
    <section className="workspace-panel">
      <header className="workspace-panel-heading"><h2>特殊安装</h2><span className="workspace-source"><Cpu size={15} />计算与加速</span></header>
      <div className="workspace-acceleration">{acceleration.map(tool => <article key={tool.name}>
        <span className="workspace-icon"><Cpu size={17} /></span>
        <h3>{tool.name}</h3><p>{tool.detail}</p><small>{target && tool.version ? `当前 · ${tool.version}` : "版本未检测"}</small>
        <Button variant="outline" disabled={blocked} onClick={tool.run}>{tool.action}</Button>
      </article>)}</div>
    </section>
    <div className="workspace-maintenance">
      <section className="workspace-panel">
        <header className="workspace-panel-heading"><h2>Python 维护工具</h2></header>
        <div className="workspace-tool-grid">{tools.map(({ title, detail, icon: Icon, disabled, run }) => <button type="button" key={title} disabled={disabled} onClick={run}>
          <Icon size={17} /><strong>{title}</strong><small>{detail}</small>
        </button>)}</div>
      </section>
      <section className="workspace-panel">
        <header className="workspace-panel-heading"><h2>快照与备份</h2><Button variant="outline" disabled={blocked} onClick={() => sendCommand("environment.exportSnapshot")}><Plus size={16} />导出快照</Button></header>
        <p className="workspace-empty"><Clock3 size={17} />{state.canRollbackComponents ? "有可用的组件恢复点" : "暂无组件恢复点"}</p>
        <p className="workspace-hint">JSON 快照记录当前环境路径和启动参数。</p>
        {state.canRollbackComponents && <Button variant="outline" onClick={() => navigate("python")}>查看组件恢复点</Button>}
      </section>
      <section className="workspace-panel">
        <header className="workspace-panel-heading"><h2>镜像源</h2></header>
        <p className="workspace-hint">在设置中按下载类型选择镜像、测速或添加自定义地址。</p>
        <div className="workspace-mirror-actions"><Button variant="outline" onClick={() => navigate("mirrors")}>管理镜像源</Button></div>
      </section>
      <section className="workspace-panel workspace-history">
        <span className="workspace-icon"><ShieldCheck size={19} /></span>
        <h2>维护日志</h2><p>查看当前启动器会话的环境检测、安装与版本操作记录。</p>
        <Button variant="outline" onClick={() => navigate("console")}><Terminal size={16} />打开控制台</Button>
      </section>
    </div>
    <PresenceDialog open={active && !!dialog} onOpenChange={open => { if (!open) setDialog(null) }}
      title={dialog?.kind === "install" ? `安装 ${dialog.name}` : "Python 命令行"}>
      {dialog?.kind === "install" ? <>
        <p>目标环境 {target?.name ?? "—"}</p>
        <div className="dialog-actions"><Button variant="outline" onClick={() => setDialog(null)}>取消</Button>
          <Button disabled={blocked} onClick={() => { dialog.command(); setDialog(null) }}>确认</Button></div>
      </> : <pre className="workspace-terminal"><code>{target ? `& '${target.pythonPath.replaceAll("'", "''")}'` : "—"}</code></pre>}
    </PresenceDialog>
  </>
}
