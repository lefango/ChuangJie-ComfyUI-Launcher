import { useMemo, useState, type FormEvent } from "react"
import { ArrowUpRight, Check, Clock3, Copy, FileImage, FolderOpen, Link, LockKeyhole, Pencil, RefreshCw, ShieldCheck, Trash2, X } from "lucide-react"
import { PresenceDialog } from "../../components/motion"
import { Button } from "../../components/ui/button"
import { Input } from "../../components/ui/input"
import { categoryPath } from "./categoryPath"
import { categorySelected, materialSelected } from "./shares"
import type { MaterialLibrary } from "./storage"
import type { Share, ShareDefaults, ShareState } from "./shares"

type SettingsValue = { duration: number; unit: ShareDefaults["unit"]; note: string; password: string; reusePassword: boolean }
function expiresAtText(expiresAt: string) {
  const date = new Date(expiresAt)
  if (!Number.isFinite(date.getTime())) return "时间未知"
  return new Intl.DateTimeFormat("zh-CN", { month: "long", day: "numeric", hour: "2-digit", minute: "2-digit", hourCycle: "h23" }).format(date)
}
function shareItems(share: Share, library: MaterialLibrary) {
  const byId = new Map(library.categories.map(category => [category.id, category]))
  return library.materials.filter(item => materialSelected(share.selection, byId, item))
}
function scopeName(share: Share, items: MaterialLibrary["materials"], library: MaterialLibrary) {
  if (share.selection.all) return "全部素材"
  const byId = new Map(library.categories.map(category => [category.id, category]))
  const folders = library.categories.filter(category => categorySelected(share.selection, byId, category.id))
    .filter(category => !category.parent || !categorySelected(share.selection, byId, category.parent))
  const selected = Object.values(share.selection.materials).filter(Boolean).length
  if (selected && !folders.length) return items.length === 1 ? items[0].name : "已选图片"
  const names = folders.slice(0, 2).map(category => category.name)
  return names.length ? names.join("、") + (folders.length > 2 ? "等分类" : "") : items.length ? "已选图片" : "空分享"
}
function ScopeSummary({ share, library }: { share: Share; library: MaterialLibrary }) {
  const items = shareItems(share, library)
  const excluded = Object.entries(share.selection.materials).filter(([, value]) => !value).length
  const selected = Object.values(share.selection.materials).filter(Boolean).length
  const names = !share.selection.all ? items.slice(0, 2).map(item => item.name).join("、") : ""
  return <><strong className="share-scope-title">{scopeName(share, items, library)}</strong><small className="share-scope-count">{items.length} 张{names ? " · " + names : share.selection.all ? " · 包含后续新增" : ""}{excluded ? " · 排除 " + excluded + " 张" : ""}{selected && !items.length ? " · 已选 " + selected + " 张" : ""}</small></>
}
export function ShareSettings({ editing, defaults, busy, error, close, save }: {
  editing: boolean; defaults: ShareDefaults; busy: boolean; error: string; close: () => void; save: (settings: SettingsValue) => void
}) {
  const [duration, setDuration] = useState(String(defaults.duration))
  const [unit, setUnit] = useState(defaults.unit)
  const [note, setNote] = useState(defaults.note)
  const [protect, setProtect] = useState(defaults.hasPassword)
  const [password, setPassword] = useState("")
  const [usePrevious, setUsePrevious] = useState(defaults.hasPassword)
  function submit(event: FormEvent) {
    event.preventDefault()
    if (busy) return
    save({ duration: Number(duration), unit, note, password: protect && !usePrevious ? password : "", reusePassword: protect && usePrevious })
  }
  function preset(minutes: number) {
    const asHours = minutes % 60 === 0
    setDuration(String(asHours ? minutes / 60 : minutes))
    setUnit(asHours ? "hours" : "minutes")
  }
  return <PresenceDialog open onOpenChange={open => { if (!open && !busy) close() }} title="设置分享" className="share-settings-dialog">
    <form id="materialShareSettings" onSubmit={submit}>
      <p className="share-dialog-intro">{editing ? "调整哪些图片显示在原分享链接中。链接地址与访问设置会保留。" : "设置访问期限与下载方式。分享链接将在确认后生成。"}</p>
      {editing ? <><div className="share-preserved-note"><ShieldCheck size={17} />这次只调整图片范围，原有备注、访问期限、下载密码和链接都会保留。</div><div className="share-note-kept"><small>分享备注</small><p>{note.trim() || "没有添加备注"}</p></div></> : <>
        <fieldset className="share-form-section"><legend><Clock3 size={17} />访问期限</legend>
          <div className="share-duration"><label className="field-label" htmlFor="shareDuration">分享时间<Input id="shareDuration" required type="number" min={1} max={2147483647} step={1} value={duration} onChange={event => setDuration(event.target.value)} /></label>
            <label className="field-label" htmlFor="shareDurationUnit">单位<select id="shareDurationUnit" className="form-select" aria-label="分享时间单位" value={unit} onChange={event => setUnit(event.target.value === "hours" ? "hours" : "minutes")}><option value="minutes">分钟</option><option value="hours">小时</option></select></label>
          </div>
          <div className="share-presets" aria-label="常用分享时长">{[[30,"30 分钟"],[120,"2 小时"],[1440,"24 小时"]].map(([minutes, label]) => <button key={minutes} type="button" aria-pressed={Number(duration) === (minutes as number) / (unit === "hours" ? 60 : 1)} onClick={() => preset(minutes as number)}>{label}</button>)}</div>
        </fieldset>
        <fieldset className="share-form-section"><legend><LockKeyhole size={17} />下载保护</legend>
          <label className="share-toggle"><input type="checkbox" checked={protect} onChange={event => setProtect(event.target.checked)} /><span className="share-toggle-icon"><LockKeyhole size={17} /></span><span><strong>下载需要密码</strong><small>访客仍可浏览素材，输入密码后才能下载。</small></span></label>
          {protect && defaults.hasPassword && <label className="share-reuse-check"><input type="checkbox" aria-label="沿用上次密码" checked={usePrevious} onChange={event => setUsePrevious(event.target.checked)} />沿用上次分享的密码</label>}
          {protect && !usePrevious && <label className="field-label share-password-field">下载密码<Input type="password" required maxLength={256} autoComplete="new-password" value={password} onChange={event => setPassword(event.target.value)} placeholder="设置一个仅用于下载的密码" /></label>}
        </fieldset>
      </>}
      {!editing && <fieldset className="share-form-section share-note-section"><legend><Pencil size={17} />分享备注 <small>选填</small></legend>
        <textarea id="shareNote" aria-label="分享备注（选填）" maxLength={4000} className="form-textarea" rows={3} value={note} onChange={event => setNote(event.target.value)} placeholder="说明这组素材适合什么场景或用途" />
      </fieldset>}
      {error && <p role="alert">{error}</p>}
      <div className="dialog-actions"><Button variant="outline" type="button" disabled={busy} onClick={close}>返回素材</Button><Button type="submit" disabled={busy}>{busy ? "正在保存…" : editing ? "保存素材范围" : "创建分享链接"}</Button></div>
    </form>
  </PresenceDialog>
}
export function SharePreview({ share, library, close, copy, copied }: { share: Share; library: MaterialLibrary; close: () => void; copy: () => void; copied: boolean }) {
  const items = useMemo(() => shareItems(share, library), [share, library])
  const expiry = new Date(share.expiresAt)
  return <PresenceDialog open onOpenChange={open => { if (!open) close() }} title="分享页面预览" className="share-preview-dialog">
    <div className="public-share-heading"><span className="public-share-brand">创界素材分享</span><span className={share.cancelled ? "share-state-pill ended" : "share-state-pill"}>{share.cancelled ? "已取消" : "正在分享"}</span>
      <h3>{share.note.trim().split(String.fromCharCode(10))[0]?.slice(0, 64) || "与您分享一组图片素材"}</h3>
      <p>{share.note.trim() || "打开即可浏览这组由创界素材管理器分享的图片。"}</p>
      <span className="public-share-time"><Clock3 size={15} />{Number.isFinite(expiry.getTime()) ? "有效至 " + expiresAtText(share.expiresAt) : "有效时间未知"}</span>
    </div>
    {share.hasPassword && <div className="public-share-protection"><LockKeyhole size={17} /><span><strong>下载受到密码保护</strong><small>浏览素材无需密码，下载时需要分享者提供的密码。</small></span></div>}
    <div className="public-share-meta"><strong>{items.length} 张图片</strong><ScopeSummary share={share} library={library} /></div>
    <div className="public-share-gallery">{items.map(item => <article key={item.id} className="public-share-item"><span>{item.cover ? <img src={item.cover} alt={item.name} /> : <FileImage />}</span><strong>{item.name}</strong><small>{categoryPath(library.categories, item.categoryId) || "未分类"}</small></article>)}{!items.length && <p className="library-empty">尚未选择可分享的图片。</p>}</div>
    <div className="public-share-footer"><span>创界 · 包容万象，收纳每一份灵感</span><Button onClick={copy}><Copy size={15} />{copied ? "链接已复制" : "复制分享链接"}</Button></div>
  </PresenceDialog>
}

