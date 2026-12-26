import { useEffect, useRef, useState } from "react"
import { Button } from "../../components/ui/button"
import { Input } from "../../components/ui/input"
import { sendCommand, subscribe } from "../../bridge/client"
import type { LauncherState } from "../../bridge/contracts"
import { environmentBlocked } from "../../state/launcher"
import { Banner, Field, Section } from "./Fields"

export function EnvironmentPage({ state, navigate, notify }: { state: LauncherState; navigate: (route: string) => void; notify: (message: string) => void }) {
  const [paths, setPaths] = useState({ comfyPath: "", pythonPath: "", gitPath: "" })
  const [create, setCreate] = useState({ name: "ComfyUI 独立环境", path: "", python: "", git: "git", repository: "https://github.com/Comfy-Org/ComfyUI.git" })
  const [search, setSearch] = useState("")
  const [packageName, setPackageName] = useState("")
  const [torchIndex, setTorchIndex] = useState("https://download.pytorch.org/whl/cu128")
  const [torchVersion, setTorchVersion] = useState("")
  type Paths = typeof paths
  const dirtyPaths = useRef(new Set<keyof Paths>())
  const submission = useRef<{ editId: string; profileId: string | null; paths: Paths } | null>(null)
  const pathsRef = useRef(paths)
  pathsRef.current = paths
  const identity = state.currentProfileId
  const lastIdentity = useRef(identity)
  useEffect(() => {
    if (lastIdentity.current !== identity) { dirtyPaths.current.clear(); submission.current = null; lastIdentity.current = identity; setPackageName(""); setSearch("") }
    const authoritative = { comfyPath: state.environment?.comfyPath ?? "", pythonPath: state.environment?.pythonPath ?? "", gitPath: state.environment?.gitPath ?? "git" }
    setPaths(previous => Object.fromEntries(Object.entries(authoritative).map(([field, value]) => [field, dirtyPaths.current.has(field as keyof Paths) ? previous[field as keyof Paths] : value])) as Paths)
  }, [identity, state.environment])
  useEffect(() => subscribe(message => {
    const sent = submission.current
    if (message.type !== "environmentSaved" || !sent || message.editId !== sent.editId || message.profileId !== sent.profileId || message.profileId !== lastIdentity.current) return
    const next = { ...pathsRef.current }
    for (const field of Object.keys(next) as (keyof Paths)[]) {
      if (next[field] === sent.paths[field] && typeof message.paths?.[field] === "string") {
        dirtyPaths.current.delete(field)
        next[field] = message.paths[field]
      }
    }
    submission.current = null
    pathsRef.current = next
    setPaths(next)
  }), [])
  function savePaths() {
    const editId = crypto.randomUUID()
    submission.current = { editId, profileId: identity, paths: { ...paths } }
    if (!sendCommand("environment.save", { ...paths, rootPath: state.environment?.rootPath ?? "", profileId: identity, editId })) submission.current = null
  }
  const blocked = environmentBlocked(state)
  const normalizedPackage = (value: string) => value.trim().match(/^[A-Za-z0-9_.-]+/)?.[0].toLowerCase().replace(/_/g, "-") ?? ""
  const tool = (value: string) => ["pip", "setuptools", "wheel"].includes(normalizedPackage(value))
  function packageAction(action: string, value: string) {
    if (["torch", "torchvision", "torchaudio"].includes(normalizedPackage(value))) { navigate("torch"); notify("PyTorch 配套依赖由 CUDA 页面管理。"); return }
    if (tool(value)) { notify("环境基础工具由启动器管理。"); return }
    if (!value.trim()) { notify("请输入包名或版本。"); return }
    if (action === "uninstall") sendCommand("packages.uninstall", { package: value })
    else sendCommand("packages.install", { package: value.trim() })
  }
  return <div className="standard-page"><Banner title="环境维护" description="管理 ComfyUI 安装、内核依赖和 Python 软件包。" /><div className="content-list">
    <Section title="当前环境"><div className="profile-choice launcher-inline-actions"><select className="form-select" id="profileSelect" aria-label="当前环境" value={state.currentProfileId ?? ""} disabled={blocked || !state.profiles.length} onChange={event => sendCommand("environment.select", { id: event.target.value })}>{!state.profiles.length && <option value="">请添加环境</option>}{state.profiles.map(profile => <option key={profile.id} value={profile.id}>{profile.name}</option>)}</select><Button variant="outline" data-command="environment.check" disabled={blocked} onClick={() => sendCommand("environment.check")}>检查环境</Button><Button variant="outline" data-command="environment.add" disabled={state.taskBusy || state.running || ["Starting", "Stopping"].includes(state.launchState)} onClick={() => sendCommand("environment.add")}>添加环境</Button><Button variant="outline" data-command="environment.remove" disabled={blocked} onClick={() => sendCommand("environment.remove", { profileId: identity })}>移除环境配置</Button></div>
      <div id="environmentSummary">{state.diagnostics.map((item, index) => <p key={index} className={item.passed ? "success-text" : "error-text"}>{item.passed ? "✓" : "!"} {item.name}：{item.detail}</p>)}</div>
      <div className="launcher-field-grid">{([["comfyPath", "ComfyUI 目录", "profileComfyPath"], ["pythonPath", "Python 解释器", "profilePythonPath"], ["gitPath", "Git 程序", "profileGitPath"]] as const).map(([name, label, id]) => <Field label={label} key={name}><Input id={id} aria-label={label} disabled={blocked} value={paths[name]} onChange={event => { dirtyPaths.current.add(name); const next = { ...pathsRef.current, [name]: event.target.value }; pathsRef.current = next; setPaths(next) }} /></Field>)}</div>
      <Button variant="outline" data-command="environment.save" disabled={blocked} onClick={savePaths}>保存环境路径</Button>
    </Section>
    <Section title="创建全新独立环境"><div className="launcher-field-grid">{([["name", "环境名称", "newProfileName"], ["path", "安装目录", "newProfilePath"], ["python", "基础 Python", "seedPython"], ["git", "Git 程序", "gitPath"], ["repository", "ComfyUI 仓库", "comfyRepository"]] as const).map(([name, label, id]) => <Field label={label} key={name}><Input id={id} aria-label={label} value={create[name]} onChange={event => setCreate({ ...create, [name]: event.target.value })} /></Field>)}</div><Button variant="outline" data-command="environment.create" disabled={state.taskBusy || state.running || ["Starting", "Stopping"].includes(state.launchState)} onClick={() => sendCommand("environment.create", create)}>创建独立环境</Button></Section>
    <Section title="Python 软件包"><div className="launcher-inline-actions"><Input id="packageSearch" aria-label="搜索已安装软件包" placeholder="搜索已安装软件包" value={search} onChange={event => setSearch(event.target.value)} /><Button variant="outline" data-command="packages.refresh" disabled={blocked} onClick={() => sendCommand("packages.refresh")}>刷新列表</Button><Input id="packageName" aria-label="包名或版本" placeholder="包名或版本" value={packageName} onChange={event => setPackageName(event.target.value)} /></div><div className="launcher-inline-actions"><Button variant="outline" data-command="packages.install" disabled={blocked} onClick={() => packageAction("install", packageName)}>安装 / 指定版本</Button><Button variant="outline" data-command="packages.uninstall" disabled={blocked} onClick={() => packageAction("uninstall", packageName)}>卸载选中包</Button><Button variant="outline" data-command="packages.installRequirements" disabled={blocked} onClick={() => sendCommand("packages.installRequirements")}>安装 requirements.txt</Button><Button variant="outline" data-command="packages.installCore" disabled={blocked} onClick={() => sendCommand("packages.installCore")}>安装内核依赖</Button></div>
      <div className="data-table-wrap"><table className="data-table"><thead><tr><th>包名</th><th>已安装版本</th><th>操作</th></tr></thead><tbody id="packageRows">{state.packages.filter(item => item.name.toLowerCase().includes(search.toLowerCase())).map(item => <tr key={item.name}><td>{item.name}</td><td>{item.version}</td><td><Button variant="outline" disabled={blocked || tool(item.name)} onClick={() => packageAction("uninstall", item.name)}>卸载</Button></td></tr>)}</tbody></table>{!state.packages.length && <p className="empty-message">没有匹配的软件包。</p>}</div>
    </Section>
    <Section title="PyTorch 版本管理"><div className="launcher-inline-actions"><select className="form-select" id="torchIndex" aria-label="PyTorch 来源" value={torchIndex} onChange={event => setTorchIndex(event.target.value)}><option value="https://download.pytorch.org/whl/cu128">NVIDIA CUDA 12.8</option><option value="https://download.pytorch.org/whl/cu126">NVIDIA CUDA 12.6</option><option value="https://download.pytorch.org/whl/cpu">CPU</option></select><Input id="torchVersion" aria-label="PyTorch 版本" placeholder="版本（可留空）" value={torchVersion} onChange={event => setTorchVersion(event.target.value)} /><Button variant="outline" data-command="packages.installTorch" disabled={blocked} onClick={() => navigate("torch")}>安装</Button></div></Section>
  </div></div>
}
