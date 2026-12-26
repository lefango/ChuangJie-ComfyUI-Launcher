import { useEffect, useRef, useState, type ChangeEvent } from "react"
import { Bookmark, Check, ChevronDown, Clock3, Download, FileAudio, FileImage, FileVideo, Film, ImagePlus, LoaderCircle, PackageCheck, Pause, RotateCcw, Search, Settings2, Sparkles, Trash2, Upload, Video, X } from "lucide-react"
import { Button } from "../../components/ui/button"
import { subscribe, sendCommand, sendCommandWithFiles } from "../../bridge/client"
import type { TelaAssetKind, TelaMode, TelaState } from "../../bridge/contracts"
import "./tela.css"

type TelaAsset = { id: string; name: string; kind: TelaAssetKind; meta: string; cover?: string | null; favoriteOf?: string | null }
const icons = { image: FileImage, video: FileVideo, audio: FileAudio }
const modes: Array<{ id: TelaMode; label: string; detail: string }> = [
  { id: "full-reference", label: "全参考", detail: "图片、视频与音频" },
  { id: "text-to-video", label: "文生视频", detail: "按提示词生成" },
  { id: "first-last-frame", label: "首尾帧", detail: "指定关键帧" },
]
const resolutions = ["736×1024", "1024×576", "1280×704", "1920×1088", "自定义"]
const durations = [3, 5, 10, 15]

function AssetIcon({ kind }: { kind: TelaAssetKind }) {
  const Icon = icons[kind]
  return <Icon size={15} />
}