export function ShareManager({ state, library, busy, error, close, edit, run }: {
  state: ShareState | null; library: MaterialLibrary; busy: boolean; error: string; close: () => void; edit: (share: Share) => void;
  run: (action: string, body?: Record<string, unknown>) => void
}) {
  const [confirmation, setConfirmation] = useState<{ share: Share; action: "cancel" | "delete" } | null>(null)
  const [preview, setPreview] = useState<Share | null>(null)
  const [copiedToken, setCopiedToken] = useState("")
  const [copyError, setCopyError] = useState("")
  const [filter, setFilter] = useState("全部")
  const shares = [...(state?.shares ?? [])].reverse()
  const visibleShares = shares.filter(share => filter === "全部" || (filter === "有效" ? !share.cancelled && new Date(share.expiresAt).getTime() > Date.now() : share.cancelled || new Date(share.expiresAt).getTime() <= Date.now()))
  async function copy(url: string, token: string) {
    setCopyError("")
    try { await navigator.clipboard.writeText(url); setCopiedToken(token); return } catch {}
    const area = document.createElement("textarea")
    area.value = url
    area.style.position = "fixed"
    area.style.opacity = "0"
    document.body.append(area)
    area.select()
    const copied = document.execCommand("copy")
    area.remove()
    setCopiedToken(copied ? token : "")
    setCopyError(copied ? "" : "复制失败，请点分享链接并手动复制。")
  }
  return <>
    <PresenceDialog open={!preview} onOpenChange={open => { if (!open && !busy && !preview) close() }} title="分享记录" className="material-share-manager" description="查看与管理已创建的素材分享。">
      {state?.networkError && <div className="share-network-error" role="status"><span>{state.networkError}</span><Button variant="outline" disabled={busy} onClick={() => run("retry")}><RefreshCw size={14} />重新连接</Button></div>}
      <div className="share-manager-overview"><div><span className="share-overview-icon"><Link size={17} /></span><p>素材分享<span>创建的链接与有效期限</span></p></div><strong>{shares.length}<small> 条记录</small></strong></div>
      <nav className="share-filter" aria-label="筛选分享记录">{["全部", "有效", "已结束"].map(item => <button key={item} type="button" aria-pressed={filter === item} onClick={() => setFilter(item)}>{item}<small>{item === "全部" ? shares.length : shares.filter(share => item === "有效" ? !share.cancelled && new Date(share.expiresAt).getTime() > Date.now() : share.cancelled || new Date(share.expiresAt).getTime() <= Date.now()).length}</small></button>)}</nav>
      <div className="share-records" aria-live="polite">
        {busy && !state?.shares.length && <div className="share-empty"><Link size={30} /><p>正在读取分享记录…</p></div>}
        {!busy && !visibleShares.length && <div className="share-empty"><FolderOpen size={34} strokeWidth={1.4} /><h3>{shares.length ? "这个筛选下没有分享" : "这里还没有分享"}</h3><p>{shares.length ? "切换筛选查看其他记录。" : "完成素材选择后，即可创建一个链接分享出去。"}</p></div>}
        {visibleShares.map(share => {
          const items = shareItems(share, library)
          const expired = !share.cancelled && new Date(share.expiresAt).getTime() <= Date.now()
          const ended = share.cancelled || expired
          const image = items.find(item => item.cover)?.cover
          const status = share.cancelled ? "已取消" : expired ? "已过期" : "正在分享"
          return <article key={share.token} className={"share-record" + (ended ? " is-ended" : "")}>
            <div className="share-record-art">{image ? <img src={image} alt="" /> : <FolderOpen size={25} />}</div>
            <div className="share-record-body">
              <div className="share-record-top"><ScopeSummary share={share} library={library} /><span className={ended ? "share-state-pill ended" : "share-state-pill"}>{ended ? <X size={12} /> : <Check size={12} />}{status}</span></div>
              <p className="share-record-expiry">{ended ? share.cancelled ? "此链接已停止访问" : "链接已到期，分享记录仍保留" : "有效至 " + expiresAtText(share.expiresAt)}</p>
              {!!share.note && <p className="share-record-note">{share.note.split(String.fromCharCode(10))[0]}</p>}
              <Input className="share-link-field" aria-label="分享链接" readOnly value={share.url ?? "链接暂不可用"} onFocus={event => event.target.select()} />
              <div className="share-row-actions">
                <Button variant="outline" size="sm" disabled={busy || !share.url} onClick={() => setPreview(share)}><ArrowUpRight size={14} />查看页面</Button>
                <Button variant="outline" size="sm" disabled={busy || !share.url} onClick={() => share.url && void copy(share.url, share.token)}><Copy size={14} />{copiedToken === share.token ? "已复制" : "复制链接"}</Button>
                <span className="share-row-spacer" />
                <Button variant="ghost" size="sm" disabled={busy || share.cancelled} onClick={() => edit(share)}><Pencil size={14} />调整范围</Button>
                <Button variant="ghost" size="sm" disabled={busy || share.cancelled} onClick={() => setConfirmation({ share, action: "cancel" })}><X size={14} />取消</Button>
                <Button variant="ghost" size="sm" className="share-delete" disabled={busy} onClick={() => setConfirmation({ share, action: "delete" })}><Trash2 size={14} />删除</Button>
              </div>
              {confirmation?.share.token === share.token && <div className="share-confirmation" role="group" aria-label={confirmation.action === "cancel" ? "确认取消分享" : "确认删除分享"}>
                <span>{confirmation.action === "cancel" ? "取消后链接将立即失效，记录会保留。" : "删除后链接立即失效，记录将被移除。"}</span>
                <Button variant="outline" size="sm" onClick={() => setConfirmation(null)}>返回</Button>
                <Button size="sm" className={confirmation.action === "delete" ? "destructive" : ""} disabled={busy} onClick={() => { run(confirmation.action, { token: share.token }); setConfirmation(null) }}>确认{confirmation.action === "cancel" ? "取消" : "删除"}</Button>
              </div>}
            </div>
          </article>
        })}
      </div>
      {copyError && <p className="share-copy-error" role="status">{copyError}</p>}
      {error && <p className="share-copy-error" role="alert">{error}</p>}
      <div className="dialog-actions"><Button variant="outline" disabled={busy} onClick={() => run("list")}><RefreshCw size={15} />刷新记录</Button><Button disabled={busy} onClick={close}>完成</Button></div>
    </PresenceDialog>
    {preview && <SharePreview share={preview} library={library} copied={copiedToken === preview.token} copy={() => preview.url && void copy(preview.url, preview.token)} close={() => setPreview(null)} />}
  </>
}
