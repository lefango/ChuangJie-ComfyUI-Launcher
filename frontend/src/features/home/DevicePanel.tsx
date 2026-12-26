import { useEffect, useState } from "react"
import { Activity, Check, SlidersHorizontal } from "lucide-react"
import { DropdownMenu } from "radix-ui"
import { sendCommand, subscribe } from "../../bridge/client"
import "./device-panel.css"

type MemoryUsage = { usedMiB: number | null; totalMiB: number | null }
type DeviceStatus = {
  memory: MemoryUsage | null
  gpu: (MemoryUsage & { name: string; utilization: number | null; temperature: number | null }) | null
}

const styles = {
  minimal: "极简四列",
  precision: "精密标尺",
  bars: "经典柱状",
  rings: "柔光环盘",
  energy: "能量刻度",
} as const
type DeviceStyle = keyof typeof styles
const styleKey = "chuangjie.deviceStatus.style"

type Metric = {
  label: string
  tone: "memory" | "gpu" | "vram" | "temperature"
  value: number | null
  detail: string
}

const rulerTicks = Array.from({ length: 17 }, (_, index) => 14 + Math.min(index, 16 - index) * 5)
const capacityBars = [22, 31, 35, 49, 59, 68, 78, 90, 100]
const energyCells = Array.from({ length: 10 }, (_, index) => index)
const limit = (value: number) => Math.max(0, Math.min(100, value))

function isDeviceStyle(value: string | null): value is DeviceStyle {
  return value !== null && Object.hasOwn(styles, value)
}

function memoryPercent(usage?: MemoryUsage | null) {
  return usage?.usedMiB != null && usage.totalMiB != null && usage.totalMiB > 0
    ? limit(usage.usedMiB * 100 / usage.totalMiB) : null
}

function gibibytes(mib?: number | null) {
  return mib == null ? "—" : `${(mib / 1024).toFixed(1)} GiB`
}

function metricFill(metric: Metric, temperatureScale = 200) {
  return limit((metric.value ?? 0) * (metric.tone === "temperature" ? 100 / temperatureScale : 1))
}

function Reading({ metric, degrees = "°C" }: { metric: Metric; degrees?: string }) {
  if (metric.value == null) return <strong className="device-reading">—</strong>
  return <strong className="device-reading">
    {Math.round(metric.value)}<small>{metric.tone === "temperature" ? degrees : "%"}</small>
  </strong>
}

function MetricView({ metric, style }: { metric: Metric; style: Exclude<DeviceStyle, "bars"> }) {
  const fill = metricFill(metric, style === "rings" ? 205 : 200)
  const tone = `device-metric device-tone-${metric.tone}`
  const label = <span className="device-label">{metric.label}</span>
  if (style === "minimal") return <div className={tone}>
    {label}
    <Reading metric={metric} degrees="°" />
    <div className="device-minimal-footer">
      <span>{metric.value == null ? "无数据" : metric.value >= 85 ? "偏高" : "平稳"}</span>
      <div className="device-track" aria-hidden="true">
        <span style={{ width: `${fill}%` }} />
      </div>
    </div>
  </div>
  if (style === "precision") {
    const target = Math.round(fill / 100 * (rulerTicks.length - 1))
    return <div className={tone}>
      <div className="device-ruler-heading">{label}<span>{metric.detail}</span></div>
      <div className="device-ruler">
        <div className="device-ruler-ticks" aria-hidden="true">
          {rulerTicks.map((height, index) =>
            <span key={index} data-lit={metric.value != null && Math.abs(index - target) <= 1}
              style={{ height: `${height}%` }} />)}
        </div>
        <div className="device-ruler-pointer" data-available={metric.value != null}
          style={{ left: `${target / (rulerTicks.length - 1) * 100}%` }}>
          <Reading metric={metric} degrees="°" />
        </div>
      </div>
    </div>
  }
  if (style === "rings") return <div className={tone}>
    <div className="device-ring">
      <svg viewBox="0 0 220 220" aria-hidden="true">
        <circle className="device-ring-ticks" cx="110" cy="110" r="104" />
        <circle className="device-ring-track" cx="110" cy="110" r="86" />
        <circle className="device-ring-arc" cx="110" cy="110" r="86" pathLength="100"
          strokeDasharray="100" strokeDashoffset={100 - fill}
          opacity={fill > 0 ? 1 : 0} transform="rotate(-90 110 110)" />
      </svg>
      <Reading metric={metric} />
    </div>
    {label}<span className="device-detail">{metric.detail}</span>
  </div>
  const activeCells = fill > 0 ? Math.max(1, Math.round(fill / 10)) : 0
  return <div className={tone}>
    {label}
    <div className="device-energy-track" aria-hidden="true">
      {energyCells.map(index => <span className="device-energy-cell" key={index}
        data-lit={index < activeCells} data-leading={index === activeCells - 1} />)}
      {metric.value != null && <span className="device-energy-indicator"
        style={{ left: `${Math.max(3, Math.min(97, fill))}%` }} />}
    </div>
    <Reading metric={metric} />
  </div>
}

