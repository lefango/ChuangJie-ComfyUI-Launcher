import { MirrorSources } from "./MirrorSources"
import { Folder } from "lucide-react"
import { ThemePicker } from "../../components/ThemePicker"
import { Button } from "../../components/ui/button"
import { Switch } from "../../components/ui/switch"
import { sendCommand } from "../../bridge/client"
import type { LauncherState } from "../../bridge/contracts"
import { DraftInput, SettingsRow } from "./Fields"

export function SettingsPage({ state }: { state: LauncherState }) {
  const set = (name: string, value: string | boolean, editId?: string) => sendCommand("settings.setValue", { scope: "app", name, value, editId })
  return <div className="settings-page">
    <h2 className="settings-group-title">启动器</h2><div className="settings-group">
      <SettingsRow title="启动器更新" description={`当前版本 ${state.appVersion} · 每次启动自动检查并安装最新版`} extra={<span id="launcherUpdateStatus" className="update-status" role="status">{state.launcherUpdate.message}</span>}>
        <Button variant="outline" data-command="launcher.checkUpdate" disabled={state.launcherUpdate.busy} onClick={() => sendCommand("launcher.checkUpdate")}>{state.launcherUpdate.busy ? "正在更新…" : "检查新版本"}</Button>
      </SettingsRow>
      <SettingsRow title="主题" description="切换启动器界面配色">
        <ThemePicker theme={state.theme} id="themeSelector" />
      </SettingsRow>
      <SettingsRow title="启动后自动打开" description="进入画布或打开浏览器，由一键启动页的选择决定"><label className="switch-label"><span>{state.settings.autoOpenBrowser ? "开启" : "关闭"}</span><Switch aria-label="启动后自动打开所选页面" data-toggle="autoOpenBrowser" checked={state.settings.autoOpenBrowser} onCheckedChange={value => set("autoOpenBrowser", value)} /></label></SettingsRow>
      <SettingsRow title="浏览器程序" description="留空使用系统默认浏览器"><DraftInput id="browserPath" label="浏览器程序" placeholder="系统默认" value={state.settings.browserPath} onCommit={(value, editId) => set("browserPath", value, editId)} /></SettingsRow>
    </div><h2 className="settings-group-title network-heading">网络设置</h2><div className="settings-group">
      <SettingsRow title="代理地址" description="HTTP / HTTPS 代理"><DraftInput id="proxyAddress" label="代理地址" placeholder="留空不使用代理" value={state.settings.network.proxyAddress ?? ""} onCommit={(value, editId) => set("proxyAddress", value, editId)} /></SettingsRow>
      <SettingsRow title="配置与日志目录" description="打开启动器数据文件夹"><Button variant="outline" data-command="settings.openData" onClick={() => sendCommand("settings.openData")}><Folder size={15} />打开目录</Button></SettingsRow>
    </div>
    <MirrorSources mirrors={state.mirrors} busy={state.taskBusy} />
  </div>
}
