import { useEffect, useRef, useState } from "react"
import { LoaderCircle } from "lucide-react"
import { sendCommand, subscribe } from "../../bridge/client"
import type { GitReference, PluginInfo } from "../../bridge/contracts"
import { PresenceDialog } from "../../components/motion"
import { Button } from "../../components/ui/button"
import { Input } from "../../components/ui/input"
import { Switch } from "../../components/ui/switch"
import { blocked, environmentKey, pluginName, prettyDate, requiredPlugin, type PageProps } from "./model"
import { EmptyRow, usePageVisibility } from "./parts"

type PluginAction = "install" | "enable" | "disable" | "update" | "uninstall"
type VersionRequest = { plugin: string; key: string; signature: string; received: boolean }
type VersionChoice = { request: VersionRequest; items: GitReference[]; revision: string }
const signature = (plugin: PluginInfo) => JSON.stringify([plugin.name, plugin.enabled, plugin.isGit, plugin.remote])

export function PluginsPage({ state, notify }: PageProps) {
  const { root, active } = usePageVisibility("plugins")
  const [repository, setRepository] = useState("")
  const [loadingVersions, setLoadingVersions] = useState(false)
  const [choice, setChoice] = useState<VersionChoice | null>(null)
  const pending = useRef<VersionRequest | null>(null)
  const key = environmentKey(state)
  const disabled = blocked(state)
  const latest = useRef({ state, key, active, notify })
  latest.current = { state, key, active, notify }

  function closeVersions() {
    const hadRequest = !!pending.current
    pending.current = null
    setLoadingVersions(false)
    setChoice(null)
    if (hadRequest) sendCommand("plugins.cancelSwitch")
  }
  useEffect(() => {
    closeVersions()
  }, [active, key])
  useEffect(() => {
    const unsubscribe = subscribe(message => {
      if (message.type !== "pluginVersions") return
      const request = pending.current
      const current = latest.current
      if (!request || request.received || !current.active || request.key !== current.key || message.plugin !== request.plugin) return
      const plugin = current.state.plugins.find(item => item.name === request.plugin)
      if (!plugin || signature(plugin) !== request.signature) { closeVersions(); current.notify("插件状态已变化，请重新选择。"); return }
      request.received = true
      setLoadingVersions(false)
      const items: GitReference[] = Array.isArray(message.versions) ? message.versions.filter((item: GitReference) => item && typeof item.name === "string" && item.name.trim()) : []
      if (!items.length) { closeVersions(); current.notify("没有可切换的插件版本。"); return }
      setChoice({ request, items, revision: (items.find(item => item.isCurrent) ?? items[0]).name })
    })
    return () => {
      unsubscribe()
      if (pending.current) { pending.current = null; sendCommand("plugins.cancelSwitch") }
    }
  }, [])

  const sorted = [...state.plugins].sort((a, b) => Number(requiredPlugin(b, state.requiredPluginName)) - Number(requiredPlugin(a, state.requiredPluginName)) || pluginName(a).localeCompare(pluginName(b)))
  function runAction(action: PluginAction, plugin?: PluginInfo) {
    if (!active || disabled || pending.current) return
    if (plugin && requiredPlugin(plugin, state.requiredPluginName) && action === "uninstall") { notify("创界插件是启动器必需组件，不能卸载。"); return }
    // Match the original form: repository scheme/path validation belongs to Core.
    if (action === "install" && !repository.trim()) { notify("请输入插件仓库地址。"); return }
    if (plugin && !state.plugins.some(item => item.name === plugin.name && signature(item) === signature(plugin))) { notify("插件状态已变化，请重新选择。"); return }
    sendCommand(`plugins.${action}`, action === "install" ? { repository: repository.trim() } : { plugin: plugin?.name })
  }
  function requestVersions(plugin: PluginInfo) {
    if (!active || disabled || !plugin.isGit || pending.current) return
    pending.current = { plugin: plugin.name, key, signature: signature(plugin), received: false }
    setLoadingVersions(true)
    if (!sendCommand("plugins.switch", { plugin: plugin.name })) closeVersions()
  }
  function confirmVersion() {
    if (!active || disabled || !choice || pending.current !== choice.request || choice.request.key !== key) return
    const plugin = state.plugins.find(item => item.name === choice.request.plugin)
    if (!plugin || signature(plugin) !== choice.request.signature) { closeVersions(); notify("插件状态已变化，请重新选择。"); return }
    const item = choice.items.find(item => item.name === choice.revision)
    if (!item) return
    if (sendCommand("plugins.confirmSwitch", { revision: item.name })) {
      // The host consumes its switchingPlugin on success; do not cancel a sent mutation.
      pending.current = null
      setChoice(null)
    }
  }
  return <div ref={root} className="versions-feature plugin-page">
    <div className="banner"><h1>{state.environment?.name || "尚未配置环境"}</h1>
      <p>已启用 {sorted.filter(plugin => plugin.enabled).length} 个插件，共 {sorted.length} 个</p>
    </div>
    <form className="plugin-install-form" id="pluginInstallForm" onSubmit={event => { event.preventDefault(); runAction("install") }}>
      <Input id="pluginUrl" type="text" inputMode="url" autoComplete="url" aria-label="安装新插件" placeholder="粘贴插件的 GitHub 仓库地址" value={repository} onChange={event => setRepository(event.target.value)} />
      <Button id="installPlugin" type="submit" disabled={disabled || !repository.trim() || loadingVersions}>安装</Button>
    </form>
    <div className="plugin-toolbar"><span className="plugin-count">已安装插件</span><div className="toolbar-actions"><span className="required-plugin" id="requiredPluginNotice">创界插件由启动器自动维护</span><label className="switch-label"><span>打开启动器时自动更新第三方插件</span><Switch aria-label="打开启动器时自动更新第三方插件" data-toggle="autoUpdatePlugins" checked={state.settings.autoUpdatePlugins !== false} onCheckedChange={value => sendCommand("settings.setValue", { scope: "app", name: "autoUpdatePlugins", value })} /></label><Button id="refreshPlugins" variant="outline" size="sm" disabled={disabled || loadingVersions} onClick={() => sendCommand("plugins.refresh")}>刷新列表</Button></div></div>
    <div className="plugin-list" tabIndex={0} role="region" aria-label="已安装插件">
      <table className="plugin-table"><thead><tr><th className="enable-col" scope="col">启用</th><th className="name-col" scope="col">插件名</th><th className="url-col" scope="col">GitHub 地址</th><th className="date-col" scope="col">更新日期</th><th className="actions-col" scope="col">操作</th></tr></thead>
        <tbody id="pluginRows">
          {!sorted.length && <EmptyRow columns={5}>{state.environment ? "当前环境还没有已安装插件。" : "请先添加 ComfyUI 环境。"}</EmptyRow>}
          {sorted.map(plugin => {
            const required = requiredPlugin(plugin, state.requiredPluginName)
            return <tr key={plugin.name} data-plugin={plugin.name}>
              <td className="enable-col"><input className="plugin-check" type="checkbox" checked={required || plugin.enabled} aria-label={`启用 ${pluginName(plugin)}`} data-plugin-action="toggle" data-plugin={plugin.name} disabled={disabled || loadingVersions || required} title={required ? "启动器必需组件，默认启用并由启动器自动更新到最新版" : undefined} onChange={() => { if (!required) runAction(plugin.enabled ? "disable" : "enable", plugin) }} /></td>
              <td className="name-col"><span className="plugin-name">{pluginName(plugin)}</span>{required && <small className="required-badge">启动器必需</small>}</td>
              <td className="url-col"><span className="plugin-url" title={plugin.remote}>{plugin.displayRemote || plugin.remote || "—"}</span></td><td className="date-col">{prettyDate(plugin.updatedAt)}</td>
              <td className="actions-col"><div className="plugin-actions">
                {!required && <Button variant="outline" size="sm" data-command="plugins.update" data-plugin={plugin.name} disabled={disabled || loadingVersions} onClick={() => runAction("update", plugin)}>更新</Button>}
                {!required && plugin.isGit && <Button variant="outline" size="sm" data-command="plugins.switch" data-plugin={plugin.name} disabled={disabled || loadingVersions} onClick={() => requestVersions(plugin)}>切换版本</Button>}
                {!required && <Button variant="outline" size="sm" data-command="plugins.uninstall" data-plugin={plugin.name} disabled={disabled || loadingVersions} onClick={() => runAction("uninstall", plugin)}>卸载</Button>}
              </div></td>
            </tr>
          })}
        </tbody>
      </table>
    </div>
    <PresenceDialog open={active && (loadingVersions || !!choice)} onOpenChange={open => { if (!open) closeVersions() }} title="切换插件版本" description={`插件：${pending.current?.plugin ?? ""}`} className="versions-dialog">
      {loadingVersions ? <p className="versions-loading" role="status"><LoaderCircle className="spinner" size={16} />正在读取插件版本…</p> : <label className="version-choice-label" htmlFor="pluginVersionChoice">选择版本<select id="pluginVersionChoice" className="version-choice" value={choice?.revision ?? ""} onChange={event => setChoice(value => value ? { ...value, revision: event.target.value } : null)}>
        {choice?.items.map(item => <option key={item.name} value={item.name}>{`${item.name}  ${item.shortHash ?? item.commitHash?.slice(0, 7) ?? ""}  ${prettyDate(item.date)}${item.isCurrent ? "  ✓ 当前" : ""}`}</option>)}
      </select></label>}
      <div className="dialog-actions"><Button variant="outline" data-command="plugins.cancelSwitch" onClick={closeVersions}>取消</Button><Button data-command="plugins.confirmSwitch" disabled={disabled || !choice || !choice.items.some(item => item.name === choice.revision)} onClick={confirmVersion}>确认切换</Button></div>
    </PresenceDialog>
  </div>
}