export function DevicePanel({ active }: { active: boolean }) {
  const [status, setStatus] = useState<DeviceStatus | null>(null)
  const [style, setStyle] = useState<DeviceStyle>(() => {
    const saved = localStorage.getItem(styleKey)
    return isDeviceStyle(saved) ? saved : "rings"
  })
  const hosted = !!window.chrome?.webview
  useEffect(() => {
    if (!active || !hosted) return
    const unsubscribe = subscribe(message => {
      if (message.type === "deviceStatus") setStatus(message.status)
    })
    const refresh = () => {
      if (!document.hidden) sendCommand("device.status")
    }
    refresh()
    const timer = window.setInterval(refresh, 4000)
    document.addEventListener("visibilitychange", refresh)
    return () => {
      window.clearInterval(timer)
      document.removeEventListener("visibilitychange", refresh)
      unsubscribe()
    }
  }, [active, hosted])

  const gpu = status?.gpu
  const utilization = gpu?.utilization ?? null
  const temperature = gpu?.temperature ?? null
  const vram = memoryPercent(gpu)
  const capacity = gibibytes(gpu?.totalMiB)
  const vramAmount = gpu?.usedMiB != null && gpu.totalMiB != null
    ? `${(gpu.usedMiB / 1024).toFixed(1)} / ${capacity}` : "—"
  const name = gpu?.name || (status ? "GPU 数据不可用" : hosted ? "正在读取设备…" : "在启动器内显示实时占用")
  const shortName = gpu ? name.replace(/^NVIDIA GeForce\s+/i, "") : name
  const metrics: Metric[] = [
    { label: "内存", tone: "memory", value: memoryPercent(status?.memory), detail: gibibytes(status?.memory?.usedMiB) },
    { label: "GPU", tone: "gpu", value: utilization, detail: utilization == null ? "—" : utilization > 0 ? "运行" : "待机" },
    { label: "显存", tone: "vram", value: vram, detail: gibibytes(gpu?.usedMiB) },
    { label: "温度", tone: "temperature", value: temperature, detail: temperature == null ? "—" : temperature >= 85 ? "偏高" : "正常" },
  ]

  return <section className="home-card home-device-panel" aria-labelledby="homeDeviceHeading"
    data-sampled={status !== null} data-device-style={style}>
    <div className="device-header">
      <h2 id="homeDeviceHeading"><Activity size={19} />设备状态</h2>
      <span className="home-device-name" title={name}>{shortName}</span>
      <DropdownMenu.Root modal={false}>
        <DropdownMenu.Trigger className="device-style-trigger" aria-label={`设备状态样式，当前${styles[style]}`}>
          <SlidersHorizontal size={16} aria-hidden="true" />
        </DropdownMenu.Trigger>
        <DropdownMenu.Portal>
          <DropdownMenu.Content className="device-style-menu" align="end" sideOffset={6}>
            <DropdownMenu.RadioGroup value={style} onValueChange={value => {
              if (!isDeviceStyle(value)) return
              setStyle(value)
              localStorage.setItem(styleKey, value)
            }}>
              {Object.entries(styles).map(([id, label]) => <DropdownMenu.RadioItem className="device-style-option" key={id} value={id}>
                {label}<DropdownMenu.ItemIndicator><Check size={14} aria-hidden="true" /></DropdownMenu.ItemIndicator>
              </DropdownMenu.RadioItem>)}
            </DropdownMenu.RadioGroup>
          </DropdownMenu.Content>
        </DropdownMenu.Portal>
      </DropdownMenu.Root>
    </div>
    <div key={style} className={`device-view device-view-${style}`}>
      {style === "bars" ? <>
        <div className="device-capacity-reading">显存 {vramAmount}</div>
        <div className="device-capacity-chart" aria-hidden="true">
          {capacityBars.map((height, index) => <span key={height} style={{ height: `${height}%` }}
            data-lit={index < Math.round((vram ?? 0) / 100 * capacityBars.length)} />)}
        </div>
        <div className="device-capacity-caption">显存占用数据 <Reading metric={metrics[2]} /></div>
      </> : <div className="device-metrics">
        {metrics.map(metric => <MetricView key={metric.tone} metric={metric} style={style} />)}
      </div>}
    </div>
  </section>
}