export function TelaVideoPanel({ notify, tela, active }: { notify: (text: string) => void; tela: TelaState; active: boolean }) {
  const upload = useRef<HTMLInputElement>(null)
  const player = useRef<HTMLVideoElement>(null)
  const [mode, setMode] = useState<TelaMode>("full-reference")
  const [prompt, setPrompt] = useState("")
  const [assets, setAssets] = useState<TelaAsset[]>([])
  const [selected, setSelected] = useState<string[]>([])
  const [firstFrame, setFirstFrame] = useState("")
  const [lastFrame, setLastFrame] = useState("")
  const [duration, setDuration] = useState("5")
  const [resolution, setResolution] = useState("736×1024")
  const [customResolution, setCustomResolution] = useState("1024×576")
  const [stage1Steps, setStage1Steps] = useState("6")
  const [stage2Steps, setStage2Steps] = useState("0")
  const [upscaler, setUpscaler] = useState("")
  const [model, setModel] = useState("")
  const [sampler, setSampler] = useState("euler")
  const [audioMode, setAudioMode] = useState("generate")
  const [advancedOpen, setAdvancedOpen] = useState(false)
  const [libraryOpen, setLibraryOpen] = useState(false)
  const [search, setSearch] = useState("")
  const [updateOpen, setUpdateOpen] = useState(false)
  const [variant, setVariant] = useState("cu134")
  const [selectedVersion, setSelectedVersion] = useState("")
  const [dismissedJob, setDismissedJob] = useState("")
  const [pendingFavorite, setPendingFavorite] = useState("")

  const chosen = selected.map(id => assets.find(item => item.id === id)).filter((item): item is TelaAsset => !!item)
  const images = assets.filter(item => item.kind === "image")
  const displayAssets = assets.filter(item => item.name.toLowerCase().includes(search.trim().toLowerCase()))
  const [width, height] = (resolution === "自定义" ? customResolution : resolution).trim().split(/[×xX]/).map(Number)
  const firstSteps = Number(stage1Steps)
  const secondSteps = Number(stage2Steps)
  const totalSteps = firstSteps + secondSteps
  const versions = tela.assets.filter(item => item.variant === variant)
  const packageChoice = versions.find(item => item.version === selectedVersion)
  const videoModels = tela.models.filter(item => !item.isUpscaler)
  const upscalers = tela.models.filter(item => item.isUpscaler)
  const videoModelId = videoModels.find(item => item.id === model)?.id ?? videoModels.find(item =>
    mode === "first-last-frame" ? /fl2va|fast|omni/i.test(item.id) : /ref2va|omni/i.test(item.id))?.id ?? videoModels[0]?.id ?? ""
  const upscalerId = upscalers.find(item => item.id === upscaler)?.id ?? upscalers[0]?.id ?? ""
  const jobKey = [tela.jobId, tela.jobStatus, tela.jobMessage].join("/")
  const showJob = tela.jobStatus !== "idle" && (tela.busy || jobKey !== dismissedJob)
  const result = showJob && tela.jobStatus === "completed" ? tela.output : null
  const favoriteSaved = !!result && assets.some(asset => asset.favoriteOf === result.name)
  const favoriteBusy = !!result && pendingFavorite === result.name

  useEffect(() => subscribe(message => {
    if (message.type !== "tela.assets.result") return
    if (typeof message.favoriteName === "string") {
      setPendingFavorite(current => current === message.favoriteName ? "" : current)
    }
    if (!Array.isArray(message.assets)) return
    const next = message.assets as TelaAsset[]
    const ids = new Set(next.map(item => item.id))
    const imported = Array.isArray(message.importedIds) ? message.importedIds as string[] : []
    setAssets(next)
    setSelected(current => [...new Set([...current, ...imported])].filter(id => ids.has(id)).slice(0, 16))
    setFirstFrame(current => ids.has(current) ? current : "")
    setLastFrame(current => ids.has(current) ? current : "")
  }), [])

  useEffect(() => {
    if (active) {
      sendCommand("tela.status")
      sendCommand("tela.models")
      sendCommand("tela.assets")
    } else if (player.current && !player.current.paused) player.current.pause()
  }, [active])

  function toggleAsset(id: string) {
    if (!selected.includes(id) && selected.length >= 16) { notify("最多选择 16 个参考素材"); return }
    setSelected(current => current.includes(id) ? current.filter(item => item !== id) : [...current, id])
  }

  function onUpload(event: ChangeEvent<HTMLInputElement>) {
    const files = Array.from(event.target.files ?? [])
    event.target.value = ""
    if (files.length && sendCommandWithFiles("tela.importAsset", {}, files)) notify("正在导入 Tela 素材")
  }

  function startRender() {
    if (!tela.installed) { setUpdateOpen(true); notify("请先选择安装 Tela 版本"); return }
    if (!prompt.trim()) { notify("请先填写提示词"); return }
    if (!videoModelId) { notify("请先把 Tela 视频模型放到创界模型库"); return }
    if (mode === "first-last-frame" && !firstFrame) { notify("首尾帧模式至少需要首帧"); return }
    if (!Number.isInteger(firstSteps) || firstSteps < 1 || firstSteps > 40 || !Number.isInteger(secondSteps) || secondSteps < 0 || secondSteps > 20) {
      notify("一采步数可填 1 到 40，二采步数可填 0 到 20"); return
    }
    if (!width || !height || width % 32 !== 0 || height % 32 !== 0 || width < 32 || height < 32) {
      notify("输出宽和高都需要是 32 的正整数倍"); return
    }
    if (secondSteps && (!upscalerId || width < 64 || height < 64)) { notify("二采需要放大模型，宽和高至少 64"); return }
    const audio = audioMode === "forced" && mode !== "full-reference" ? "generate" : audioMode
    if (audio === "forced" && chosen.filter(item => item.kind === "audio" || item.kind === "video").length !== 1) {
      notify("保留参考音频需要一个音频文件或一个有声视频"); return
    }
    setDismissedJob("")
    sendCommand("tela.render", {
      mode, prompt: prompt.trim(), referenceAssetIds: mode === "full-reference" ? selected : [],
      firstFrameId: mode === "first-last-frame" ? firstFrame : null, lastFrameId: mode === "first-last-frame" ? lastFrame : null,
      durationSeconds: Number(duration), width, height, stage1Steps: firstSteps, stage2Steps: secondSteps,
      latentUpscaler: secondSteps ? upscalerId : "", model: videoModelId, sampler, audioMode: audio,
    })
  }

  function setReferenceFromOutput() {
    if (!result) return
    const id = "output:" + result.name
    setAssets(current => current.some(item => item.id === id) ? current : [...current,
      { id, name: result.name, kind: "video", meta: "输出视频 · MP4" }])
    if (!selected.includes(id)) toggleAsset(id)
    setMode("full-reference")
  }

  function favoriteOutput() {
    if (!result || favoriteSaved || favoriteBusy) return
    if (sendCommand("tela.favoriteOutput", { name: result.name })) setPendingFavorite(result.name)
  }

  function toggleLibrary() {
    if (!libraryOpen) sendCommand("tela.assets")
    setLibraryOpen(!libraryOpen)
  }

  return <section className="tela-panel" aria-label="Tela 视频生成">
    <header className="tela-panel-header">
      <div className="tela-heading"><span className="tela-mark"><Sparkles size={17} /></span><div><h1>Tela 视频</h1><p>MiniMax H3 · 视频与音频</p></div></div>
      <div className="tela-header-actions">
        <span className="tela-status" role="status"><span />{tela.busy ? "生成中" : tela.message}</span>
        <Button size="sm" variant="outline" type="button" aria-expanded={updateOpen} onClick={() => setUpdateOpen(!updateOpen)}>
          <PackageCheck size={15} />版本管理{tela.version && " · " + tela.version}
        </Button>
      </div>
    </header>

    {updateOpen && <section className="tela-update-panel" aria-label="Tela 版本管理">
      <div><strong>{tela.installed ? [tela.version, tela.variant].filter(Boolean).join(" · ") : "Tela 尚未安装"}</strong>
        <p role="status">{tela.updateMessage}{tela.updatePercent != null && " " + Math.round(tela.updatePercent) + "%"}</p></div>
      <div className="tela-update-actions">
        <select aria-label="CUDA 版本" value={variant} disabled={tela.updateBusy} onChange={event => { setVariant(event.target.value); setSelectedVersion("") }}>
          <option value="cu134">cu134 · R580+</option><option value="cu128">cu128 · R570+</option>
        </select>
        <select aria-label="Tela 版本" value={packageChoice?.version ?? ""} disabled={tela.updateBusy || !versions.length} onChange={event => setSelectedVersion(event.target.value)}>
          <option value="">选择版本</option>
          {versions.map(item => <option key={item.version} value={item.version}>{item.version}{item.local ? " · 已安装" : item.size ? " · " + Math.round(item.size / 1_000_000) + " MB" : ""}</option>)}
        </select>
        <Button size="sm" variant="outline" type="button" disabled={tela.updateBusy} onClick={() => sendCommand("tela.checkUpdates")}><RotateCcw size={14} />检查更新</Button>
        <Button size="sm" type="button" disabled={!packageChoice || tela.updateBusy || tela.busy} onClick={() => sendCommand("tela.installVersion", { version: selectedVersion, variant })}><Download size={14} />{packageChoice?.local ? "启用所选版本" : "选择并安装"}</Button>
      </div>
      <small>NVIDIA 驱动版本要求见 CUDA 选项。安装时校验发布包 SHA-256。</small>
    </section>}

    <div className="tela-mode-tabs" role="tablist" aria-label="Tela 生成模式">
      {modes.map(item => <button key={item.id} type="button" role="tab" aria-selected={mode === item.id} className={mode === item.id ? "selected" : ""} onClick={() => setMode(item.id)}>
        <strong>{item.label}</strong><small>{item.detail}</small>
      </button>)}
    </div>

    <div className="tela-panel-grid"><div className="tela-controls">
      <section className="tela-section tela-prompt-section">
        <div className="tela-section-title"><span>提示词</span></div>
        <textarea className="tela-prompt" aria-label="Tela 提示词" value={prompt} onChange={event => setPrompt(event.target.value)} placeholder="描述画面、镜头、动作、声音和对白…" maxLength={20000} />
        <div className="tela-prompt-footer"><span>{prompt.length.toLocaleString()} / 20,000</span><button type="button" onClick={() => setPrompt("")}><Trash2 size={13} />清空</button></div>
      </section>

      {mode !== "text-to-video" && <section className="tela-section">
        <div className="tela-section-title">
          <div><span>{mode === "full-reference" ? "参考素材" : "首尾帧"}</span>
            <small>{mode === "full-reference" ? "按选择顺序传给 Tela" : "至少选择一张首帧图片"}</small></div>
          <Button size="sm" variant="outline" type="button" aria-expanded={libraryOpen} onClick={toggleLibrary}><ImagePlus size={14} />选择素材</Button>
        </div>
        {mode === "full-reference" ? <div className="tela-asset-tray">
          {chosen.length ? chosen.map(asset => <div key={asset.id} className="tela-asset-chip">
            <span className={"tela-kind tela-kind-" + asset.kind}><AssetIcon kind={asset.kind} /></span>
            <span><strong>{asset.name}</strong><small>{asset.meta}</small></span>
            <button type="button" aria-label={"移除参考素材：" + asset.name} onClick={() => toggleAsset(asset.id)}><X size={13} /></button>
          </div>) : <p className="tela-empty-inline">从创界素材库选择，或添加本地文件。</p>}
        </div> : <div className="tela-frame-grid">
          <FrameSlot label="首帧" id={firstFrame} assets={images} onChoose={setFirstFrame} />
          <FrameSlot label="尾帧" id={lastFrame} assets={images} onChoose={setLastFrame} />
        </div>}
        {libraryOpen && <div className="tela-library">
          <div className="tela-library-head">
            <strong>创界素材库</strong>
            {mode === "full-reference" && <label><Search size={13} /><input aria-label="搜索 Tela 素材" placeholder="搜索名称" value={search} onChange={event => setSearch(event.target.value)} /></label>}
            <button type="button" aria-label="关闭素材库" onClick={() => setLibraryOpen(false)}><X size={14} /></button>
          </div>
          {mode === "full-reference" && <div className="tela-library-grid">{displayAssets.length ? displayAssets.map(asset => <button key={asset.id} type="button" className={selected.includes(asset.id) ? "chosen" : ""} aria-pressed={selected.includes(asset.id)} onClick={() => toggleAsset(asset.id)}>
            {asset.cover ? <img src={asset.cover} alt="" loading="lazy" /> : <span className={"tela-library-icon tela-kind-" + asset.kind}><AssetIcon kind={asset.kind} /></span>}
            <span className="tela-library-item-text"><strong>{asset.name}</strong><small>{asset.meta}</small></span>
            {selected.includes(asset.id) && <Check size={14} />}
          </button>) : <p className="tela-empty-inline">{search ? "找不到匹配的素材" : "素材库中暂无参考素材"}</p>}</div>}
          <div className="tela-library-foot">
            <input ref={upload} hidden type="file" multiple accept={mode === "first-last-frame" ? "image/*" : "image/*,video/*,audio/*"} onChange={onUpload} />
            <Button size="sm" variant="outline" type="button" onClick={() => upload.current?.click()}><Upload size={14} />添加本地文件</Button>
          </div>
        </div>}
      </section>}

      <section className="tela-section">
        <div className="tela-section-title"><div><span>一采 / 二采</span><small>二采使用模型库中的 H3 潜空间放大模型</small></div><span className="tela-total-steps">{totalSteps} 步</span></div>
        <div className="tela-stage-track">
          <div className="tela-stage-line"><span style={{ width: Math.max(0, Math.min(100, firstSteps / Math.max(1, totalSteps) * 100)) + "%" }} /></div>
          <div className="tela-stage-labels"><span><strong>一采</strong><small>{firstSteps} 步 · 基础画面</small></span>
            <span><strong>二采</strong><small>{secondSteps ? secondSteps + " 步 · 高分辨率细化" : "已关闭"}</small></span></div>
        </div>
        <div className="tela-stage-fields">
          <label>一采步数<input aria-label="一采步数" type="number" min="1" max="40" value={stage1Steps} onChange={event => setStage1Steps(event.target.value)} /></label>
          <label>二采步数<input aria-label="二采步数" type="number" min="0" max="20" value={stage2Steps} onChange={event => setStage2Steps(event.target.value)} /></label>
          <label>二采放大模型<select aria-label="二采放大模型" value={upscalerId} disabled={!secondSteps || !upscalers.length} onChange={event => setUpscaler(event.target.value)}>
            {!upscalers.length && <option value="">未找到放大模型</option>}
            {upscalers.map(item => <option key={item.id} value={item.id}>{item.name}</option>)}
          </select></label>
        </div>
      </section>

      <section className="tela-section">
        <div className="tela-section-title"><span>视频设置</span>
          <Button size="sm" variant="outline" type="button" aria-label="刷新 Tela 模型" onClick={() => sendCommand("tela.models")}><RotateCcw size={14} /></Button></div>
        <div className="tela-settings-grid">
          <label>时长<select aria-label="视频时长" value={duration} onChange={event => setDuration(event.target.value)}>{durations.map(item => <option key={item} value={item}>{item} 秒</option>)}</select></label>
          <label>输出分辨率<select aria-label="视频分辨率" value={resolution} onChange={event => setResolution(event.target.value)}>{resolutions.map(item => <option key={item}>{item}</option>)}</select></label>
          <label>模型<select aria-label="Tela 模型" value={videoModelId} onChange={event => setModel(event.target.value)}>
            {!videoModels.length && <option value="">未找到 Tela 视频模型</option>}
            {videoModels.map(item => <option key={item.id} value={item.id}>{item.name}</option>)}
          </select></label>
          {resolution === "自定义" && <label>自定义宽高<input aria-label="自定义分辨率" value={customResolution} onChange={event => setCustomResolution(event.target.value)} placeholder="1024×576" /></label>}
        </div>
        {!videoModels.length && <p className="tela-empty-inline">将 H3 视频权重放到模型库的 mods/diffusion_models 后刷新。</p>}
      </section>

      <button type="button" className="tela-advanced-toggle" aria-expanded={advancedOpen} onClick={() => setAdvancedOpen(!advancedOpen)}>
        <Settings2 size={15} />高级参数<ChevronDown size={14} className={advancedOpen ? "rotated" : ""} />
      </button>
      {advancedOpen && <section className="tela-section tela-settings-grid tela-advanced-fields">
        <label>采样器<select aria-label="采样器" value={sampler} onChange={event => setSampler(event.target.value)}><option>euler</option><option>lcm</option><option>piflow</option></select></label>
        <label>音频模式<select aria-label="音频模式" value={mode !== "full-reference" && audioMode === "forced" ? "generate" : audioMode} onChange={event => setAudioMode(event.target.value)}>
          <option value="generate">生成对白与声音</option>
          {mode === "full-reference" && <option value="forced">保留参考音频</option>}
          <option value="none">不生成音频</option>
        </select></label>
      </section>}
      <div className="tela-submit-row">
        <Button id="telaRender" type="button" size="lg" onClick={startRender} disabled={tela.busy || tela.updateBusy}><Sparkles size={16} />{tela.busy ? "正在生成…" : "生成 Tela 视频"}</Button>
        <Button type="button" size="lg" variant="outline" disabled={tela.busy} onClick={() => { setPrompt(""); setSelected([]); setFirstFrame(""); setLastFrame(""); setDismissedJob(jobKey) }}><RotateCcw size={15} />重置</Button>
      </div>
    </div>

    <aside className="tela-result-column">
      <section className="tela-preview-card">
        <header><div><strong>实时预览</strong><small role="status">{showJob ? tela.jobMessage : "生成后显示预览和成片"}</small></div><span className="tela-preview-badge"><Video size={14} />{duration} 秒</span></header>
        <div className={"tela-preview-stage" + (result ? " has-result" : "")}>
          {result ? <video ref={player} controls preload={active ? "metadata" : "none"} className="tela-result-video" src={result.url} aria-label="Tela 成片" /> :
            tela.busy && tela.previewUrl ? <img className="tela-live-preview" src={tela.previewUrl} alt="Tela 实时预览" /> :
              <><div className="tela-orbit" aria-hidden="true"><span /><span /><span /></div><strong>{tela.busy ? tela.progress + "%" : "等待生成"}</strong></>}
        </div>
        {tela.busy && <div className="tela-progress" role="progressbar" aria-label="Tela 生成进度" aria-valuenow={tela.progress}><span style={{ width: tela.progress + "%" }} /></div>}
        {result && <div className="tela-preview-meta">
          <Button size="sm" variant="outline" type="button" onClick={setReferenceFromOutput}><ImagePlus size={14} />用作参考</Button>
          <Button size="sm" variant="outline" type="button" onClick={favoriteOutput} disabled={favoriteSaved || favoriteBusy}>
            {favoriteSaved ? <Check size={14} /> : <Bookmark size={14} />}{favoriteSaved ? "已收藏" : favoriteBusy ? "收藏中…" : "收藏到素材库"}
          </Button>
          <Button size="sm" variant="outline" type="button" onClick={() => window.launcherUi?.navigate("material-output")}><Film size={14} />打开输出媒体</Button>
        </div>}
        {!result && <div className="tela-preview-meta"><span><Clock3 size={13} />{duration} 秒</span><span>{width && height ? width + "×" + height : "·"}</span><span>{totalSteps} 步</span></div>}
      </section>
      <section className="tela-queue-card">
        <header><strong>最近任务</strong>{showJob && !tela.busy && <button type="button" aria-label="清空任务" onClick={() => setDismissedJob(jobKey)}><Trash2 size={14} /></button>}</header>
        {showJob ? <div className={"tela-job-row" + (result ? " completed" : "")}>
          <span className="tela-job-icon">{tela.busy ? <LoaderCircle className="spinner" size={15} /> : result ? <Check size={15} /> : <Film size={15} />}</span>
          <div><strong>{result?.name ?? tela.jobId ?? "Tela 任务"}</strong><small title={tela.jobMessage}>{tela.jobMessage}</small></div>
          {tela.busy && <button type="button" aria-label="取消 Tela 任务" disabled={tela.jobStatus === "cancelling"} onClick={() => sendCommand("tela.cancel")}><Pause size={14} /></button>}
        </div> : <div className="tela-queue-empty"><Film size={19} /><span>暂无任务</span></div>}
      </section>
    </aside>
  </div>
  </section>
}

function FrameSlot({ label, id, assets, onChoose }: { label: string; id: string; assets: TelaAsset[]; onChoose: (id: string) => void }) {
  return <label className="tela-frame-slot">
    <span className="tela-frame-slot-label"><strong>{label}</strong></span>
    <select aria-label={label} value={id} onChange={event => onChoose(event.target.value)}>
      <option value="">未选择</option>
      {assets.map(asset => <option key={asset.id} value={asset.id}>{asset.name}</option>)}
    </select>
  </label>
}
