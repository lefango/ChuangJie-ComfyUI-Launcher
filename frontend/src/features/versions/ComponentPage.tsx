import { Fragment, useEffect, useState } from "react"
import { sendCommand } from "../../bridge/client"
import { Button } from "../../components/ui/button"
import { Input } from "../../components/ui/input"
import { AttentionControl } from "../settings/AttentionControl"
import { blocked, componentBlockReason, componentCopy, componentEmpty, componentFeedback, componentReady, componentStatus, componentSummary, cudaOptions, detected, detectionRows, environmentKey, isCurrentComponent, isEnvironmentTool, isTorchPackage, packageIssue, type Component, type PageProps } from "./model"
import { CurrentMarker, EmptyRow, RefreshButton, usePageVisibility } from "./parts"

export function ComponentPage({ component, state, notify }: PageProps & { component: Component }) {
  const { root, active } = usePageVisibility(component)
  // Keep drafts while navigating within one environment, clear on identity/path change.
  const key = environmentKey(state)
  const [draft, setDraft] = useState({ key, search: "", packageValue: "" })
  const currentDraft = draft.key === key ? draft : { key, search: "", packageValue: "" }
  const { search, packageValue } = currentDraft
  useEffect(() => { setDraft({ key, search: "", packageValue: "" }) }, [key])
  const page = state.componentPages[component]
  const cuda = component === "torch"
  const options = cuda ? cudaOptions(page) : page?.options ?? []
  const headers = component === "packages" ? ["包名", "已安装版本", "操作"]
    : cuda ? ["CUDA 版本", "当前", "操作"] : ["版本", "兼容说明", "来源", "当前", "操作"]
  const ready = componentReady(state, component)
  const reason = componentBlockReason(state, component)
  const copy = componentCopy[component]
  const feedback = componentFeedback(state, component)
  const packages = detected(page) ? page.detection?.packages ?? [] : []
  const filtered = packages.filter(item => `${item.name} ${item.version}`.toLowerCase().includes(search.trim().toLowerCase()))

  function navigateTorch() {
    if (!active) return
    window.launcherUi?.navigate("torch")
    notify("torch、torchvision、torchaudio 需要按配套组合管理。")
  }
  function changePackage(action: "install" | "update" | "uninstall", value: string) {
    if (!active) return
    value = value.trim()
    const issue = packageIssue(value)
    if (issue === "protected") { notify("环境管理工具受到保护，不能从依赖页修改。"); return }
    if (issue === "torch") { navigateTorch(); return }
    if (!ready) { notify(reason); return }
    if (issue) { notify("请输入单个包名或 name==version，不支持命令参数。"); return }
    if (action !== "install" && !packages.some(item => item.name === value)) { notify("软件包状态已变化，请刷新后重试。"); return }
    sendCommand("components.package", { action, package: value })
  }
  function install(id: string) {
    if (!active || !ready || component === "packages") return
    const option = options.find(item => item.id === id)
    if (!option || !id || isCurrentComponent(component, option, page)) return
    sendCommand("components.install", { component, id })
  }
  return <div ref={root} className="versions-feature kernel-page component-page">
    <h1 className="kernel-heading">{copy.title}</h1>
    <div className="kernel-toolbar"><p id={`${component}Summary`}>{componentSummary(state, component)}</p><div className="toolbar-actions">
      <Button variant="outline" size="sm" data-command="components.rollback" disabled={blocked(state) || state.canRollbackComponents !== true} onClick={() => {
        if (active && !blocked(state) && state.canRollbackComponents === true) sendCommand("components.rollback")
      }}>恢复前一环境</Button>
      <RefreshButton component={component} label="刷新列表" disabled={!state.environment || !state.currentProfileId} onClick={() => {
        if (active && state.environment && state.currentProfileId) sendCommand("components.refresh", { component, background: true })
      }} /></div></div>
    {feedback && <p className="component-note component-feedback" role="status" aria-live="polite">{feedback}</p>}
    {component === "packages" && <AttentionControl state={state} />}
    {component === "packages" && <form className="component-package-tools" id="componentPackageForm" onSubmit={event => { event.preventDefault(); changePackage("install", packageValue) }}>
      <label htmlFor="componentPackageSearch">搜索已安装包<Input id="componentPackageSearch" placeholder="包名或版本" autoComplete="off" value={search} onChange={event => setDraft({ ...currentDraft, search: event.target.value })} /></label>
      <label htmlFor="componentPackageName">安装包 / 指定版本<Input id="componentPackageName" placeholder="name 或 name==version" autoComplete="off" value={packageValue} onChange={event => setDraft({ ...currentDraft, packageValue: event.target.value })} /></label>
      <Button type="submit" variant="outline" data-command="components.package" data-action="install" disabled={!ready || !packageValue.trim() || isEnvironmentTool(packageValue)} title={reason || undefined}>安装 / 指定版本</Button>
    </form>}
    <div className="kernel-list component-list" tabIndex={0} role="region" aria-label={component === "packages" ? "已安装软件包" : `${copy.title}可安装版本`}>
      <table className={`kernel-table component-table${cuda ? " cuda-table" : ""}`}><thead><tr>{headers.map(label => <th key={label} scope="col" className={label === "当前" ? "current-col" : label === "操作" ? "action-col" : undefined}>{label}</th>)}</tr></thead>
        <tbody id={`${component}Rows`}>
          {component === "packages" ? <>
            {!filtered.length && <EmptyRow columns={3}>{componentEmpty(state, component, page, search.trim())}</EmptyRow>}
            {filtered.map(item => <tr key={item.name}><td>{item.name}</td><td>{item.version}</td><td className="component-actions">
              {isTorchPackage(item.name) ? <Button variant="outline" size="sm" data-navigate="torch" onClick={navigateTorch}>管理配套组合</Button>
                : isEnvironmentTool(item.name) ? <span className="protected-label">环境管理工具（保护）</span>
                : <div className="version-actions">{(["update", "uninstall"] as const).map(action => <Button key={action} variant="outline" size="sm" data-command="components.package" data-action={action} data-package={item.name} disabled={!ready} title={reason || undefined} onClick={() => changePackage(action, item.name)}>{action === "update" ? "更新" : "卸载"}</Button>)}</div>}
            </td></tr>)}
          </> : <>
            {!options.length && <EmptyRow columns={headers.length}>{componentEmpty(state, component)}</EmptyRow>}
            {options.map(option => {
              const current = isCurrentComponent(component, option, page)
              return <tr key={option.id} className={current ? "is-current" : undefined}>
                <td className="component-version">{cuda ? option.cuda : option.version}</td>
                {!cuda && <><td className="component-detail">{option.detail || "—"}</td><td className="component-source">{option.source || "—"}</td></>}
                <td className="current-col"><CurrentMarker current={current} /></td>
                <td className="action-col"><Button variant="outline" size="sm" data-command="components.install" data-component={component} data-id={option.id} disabled={!ready || current || !option.id} title={reason || undefined} onClick={() => install(option.id)}>{current ? "当前" : cuda ? "安装" : "安装 / 切换"}</Button></td>
              </tr>
            })}
          </>}
        </tbody>
      </table>
    </div>
    <details className="component-details">
      <summary>环境详情</summary>
      <p className="component-description">{copy.description}</p>
      <p className="component-note" id={`${component}Status`}>{componentStatus(state, component)}</p>
      <dl className="component-detection" id={`${component}Detection`}>
        {detected(page) && page.detection && detectionRows(component, page.detection).map(([label, value]) => <Fragment key={label}><dt>{label}</dt><dd>{value || "未检测到"}</dd></Fragment>)}
      </dl>
    </details>
  </div>
}
