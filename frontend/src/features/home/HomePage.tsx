import { useRef } from "react"
import { motion } from "motion/react"
import { DropdownMenu } from "radix-ui"
import {
  ArrowUpRight, Check, ChevronDown, ChevronRight, Folder, FolderInput, FolderOutput,
  FolderPlus, Globe, HardDrive, Layers3, LoaderCircle, Play, Square, Workflow,
} from "lucide-react"
import { useReducedMotion } from "../../components/useMotionPreference"
import { selectionSpring } from "../../components/motion"
import { sendCommand } from "../../bridge/client"
import { normalizeTheme, themeNames, type LauncherState } from "../../bridge/contracts"
import { Button } from "../../components/ui/button"
import { stableVersions } from "../versions/model"
import { DevicePanel } from "./DevicePanel"
import "./home.css"

const folders = [
  { folder: "root", label: "根目录", icon: Folder },
  { folder: "custom_nodes", label: "自定义节点", icon: FolderPlus },
  { folder: "input", label: "输入图片", icon: FolderInput },
  { folder: "output", label: "输出图片", icon: FolderOutput },
]

const destinations = [
  { key: "canvas", label: "画布", icon: Workflow },
  { key: "browser", label: "浏览器", icon: Globe },
]

function EnvironmentPicker({ state }: { state: LauncherState }) {
  return <DropdownMenu.Root modal={false}>
    <DropdownMenu.Trigger className="profile-trigger" disabled={!state.profiles.length || state.running || state.taskBusy || state.switchingEnvironment || ["Starting", "Stopping"].includes(state.launchState)}>
      {state.environment?.name || "尚未配置运行环境"}<ChevronDown size={14} />
    </DropdownMenu.Trigger>
    <DropdownMenu.Portal>
      <DropdownMenu.Content className="profile-menu" sideOffset={8} collisionPadding={10}>
        <DropdownMenu.RadioGroup value={state.currentProfileId ?? ""} onValueChange={id => {
          if (id !== state.currentProfileId) sendCommand("environment.select", { id })
        }}>
          {state.profiles.map(profile => <DropdownMenu.RadioItem key={profile.id} value={profile.id}>
            {profile.name}<DropdownMenu.ItemIndicator><Check size={15} /></DropdownMenu.ItemIndicator>
          </DropdownMenu.RadioItem>)}
        </DropdownMenu.RadioGroup>
      </DropdownMenu.Content>
    </DropdownMenu.Portal>
  </DropdownMenu.Root>
}

type HomeProps = { state: LauncherState; active: boolean; navigate: (route: string) => void }

