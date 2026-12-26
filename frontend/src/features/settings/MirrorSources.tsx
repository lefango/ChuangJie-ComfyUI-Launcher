import { useEffect, useState } from "react"
import { Activity, Check, Globe, Zap } from "lucide-react"
import { Button } from "../../components/ui/button"
import { sendCommand, subscribe } from "../../bridge/client"
import "./mirrors.css"
export const channels = {
  git: "GitHub 仓库", files: "GitHub 文件", python: "Python", pip: "pip 依赖",
  torch: "PyTorch", cuda: "CUDA", models: "Hugging Face", kernel: "ComfyUI 内核",
  plugins: "插件", launcher: "启动器更新",
}
export type Channel = keyof typeof channels
export const channelIds = Object.keys(channels) as Channel[]

type Source = { key: string; name: string; ms?: number | null }
export type Mirrors = Record<string, { choice: string; sources: Source[] }>

export function MirrorSources({ busy, mirrors }: { busy: boolean; mirrors?: Mirrors }) {
  const [id, setId] = useState<Channel>("kernel")
  const [testing, setTesting] = useState<Channel[]>([])
  const [samples, setSamples] = useState<Record<string, Source[]>>({})
  const [message, setMessage] = useState("")
  const [customOpen, setCustomOpen] = useState(false)
  const [draft, setDraft] = useState("")
  const [error, setError] = useState("")
  useEffect(() => subscribe(event => {
    if (event.type === "mirrorDone") setTesting([])
    if (event.type === "mirrorResults") {
      setSamples(prev => ({ ...prev, ...Object.fromEntries(event.samples.map((s: { id: string; values: Source[] }) => [s.id, s.values])) }))
      setMessage("测速完成")
    }
  }), [])
  const saved = mirrors?.[id]?.choice || "auto"
  const custom = saved.startsWith("https://") ? saved : ""
  const choice = custom ? "custom" : saved
  const testingHere = testing.includes(id)
  const automatic = choice === "auto"
  const options: Source[] = [...(mirrors?.[id]?.sources || []), { key: "official", name: "官方源" }, { key: "custom", name: "自定义地址" }]
    .map(s => ({ ...s, ms: samples[id]?.find(v => v.key === s.key)?.ms }))
  const backups = options.filter(s => s.key !== "official" && s.key !== "custom" && s.key !== choice && (!automatic || s.ms !== null))
  if (automatic) backups.sort((a,b) => (a.ms ?? Infinity) - (b.ms ?? Infinity))
  const path = [...options.filter(s => s.key === choice && choice !== "official"), ...(choice === "official" ? [] : backups), options.find(s => s.key === "official")!]
  function select(next: string, address?: string) {
    if (sendCommand("mirrors.save", { id, choice: address || next })) {
      setCustomOpen(false)
      setMessage("")
      if (address) setSamples(prev => ({ ...prev, [id]: [] }))
    }
  }
  function test(ids: Channel[]) {
    if (sendCommand("mirrors.test", { ids })) { setTesting(ids); setMessage("") }
  }
  function validAddress(value: string) {
    try {
      const url = new URL(value)
      return value.startsWith("https://") && !url.username && !url.password && !url.search && !url.hash && !/\s/.test(value)
    } catch { return false }
  }
  return <section className="mirrors" id="mirrorSources" aria-labelledby="mirrorsHeading">
    <header className="mirror-bar">
      <div><h2 id="mirrorsHeading">镜像源</h2><p>优先使用可用镜像，下载失败时依次尝试备用镜像和官方源。</p></div>
      <Button variant="outline" size="sm" disabled={!!testing.length || busy} onClick={() => test(channelIds)}>
        <Activity size={15} />{testing.length > 1 ? "正在测速…" : "全部测速"}
      </Button>
    </header>
    <div className="mirror-layout">
      <nav aria-label="下载类型">{channelIds.map(key => <button type="button" key={key}
        aria-pressed={id === key} onClick={() => {
          setId(key); setCustomOpen(false); setError(""); setMessage("")
        }}>
        {channels[key]}<small>{testing.includes(key) ? "测速中" : (mirrors?.[key]?.choice ?? "auto") === "auto" ? "自动" : "手动"}</small>
      </button>)}</nav>
      <div className="mirror-details">
        <header className="mirror-bar">
          <h3>{channels[id]}</h3>
          <Button size="sm" variant="outline" disabled={!!testing.length || busy} onClick={() => test([id])}>
            <Activity size={14} />{testingHere ? "测速中…" : "测速"}
          </Button>
        </header>
        <p className="mirror-evidence">{id === "models" ? "启动时选择公共模型端点，私有令牌请使用官方源。" : "测速检查代表文件或索引的响应时间，实际可用性取决于目标版本。"}</p>
        <button type="button" className="mirror-auto" aria-pressed={automatic && !customOpen} onClick={() => select("auto")}>
          <Zap size={16} />自动选择<span>优先低延迟镜像</span>{automatic && !customOpen && <Check size={16} />}
        </button>
        <div className="mirror-label"><span>手动指定</span><span>响应时间</span></div>
        {options.map(item => {
          const active = customOpen ? item.key === "custom" : item.key === choice
          const failed = item.ms === null
          return <button type="button" className="mirror-option" key={item.key} aria-pressed={active}
            onClick={() => {
              if (item.key !== "custom") return select(item.key)
              setDraft(custom); setCustomOpen(true); setError(""); setMessage("")
            }}>
            <span className="mirror-radio" />{item.key === "custom" ? "自定义地址" : item.name}
            <span className="mirror-latency">{item.key === "custom" && !custom ? "—" : testingHere ? "检测中…" :
              failed ? "不可用" : item.ms == null ? "—" : item.ms + " ms"}</span>
          </button>
        })}
        {customOpen && <form onSubmit={event => {
          event.preventDefault()
          if (!validAddress(draft.trim())) return setError("请填写 HTTPS 地址，不含账号、密码、查询参数或片段。")
          select("custom", draft.trim())
        }}>
          <input autoFocus aria-label="自定义镜像地址" placeholder="https://mirror.example.com/" value={draft}
            onChange={event => { setDraft(event.target.value); setError("") }} />
          <Button type="submit" size="sm">保存地址</Button>
          <Button type="button" size="sm" variant="outline" onClick={() => { setCustomOpen(false); setError("") }}>取消</Button>
          {error && <span role="alert">{error}</span>}
        </form>}
        <div className="mirror-path">
          <Globe size={15} /><span>{path.map(source => source.name).join(" → ")}</span>
          <small>{automatic ? "自动测速后选择可用镜像" : "按所选来源优先尝试"}</small>
        </div>
      </div>
    </div>
    <footer className="mirror-bar"><span role="status">{message}</span></footer>
  </section>
}
