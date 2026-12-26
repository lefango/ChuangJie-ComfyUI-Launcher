import { useEffect, useState } from "react"
import { Clock3, FolderOpen, Images, RefreshCw } from "lucide-react"
import { PresenceDialog } from "../../components/motion"
import { Button } from "../../components/ui/button"
import { sendCommand } from "../../bridge/client"
import { requestOutputs, type OutputImage } from "./output"
import "./materials.css"

function formatSize(size: number) {
  if (size >= 1024 * 1024) return `${(size / 1024 / 1024).toFixed(1)} MB`
  return `${Math.max(1, Math.round(size / 1024))} KB`
}

const outputDateFormat = new Intl.DateTimeFormat("zh-CN", { dateStyle: "medium", timeStyle: "short" })

function formatUpdatedAt(value: string) {
  const date = new Date(value)
  return Number.isNaN(date.getTime()) ? value : outputDateFormat.format(date)
}

export function OutputGallery({ active }: { active: boolean }) {
  const [images, setImages] = useState<OutputImage[]>([])
  const [rootPath, setRootPath] = useState("materials/output_images")
  const [loading, setLoading] = useState(true)
  const [error, setError] = useState("")
  const [selected, setSelected] = useState<OutputImage | null>(null)
  const [refreshToken, setRefreshToken] = useState(0)

  useEffect(() => {
    if (!active) return
    let pending = true
    setLoading(true)
    setError("")
    requestOutputs().then(result => {
      if (!pending) return
      setImages(result.images)
      if (result.rootPath) setRootPath(result.rootPath)
    }).catch(reason => {
      if (!pending) return
      setError(reason instanceof Error ? reason.message : "输出媒体读取失败，请重试。")
    }).finally(() => { if (pending) setLoading(false) })
    return () => { pending = false }
  }, [active, refreshToken])

  function refresh() { setRefreshToken(value => value + 1) }
  function openFolder() { sendCommand("folder.open", { folder: "output" }) }

  return <section className="lora-page materials-page output-gallery" aria-label="输出媒体">
    <div className="lora-toolbar materials-toolbar output-toolbar">
      <div className="output-title"><Images size={19} /><div><h2>输出媒体</h2><span>ComfyUI 与 Tela 生成的图片和视频保存在这里</span></div></div>
      <Button id="refreshOutputImages" variant="outline" disabled={loading} onClick={refresh}><RefreshCw className={loading ? "is-spinning" : ""} size={15} />刷新</Button>
      <Button id="openOutputImages" variant="outline" onClick={openFolder}><FolderOpen size={15} />图片目录</Button>
      <Button variant="outline" onClick={() => sendCommand("folder.open", { folder: "outputMedia" })}><FolderOpen size={15} />Tela 视频目录</Button>
    </div>
    <div className="output-path" title={rootPath}><FolderOpen size={14} /><span>{rootPath}</span></div>
    {error && <p className="materials-summary" role="status">{error}</p>}
    {loading && !images.length ? <p className="materials-empty">正在读取输出媒体…</p> : images.length ? <div className="materials-grid output-grid">
      {images.map(item => <article className="materials-category-card material-image-card output-image-card" key={item.relativePath}>
        <button type="button" className="category-cover library-cover-action" aria-label={`查看输出媒体：${item.name}`} onClick={() => setSelected(item)}>
          {item.kind === "video" ? <video src={item.url} muted preload="metadata" /> : <img src={item.url} alt={item.name} loading="lazy" />}
        </button>
        <div className="category-meta output-image-meta"><strong className="category-name" title={item.name}>{item.name}</strong>{item.relativePath !== item.name && <small title={item.relativePath}>{item.relativePath.slice(0, item.relativePath.lastIndexOf("/"))}</small>}<span><Clock3 size={12} />{formatUpdatedAt(item.updatedAt)} · {formatSize(item.size)}</span></div>
      </article>)}
    </div> : !error && <div className="output-empty"><Images size={28} /><h3>还没有输出媒体</h3><p>生成的 ComfyUI 图片和 Tela 视频会出现在这里。</p></div>}
    <PresenceDialog open={!!selected} onOpenChange={open => { if (!open) setSelected(null) }} title={selected?.name ?? "输出媒体"} description={selected?.relativePath ?? "输出媒体预览"} className="output-preview-dialog">
      {selected && <div className="output-preview">{selected.kind === "video" ? <video src={selected.url} controls autoPlay playsInline /> : <img src={selected.url} alt={selected.name} />}<div className="output-preview-meta"><span>{selected.relativePath}</span><span>{formatUpdatedAt(selected.updatedAt)} · {formatSize(selected.size)}</span></div></div>}
    </PresenceDialog>
  </section>
}