export function HomePage({ state, active, navigate }: HomeProps) {
  const reduced = useReducedMotion()
  const landscape = useRef<HTMLDivElement>(null)
  const theme = normalizeTheme(state.theme)
  const transitioning = ["Starting", "Stopping"].includes(state.launchState)
  const startDisabled = transitioning || (!state.running && (state.taskBusy || state.switchingEnvironment))
  const LaunchIcon = transitioning ? LoaderCircle : state.running ? Square : Play
  const environment = state.switchingEnvironment ? null : state.environment
  const detection = environment ? state.componentPages.python?.detection ?? state.componentPages.torch?.detection : null
  const comfyVersion = environment ? stableVersions(state.versions).find(version => version.isCurrent)?.name
    ?? state.versions.find(version => version.kind === "开发版" && version.isCurrent)?.commitHash.slice(0, 7) : undefined
  const destination = state.settings.launchDestination === "browser" ? "browser" : "canvas"
  const pluginCount = state.launch.disableCustomNodes === true ? 0 : state.plugins.filter(plugin => plugin.enabled).length
  const environmentVersions = [
    ["Python", detection?.pythonVersion],
    ["PyTorch", detection?.torchVersion],
    ["ComfyUI", comfyVersion],
  ]
  const versionStatus = state.switchingEnvironment ? "切换中" : !environment ? "待配置" : environmentVersions.every(([, value]) => value) ? "" : "版本待检测"
  const service = state.launchState === "Starting" ? "启动中" : state.launchState === "Stopping" ? "停止中"
    : state.running ? "运行中" : state.switchingEnvironment ? "切换中" : environment ? "环境就绪" : "待配置"
  const action = transitioning ? service : state.running ? "停止运行" : environment ? "一键启动" : "配置环境"
  function launch() {
    if (state.running) sendCommand("launcher.stop")
    else if (environment) sendCommand("launcher.start")
    else navigate("environment")
  }
  return <div className="home-dashboard">
    <section className="launch-scene" aria-labelledby="homeProductName" data-active={active}
      onPointerMove={event => {
        if (reduced || event.pointerType !== "mouse") return
        const bounds = event.currentTarget.getBoundingClientRect()
        landscape.current?.style.setProperty("--pan-x", (0.5 - (event.clientX - bounds.left) / bounds.width) * 12 + "px")
        landscape.current?.style.setProperty("--pan-y", (0.5 - (event.clientY - bounds.top) / bounds.height) * 8 + "px")
      }}
      onPointerLeave={() => {
        landscape.current?.style.removeProperty("--pan-x")
        landscape.current?.style.removeProperty("--pan-y")
      }}>
      <div className="scene-art" ref={landscape} aria-hidden="true">
        {Object.keys(themeNames).map(key => <img key={key} alt="" src={"./scenery/" + key + ".webp"} data-visible={key === theme} />)}
        <span className="scene-dust" />
      </div>
      <div className="scene-copy">
        <div className="scene-title"><h1 id="homeProductName">ComfyUI</h1>{comfyVersion && <span>{comfyVersion}</span>}</div>
        <div className="launch-identity">
          <span className="launch-state" data-ready={!!environment && !transitioning}>{service}</span>
          <EnvironmentPicker state={state} />
        </div>
        <div className="home-launch-actions">
          <Button id={state.running ? "stopButton" : "homeStart"} className="launch-button"
            disabled={startDisabled} onClick={launch} data-command={state.running ? "launcher.stop" : "launcher.start"}>
            <LaunchIcon size={18} fill={transitioning ? "none" : "currentColor"} className={transitioning ? "spinner" : undefined} />{action}
          </Button>
          {state.launchState === "Starting" && <Button id="stopButton" variant="outline" data-command="launcher.stop"
            onClick={() => sendCommand("launcher.stop")}><Square size={15} />取消启动</Button>}
          {state.launchState !== "Starting" && (state.running ? <Button variant="outline" disabled={transitioning} onClick={() => {
            if (destination === "canvas") navigate("canvas")
            else sendCommand("launcher.openComfy")
          }}>{destination === "canvas" ? "进入画布" : "打开浏览器"}<ArrowUpRight size={16} /></Button> :
          <div className="launch-destination-control" role="group" aria-label="启动后打开位置">
            {destinations.map(({ key, label, icon: Icon }) => <button key={key} type="button"
              data-destination={key} title={"启动后打开" + label} aria-pressed={destination === key}
              disabled={!environment || transitioning} onClick={() => sendCommand("settings.setValue", {
                scope: "app", name: "launchDestination", value: key,
              })}>
              {destination === key && <motion.span layoutId="destination" className="destination-selection"
                transition={reduced ? { duration: 0 } : selectionSpring} />}
              <Icon size={16} />{label}
            </button>)}
          </div>)}
        </div>
      </div>
    </section>
    <div className="home-panels">
      <DevicePanel active={active} />
      <section className="home-card home-environment" aria-labelledby="homeRuntimeHeading">
        <header>
          <h2 id="homeRuntimeHeading"><Layers3 size={19} />当前环境</h2>
          <button onClick={() => navigate("versions")}>管理环境<ChevronRight size={15} /></button>
        </header>
        <div className="home-runtime">
          {versionStatus && <span role="status">{versionStatus}</span>}
          <dl>{environmentVersions.map(([name, version]) => <div key={name}><dt>{name}</dt><dd>{version || "—"}</dd></div>)}</dl>
        </div>
        <dl className="home-launch-summary">
          <div><dt>已启用插件</dt><dd>{environment ? String(pluginCount) + " / " + state.plugins.length : "—"}</dd></div>
          <div><dt>运行端口</dt><dd>{environment ? state.launch.port || "—" : "—"}</dd></div>
        </dl>
      </section>
    </div>
    <section className="folder-section" aria-labelledby="foldersTitle">
      <h2 id="foldersTitle"><HardDrive size={19} />常用文件夹</h2>
      <div className="home-folders">
        {folders.map(({ folder, label, icon: Icon }) => <button key={folder} data-command="folder.open"
          data-folder={folder} disabled={!state.environment} onClick={() => sendCommand("folder.open", { folder })}>
          <span className="folder-icon"><Icon size={20} /></span>{label}<ArrowUpRight size={16} />
        </button>)}
      </div>
    </section>
  </div>
}
