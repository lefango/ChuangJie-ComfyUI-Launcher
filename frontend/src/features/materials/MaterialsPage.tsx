import { useEffect, useMemo, useRef, useState, useSyncExternalStore, type DragEvent, type FormEvent } from "react"
import { ChevronRight, FileImage, Folder, ImagePlus, Layers3, Pencil, Search, Trash2 } from "lucide-react"
import { PresenceDialog } from "../../components/motion"
import { Button } from "../../components/ui/button"
import { Input } from "../../components/ui/input"
import { requestMaterials, type MaterialCategory, type MaterialItem, type MaterialLibrary } from "./storage"
import { categoryScope, MaterialSyncQueue } from "./sync"
import { categoryChain, categoryPath } from "./categoryPath"
import { ShareManager, ShareSettings } from "./ShareDialogs"
import { categorySelected, emptySelection, materialSelected, requestShares, toggleFolder, toggleMaterial, type Share, type ShareSelection, type ShareState } from "./shares"
import "./materials.css"

type MaterialView = "materials" | "category"
type CategoryDraft = { id: string; name: string; parent: string; cover: string | null }
type MaterialDraft = { id: string; name: string; categoryId: string; note: string; cover: string | null }
type UploadDraft = { id: string; name: string; categoryId: string; note: string; cover: string | null }
type DeleteDraft = { kind: "category" | "material"; id: string; name: string }

const STORAGE_KEY = ["chuangjie", "materials", "library", "v1"].join(".")

function readFileAsDataUrl(file: File) {
  return new Promise<string>((resolve, reject) => {
    const reader = new FileReader()
    reader.onload = () => typeof reader.result === "string" ? resolve(reader.result) : reject(new Error("invalid-image"))
    reader.onerror = () => reject(reader.error ?? new Error("image-read-failed"))
    reader.readAsDataURL(file)
  })
}

function newId(prefix: string) {
  const random = globalThis.crypto?.randomUUID?.()
  return `${prefix}-${random ?? `${Date.now()}-${Math.random().toString(16).slice(2)}`}`
}

function cleanText(value: unknown, limit: number) {
  return typeof value === "string" ? value.slice(0, limit) : ""
}

function emptyLibrary(): MaterialLibrary {
  return { version: 1, revision: 0, categories: [], materials: [] }
}

function loadLibrary(): MaterialLibrary {
  try {
    const raw = globalThis.localStorage?.getItem(STORAGE_KEY)
    if (!raw) return emptyLibrary()
    const parsed = JSON.parse(raw) as Partial<MaterialLibrary> | null
    if (!parsed || parsed.version !== 1 || !Array.isArray(parsed.categories) || !Array.isArray(parsed.materials)) throw new Error("invalid-legacy-library")
    const categories: MaterialCategory[] = []
    const seenCategories = new Set<string>()
    for (const item of parsed.categories) {
      if (!item || typeof item.id !== "string" || seenCategories.has(item.id)) continue
      const name = cleanText(item.name, 80).trim()
      if (!name) continue
      seenCategories.add(item.id)
      categories.push({ id: item.id, name, parent: typeof item.parent === "string" ? item.parent : "", cover: typeof item.cover === "string" ? item.cover : null })
    }
    const parentIds = new Set(categories.map(item => item.id))
    for (const item of categories) if (item.parent && !parentIds.has(item.parent)) item.parent = ""
    const materials: MaterialItem[] = []
    const seenMaterials = new Set<string>()
    for (const item of parsed.materials) {
      if (!item || typeof item.id !== "string" || seenMaterials.has(item.id)) continue
      const name = cleanText(item.name, 120).trim()
      if (!name) continue
      seenMaterials.add(item.id)
      materials.push({
        id: item.id,
        name,
        categoryId: typeof item.categoryId === "string" && parentIds.has(item.categoryId) ? item.categoryId : "",
        note: cleanText(item.note, 100_000),
        cover: typeof item.cover === "string" && item.cover.startsWith("data:image/") ? item.cover : null,
        updatedAt: cleanText(item.updatedAt, 40),
      })
    }
    return { version: 1, revision: 0, categories, materials }
  } catch {
    throw new Error("旧版素材缓存格式无效，原缓存已保留；可继续使用素材库。")
  }
}

export function MaterialsPage() {
  const [sync] = useState(() => new MaterialSyncQueue(requestMaterials))
  const { library, pendingCount, error: syncError, retrying } = useSyncExternalStore(sync.subscribe, sync.getSnapshot)
  const [ready, setReady] = useState(false)
  const [readingCover, setReadingCover] = useState(false)
  const [readingCategoryCover, setReadingCategoryCover] = useState(false)
  const coverReader = useRef<FileReader | null>(null)
  const coverReadSequence = useRef(0)
  const [query, setQuery] = useState("")
  const [view, setView] = useState<MaterialView>("materials")
  const [categoryId, setCategoryId] = useState("")
  const [categoryDraft, setCategoryDraft] = useState<CategoryDraft | null>(null)
  const [materialDraft, setMaterialDraft] = useState<MaterialDraft | null>(null)
  const [uploadQueue, setUploadQueue] = useState<UploadDraft[]>([])
  const [dragging, setDragging] = useState(false)
  const [deleteDraft, setDeleteDraft] = useState<DeleteDraft | null>(null)
  const [storageWarning, setStorageWarning] = useState("")
  const [status, setStatus] = useState("")
  const [selection, setSelection] = useState<ShareSelection | null>(null)
  const [editingShare, setEditingShare] = useState<Share | null>(null)
  const [shareState, setShareState] = useState<ShareState | null>(null)
  const [shareBusy, setShareBusy] = useState(false)
  const [shareError, setShareError] = useState("")
  const [settingsOpen, setSettingsOpen] = useState(false)
  const [managerOpen, setManagerOpen] = useState(false)
  const coverInput = useRef<HTMLInputElement>(null)
  const materialEditTrigger = useRef<HTMLButtonElement>(null)
  const categoryCoverInput = useRef<HTMLInputElement>(null)
  const categoryCoverReadSequence = useRef(0)
  const { categories, materials } = library
  const currentCategory = categories.find(item => item.id === categoryId)
  const chain = currentCategory ? categoryChain(categories, currentCategory.id) : []
  const currentCounts = useMemo(() => {
    const counts = new Map<string, number>()
    for (const category of categories) {
      const scope = categoryScope(categories, category.id)
      counts.set(category.id, materials.filter(item => scope.has(item.categoryId)).length)
    }
    return counts
  }, [categories, materials])
  const visibleMaterials = useMemo(() => {
    const term = query.trim().toLowerCase()
    const items = materials.filter(item => term
      ? [item.name, item.note, categoryPath(categories, item.categoryId)].join("\n").toLowerCase().includes(term)
      : item.categoryId === categoryId)
    return [...items].sort((a, b) => a.name.localeCompare(b.name))
  }, [materials, categories, query, categoryId])
  const rootCategories = categories.filter(item => !item.parent).sort((a, b) => a.name.localeCompare(b.name))
  const childCategories = categories.filter(item => item.parent === categoryId).sort((a, b) => a.name.localeCompare(b.name))
  const categoryCards = categoryId ? childCategories : rootCategories
  const uploadCount = uploadQueue.length
  const categoriesById = useMemo(() => new Map(categories.map(item => [item.id, item])), [categories])
  useEffect(() => {
    let active = true
    async function initialize() {
      try {
        let result = await requestMaterials("library")
        if (!result.library.legacyImported && globalThis.localStorage?.getItem(STORAGE_KEY)) {
          result = await requestMaterials("import", loadLibrary())
        }
        if (active) {
          sync.initialize(result)
          setStorageWarning("")
          setReady(true)
        }
      } catch (error) {
        if (active) setStorageWarning(error instanceof Error ? error.message : "素材库读取失败，请重新打开启动器。")
        try {
          const result = await requestMaterials("library")
          if (active) { sync.initialize(result); setReady(true) }
        } catch {}
      }
    }
    void initialize()
    return () => { active = false }
  }, [sync])
  useEffect(() => {
    if (ready && categoryId && !categories.some(item => item.id === categoryId)) setCategoryId("")
  }, [ready, categoryId, categories])
  useEffect(() => () => {
    coverReadSequence.current += 1
    coverReader.current?.abort()
  }, [])
  useEffect(() => {
    if (!uploadQueue.length) return
    const timer = globalThis.setTimeout(() => {
      document.querySelector<HTMLInputElement>("#materialUploadName")?.focus({ preventScroll: true })
    }, 80)
    return () => globalThis.clearTimeout(timer)
  }, [uploadCount])

  function commit(operation: Parameters<MaterialSyncQueue["enqueue"]>[0], body: Parameters<MaterialSyncQueue["enqueue"]>[1]) {
    if (!ready) return false
    sync.enqueue(operation, body)
    setStorageWarning("")
    setStatus("")
    return true
  }

  function notify(message: string) {
    setStatus(message)
  }

  async function runShare(action: string, body: Record<string, unknown> = {}) {
    setShareBusy(true)
    setShareError("")
    try {
      const result = await requestShares(action,body)
      setShareState(result)
      return result
    }
    catch (error) { setShareError(error instanceof Error ? error.message : "分享操作失败。"); return null }
    finally { setShareBusy(false) }
  }

  async function startSelection() {
    setShareError("")
    const result = await runShare("list")
    if (!result) return
    setSelection(result.defaults.selection)
    setEditingShare(null)
  }

  function stopSelection() {
    setSelection(null)
    setEditingShare(null)
    setShareError("")
  }

  function selectAll() {
    if (!selection) return
    setSelection(emptySelection(!selection.all))
  }

  function toggleShareItem(item: MaterialItem) {
    setSelection(current => current ? toggleMaterial(current,categoriesById,item) : current)
  }

  function toggleShareFolder(folder: MaterialCategory) {
    setSelection(current => current ? toggleFolder(current,library,folder) : current)
  }

  async function openShareManager() {
    setManagerOpen(true)
    await runShare("list")
  }

  async function beginEditShare(share: Share) {
    setManagerOpen(false)
    setEditingShare(share)
    setSelection(share.selection)
  }

  async function saveShareSettings(settings: { duration: number; unit: "minutes" | "hours"; note: string; password: string; reusePassword: boolean }) {
    if (!selection) return
    if (editingShare) {
      const saved = await runShare("edit",{ token:editingShare.token,selection })
      if (saved) { setSettingsOpen(false); stopSelection(); await openShareManager() }
      return
    }
    const saved = await runShare("create",{ ...settings,selection })
    if (saved) { setSettingsOpen(false); stopSelection(); await openShareManager() }
  }

  function changeView(next: MaterialView, nextCategoryId = "") {
    setView(next)
    setCategoryId(nextCategoryId)
  }

  function openCreateCategory(parent = "") {
    setStorageWarning("")
    setCategoryDraft({ id: newId("category"), name: "", parent, cover: null })
  }

  function openEditCategory(category: MaterialCategory) {
    setStorageWarning("")
    setCategoryDraft({ id: category.id, name: category.name, parent: category.parent, cover: category.cover ?? null })
  }

  function saveCategory(event: FormEvent) {
    event.preventDefault()
    if (!categoryDraft) return
    const name = categoryDraft.name.trim()
    if (!name) { notify("请输入分类名称。"); return }
    const conflict = categories.some(item => item.id !== categoryDraft.id && item.parent === categoryDraft.parent && item.name.toLowerCase() === name.toLowerCase())
    if (conflict) { notify("同一层级已存在同名分类。"); return }
    if (commit("category.save", { ...categoryDraft, name })) setCategoryDraft(null)
  }

  function openMaterial(item: MaterialItem) {
    cancelCoverRead()
    setStorageWarning("")
    setMaterialDraft({ id: item.id, name: item.name, categoryId: item.categoryId, note: item.note, cover: item.cover })
  }

  function saveMaterial(event: FormEvent) {
    event.preventDefault()
    if (!materialDraft || readingCover || coverReader.current) return
    const name = materialDraft.name.trim()
    if (!name) { notify("请输入素材名称。"); return }
    if (commit("material.save", { ...materialDraft, name })) closeMaterial()
  }

  async function addDroppedImages(fileList: FileList | undefined, destinationCategoryId: string) {
    if (!fileList?.length) return
    if (!ready) { notify("素材库正在读取，请稍后再导入图片。"); return }
    setStorageWarning("")
    const imageFiles = [...fileList].filter(item => item.type.startsWith("image/"))
    if (!imageFiles.length) { notify("请拖入图片文件。"); return }
    const accepted: UploadDraft[] = []
    let rejected = 0
    for (const file of imageFiles) {
      if (file.size > 64 * 1024 * 1024) { rejected += 1; continue }
      try {
        const cover = await readFileAsDataUrl(file)
        accepted.push({
          id: newId("material"),
          name: file.name.replace(/\.[^.]+$/, "").slice(0, 120).trim() || "未命名素材",
          categoryId: destinationCategoryId,
          note: "",
          cover,
        })
      } catch {
        rejected += 1
      }
    }
    if (rejected) notify(rejected === imageFiles.length ? "图片读取失败或超过 64 MB，请重新选择。" : `已跳过 ${rejected} 张超过 64 MB 或读取失败的图片。`)
    if (accepted.length) setUploadQueue(current => [...current, ...accepted])
  }

  function handleDragOver(event: DragEvent<HTMLElement>) {
    event.preventDefault()
    setDragging(true)
  }

  function handleDragLeave(event: DragEvent<HTMLElement>) {
    event.preventDefault()
    if (event.currentTarget === event.target) setDragging(false)
  }

  function handleDrop(event: DragEvent<HTMLElement>) {
    event.preventDefault()
    setDragging(false)
    void addDroppedImages(event.dataTransfer?.files, categoryId)
  }

  function saveUpload(event: FormEvent) {
    event.preventDefault()
    if (!uploadQueue.length) return
    const draft = uploadQueue[0]
    const name = draft.name.trim()
    if (!name) { notify("请输入素材名称。"); return }
    if (commit("material.save", { ...draft, name })) setUploadQueue(current => current.slice(1))
  }

  function chooseCover(file?: File) {
    if (!file || !materialDraft) return
    if (file.size > 64 * 1024 * 1024) { notify("单张图片不能超过 64 MB。"); return }
    cancelCoverRead()
    const sequence = coverReadSequence.current
    const materialId = materialDraft.id
    const reader = new FileReader()
    coverReader.current = reader
    setReadingCover(true)
    reader.onload = () => {
      if (sequence !== coverReadSequence.current) return
      setReadingCover(false)
      coverReader.current = null
      setMaterialDraft(current => current && current.id === materialId && typeof reader.result === "string" ? { ...current, cover: reader.result } : current)
    }
    reader.onerror = () => {
      if (sequence !== coverReadSequence.current) return
      setReadingCover(false)
      coverReader.current = null
      setStorageWarning("图片读取失败，请重新选择。")
    }
    reader.readAsDataURL(file)
  }

  function chooseCategoryCover(file?: File) {
    if (!file || !categoryDraft) return
    if (file.size > 64 * 1024 * 1024) { notify("单张图片不能超过 64 MB。"); return }
    categoryCoverReadSequence.current += 1
    const sequence = categoryCoverReadSequence.current
    const categoryId = categoryDraft.id
    const reader = new FileReader()
    setReadingCategoryCover(true)
    reader.onload = () => {
      if (sequence !== categoryCoverReadSequence.current) return
      setReadingCategoryCover(false)
      setCategoryDraft(current => current && current.id === categoryId && typeof reader.result === "string" ? { ...current, cover: reader.result } : current)
    }
    reader.onerror = () => {
      if (sequence !== categoryCoverReadSequence.current) return
      setReadingCategoryCover(false)
      setStorageWarning("分类封面读取失败，请重新选择。")
    }
    reader.readAsDataURL(file)
  }

  function cancelCoverRead() {
    coverReadSequence.current += 1
    coverReader.current?.abort()
    coverReader.current = null
    setReadingCover(false)
  }

  function closeMaterial() {
    cancelCoverRead()
    setMaterialDraft(null)
  }

  function closeCategory() {
    categoryCoverReadSequence.current += 1
    setReadingCategoryCover(false)
    setCategoryDraft(null)
  }

  function confirmDelete() {
    if (!deleteDraft) return
    if (deleteDraft.kind === "category") {
      const scope = categoryScope(categories, deleteDraft.id)
      const parent = categories.find(item => item.id === deleteDraft.id)?.parent ?? ""
      if (!commit("category.delete", { id: deleteDraft.id })) return
      if (scope.has(categoryId)) setCategoryId(parent)
    } else {
      if (!commit("material.delete", { id: deleteDraft.id })) return
    }
    setDeleteDraft(null)
    closeMaterial()
    closeCategory()
  }

  const editingCategory = categories.some(item => item.id === categoryDraft?.id)
  const uploadDraft = uploadQueue[0]

  return <section className={`lora-page materials-page ${dragging ? "materials-drop-active" : ""}`} aria-label="素材管理" data-sync-pending={pendingCount} onDragOver={handleDragOver} onDragLeave={handleDragLeave} onDrop={handleDrop}>
    {dragging && <div className="materials-drop-overlay" role="status">松开鼠标导入图片</div>}
    <div className="lora-toolbar materials-toolbar">
      <div className="search-field"><Search size={16} /><Input id="materialSearch" type="search" aria-label="搜索素材" placeholder="搜索素材名称、备注或分类" autoComplete="off" maxLength={200} value={query} onChange={event => setQuery(event.target.value)} /></div>
      {selection ? <>
        <Button id="startMaterialShare" disabled={shareBusy || !ready} onClick={() => { setShareError(""); setSettingsOpen(true) }}>{editingShare ? "保存素材范围" : "开始分享"}</Button>
        <Button id="cancelMaterialShare" variant="outline" disabled={shareBusy} onClick={stopSelection}>取消分享</Button>
        <Button id="shareAllMaterials" variant="outline" disabled={shareBusy} onClick={selectAll}>{selection.all ? "取消全选" : "全部分享"}</Button>
      </> : <>
        <Button id="openMaterialShare" variant="outline" disabled={!ready || shareBusy} onClick={() => void startSelection()}>分享</Button>
        <Button id="manageMaterialShares" variant="outline" disabled={!ready || shareBusy} onClick={() => void openShareManager()}>分享管理</Button>
        <Button id="createMaterialCategory" variant="outline" disabled={!ready} onClick={() => openCreateCategory(categoryId)}><Folder />创建分类</Button>
      </>}
    </div>
    {selection && <div className="share-selection-banner" role="status"><span className="selection-banner-icon"><Layers3 size={20} /></span><span className="selection-banner-main"><strong>{selection.all ? "正在分享整个素材库" : editingShare ? "正在编辑分享范围" : "选择要分享的素材"}</strong><small>{selection.all ? "当前全部选择，包括之后新增的图片。点选单张可将其排除。" : "点击封面选择分类或图片。点击分类名称进入文件夹继续选择。"}{editingShare ? " 原有链接保持不变。" : ""}</small></span><span className="selection-banner-count"><strong>{materials.filter(item => materialSelected(selection,categoriesById,item)).length}</strong><small>张已选</small></span></div>}
    {!selection && !managerOpen && shareError && <p className="materials-summary" role="alert">{shareError}</p>}
    {(storageWarning || syncError || status || pendingCount > 0) && <p className="materials-summary" role="status">{storageWarning || syncError || status || `后台同步 ${pendingCount} 项，可继续操作。`}</p>}
    {syncError && <div className="materials-sync-recovery" role="alert">
      <span>{pendingCount} 项修改暂留在本页，请核对后重试；撤回不会撤销已完成的文件变更。关闭启动器前请完成同步。</span>
      <Button size="sm" variant="outline" disabled={retrying} onClick={() => void sync.retry()}>重试同步</Button>
      <Button size="sm" variant="outline" disabled={retrying} onClick={() => void sync.discard()}>撤回待同步修改</Button>
    </div>}
    <div id="materialFilterPanel" role="region" aria-label="素材列表">
      <nav className="breadcrumbs" aria-label="素材分类层级" hidden={view !== "category" || !categoryId}>
        {categoryId && <Button variant="ghost" onClick={() => changeView("category", currentCategory?.parent || "")}>返回上一级</Button>}
        {currentCategory && <><ChevronRight size={14} /><span>{chain.map(item => item.name).join(" / ")}</span></>}
      </nav>
      {!categoryId && !query.trim() && !selection && <div className="library-heading">
        <h2>素材分类</h2><span>将图片拖到这里，或进入分类后拖入图片</span>
      </div>}
      <div className="materials-grid">
        {!query.trim() && categoryCards.map(category => <article key={category.id} className={`materials-category-card${selection && categorySelected(selection,categoriesById,category.id) ? " share-selected" : ""}`}>
          <button type="button" className="category-cover" aria-label={selection ? `${categorySelected(selection,categoriesById,category.id) ? "取消分享" : "加入分享"}分类：${category.name}` : `进入分类：${category.name}`} onClick={() => selection ? toggleShareFolder(category) : changeView("category", category.id)}>
            {category.cover ? <img src={category.cover} alt={`${category.name}封面`} /> : <Folder size={26} strokeWidth={1.3} />}
            <span className="category-cover-count">{currentCounts.get(category.id) ?? 0} 个素材</span>
          </button>
          <div className="category-meta">
            <button type="button" className="category-name" title={category.name} onClick={() => changeView("category", category.id)}>{category.name}</button>
            {!selection && <div className="materials-category-actions"><Button variant="outline" size="sm" onClick={() => openEditCategory(category)}><Pencil size={13} />编辑</Button></div>}
          </div>
        </article>)}
        {visibleMaterials.map(item => {
          const selected = !!selection && materialSelected(selection, categoriesById, item)
          return <article className={`materials-category-card material-image-card${selected ? " share-selected" : ""}`} key={item.id}>
            <button type="button" className="category-cover library-cover-action"
              aria-label={selection ? `选择素材：${item.name}` : `编辑素材：${item.name}`}
              aria-pressed={selection ? selected : undefined}
              onClick={event => {
                if (selection) {
                  toggleShareItem(item)
                } else {
                  materialEditTrigger.current = event.currentTarget
                  openMaterial(item)
                }
              }}>
              {item.cover ? <img src={item.cover} alt="" /> : <><FileImage size={25} strokeWidth={1.3} /><span>无封面</span></>}
            </button>
            <div className="category-meta">
              <strong className="category-name" title={item.name}>{item.name}</strong>
              {selected && <span className="material-share-mark">已选</span>}
            </div>
          </article>
        })}
      </div>
      {!visibleMaterials.length && !(!query.trim() && categoryCards.length) && (query.trim() || categoryId) && <p className="materials-empty">{query.trim() ? "没有匹配的素材。" : "当前分类暂无素材。"}</p>}
    </div>
    <PresenceDialog open={!!categoryDraft} onOpenChange={open => { if (!open) closeCategory() }} title={editingCategory ? "编辑分类" : "创建分类"} description="分类文件夹使用你设置的名称，可单独设置封面，自动保存在素材库中。">
      {categoryDraft && <form id="materialCategoryForm" onSubmit={saveCategory}>
        <label className="field-label">分类名称<Input id="materialCategoryName" autoFocus required maxLength={80} value={categoryDraft.name} onChange={event => setCategoryDraft({ ...categoryDraft, name: event.target.value })} /></label>
        <div className="materials-cover-row">
          <div className="materials-cover-preview">{categoryDraft.cover ? <img src={categoryDraft.cover} alt="分类封面预览" /> : <><FileImage size={25} strokeWidth={1.3} /><span>无封面</span></>}</div>
          <div className="materials-cover-actions">
            <input ref={categoryCoverInput} id="materialCategoryCoverInput" type="file" accept="image/*" aria-label="选择分类封面" hidden onChange={event => { const file = event.target.files?.[0]; event.target.value = ""; chooseCategoryCover(file) }} />
            <Button id="materialCategoryCoverUpload" variant="outline" type="button" disabled={readingCategoryCover} onClick={() => categoryCoverInput.current?.click()}><ImagePlus />上传或更换封面</Button>
            {categoryDraft.cover && <Button variant="ghost" type="button" disabled={readingCategoryCover} onClick={() => setCategoryDraft({ ...categoryDraft, cover: "" })}>移除封面</Button>}
          </div>
        </div>
        {readingCategoryCover && <p role="status">正在读取分类封面…</p>}
        {storageWarning && <p className="materials-sync-error" role="alert">{storageWarning}</p>}
        <div className="dialog-actions">
          {editingCategory && <Button id="materialCategoryDelete" variant="outline" type="button" onClick={() => { const target = categories.find(item => item.id === categoryDraft.id); if (target) setDeleteDraft({ kind: "category", id: target.id, name: target.name }) }}><Trash2 />删除分类</Button>}
          <Button variant="outline" type="button" onClick={closeCategory}>取消</Button>
          <Button id="materialCategorySave" disabled={readingCategoryCover} type="submit">{editingCategory ? "保存分类" : "创建分类"}</Button>
        </div>
      </form>}
    </PresenceDialog>
    <PresenceDialog open={!!materialDraft} onOpenChange={open => { if (!open) closeMaterial() }} title={materialDraft?.id ? "编辑素材" : "添加素材"} description="名称、提示词和图片将自动同步到素材库对应文件夹。" className="library-editor-dialog" returnFocus={materialEditTrigger}>
      {materialDraft && <form id="materialEditForm" onSubmit={saveMaterial}>
        <div className="library-editor-layout">
          <div className="editor-cover library-editor-preview">{materialDraft.cover ? <img src={materialDraft.cover} alt="素材封面预览" /> : <><FileImage size={25} strokeWidth={1.3} /><span>无封面</span></>}</div>
          <div className="editor-fields">
            <label className="field-label">素材名称<Input id="materialEditName" autoFocus required maxLength={120} value={materialDraft.name} onChange={event => setMaterialDraft({ ...materialDraft, name: event.target.value })} /></label>
            <label className="field-label">分类<select id="materialEditCategory" className="form-select" value={materialDraft.categoryId} onChange={event => setMaterialDraft({ ...materialDraft, categoryId: event.target.value })}>
              <option value="">未分类</option>
              {categories.map(item => <option key={item.id} value={item.id}>{categoryPath(categories, item.id)}</option>)}
            </select></label>
            <label className="field-label">生成提示词/备注<textarea id="materialEditNote" className="form-textarea" rows={5} maxLength={100000} value={materialDraft.note} onChange={event => setMaterialDraft({ ...materialDraft, note: event.target.value })} /></label>
            <div className="materials-cover-actions">
              <input ref={coverInput} id="materialEditCoverInput" type="file" accept="image/*" aria-label="选择素材封面" hidden onChange={event => { const file = event.target.files?.[0]; event.target.value = ""; chooseCover(file) }} />
              <Button id="materialEditCoverUpload" variant="outline" type="button" onClick={() => coverInput.current?.click()}><ImagePlus />替换图片</Button>
            </div>
            {readingCover && <p role="status">正在读取图片…</p>}
            {storageWarning && <p className="materials-sync-error" role="alert">{storageWarning}</p>}
          </div>
        </div>
        <div className="dialog-actions">
          {materialDraft.id && <Button id="materialEditDelete" className="delete-button" variant="outline" type="button" onClick={() => { const target = materials.find(item => item.id === materialDraft.id); if (target) setDeleteDraft({ kind: "material", id: target.id, name: target.name }) }}><Trash2 />删除素材</Button>}
          <Button variant="outline" type="button" onClick={closeMaterial}>取消</Button>
          <Button id="materialEditSave" disabled={readingCover} type="submit">{materialDraft.id ? "保存素材" : "添加素材"}</Button>
        </div>
      </form>}
    </PresenceDialog>
    <PresenceDialog open={!!uploadDraft} onOpenChange={open => { if (!open) setUploadQueue([]) }} title={uploadCount > 1 ? `添加素材（1 / ${uploadCount}）` : "添加素材"} description="原图、名称.txt 和提示词.txt 将自动保存到素材独立文件夹。" className="material-upload-dialog">
      {uploadDraft && <form id="materialUploadForm" onSubmit={saveUpload}>
        <div className="material-upload-layout">
          <div className="material-upload-preview">{uploadDraft.cover ? <img src={uploadDraft.cover} alt={`${uploadDraft.name}预览`} /> : <><FileImage size={25} strokeWidth={1.3} /><span>无预览</span></>}</div>
          <div className="material-upload-fields">
            <p className="materials-summary">保存位置：{categoryPath(categories, uploadDraft.categoryId) || "未分类（素材首页）"}</p>
            <label className="field-label">图片名称<Input id="materialUploadName" autoFocus required maxLength={120} value={uploadDraft.name} onChange={event => setUploadQueue(current => current.map((item, index) => index === 0 ? { ...item, name: event.target.value } : item))} /></label>
            <label className="field-label">生成提示词/备注<textarea id="materialUploadNote" className="form-textarea" rows={5} maxLength={100000} value={uploadDraft.note} onChange={event => setUploadQueue(current => current.map((item, index) => index === 0 ? { ...item, note: event.target.value } : item))} /></label>
          </div>
        </div>
        {storageWarning && <p className="materials-sync-error" role="alert">{storageWarning}</p>}
        <div className="dialog-actions">
          <Button variant="outline" type="button" onClick={() => setUploadQueue([])}>取消全部</Button>
          <Button id="materialUploadSave" type="submit">{uploadCount > 1 ? `保存并下一张（剩余 ${uploadCount - 1}）` : "保存素材"}</Button>
        </div>
      </form>}
    </PresenceDialog>
    <PresenceDialog open={!!deleteDraft} onOpenChange={open => { if (!open) setDeleteDraft(null) }} title="确认删除" className="confirm-dialog">
      <p id="materialConfirmCopy" className="materials-confirm-copy">{deleteDraft?.kind === "category" ? `是否删除分类“${deleteDraft.name}”及其中的全部图片、子分类和文件夹？分类目录内的其他文件也将一起删除，此操作无法撤销。` : `是否删除素材“${deleteDraft?.name}”及其对应文件夹？此操作无法撤销。`}</p>
      {storageWarning && <p className="materials-sync-error" role="alert">{storageWarning}</p>}
      <div className="dialog-actions"><Button variant="outline" onClick={() => setDeleteDraft(null)}>取消</Button><Button id="materialConfirmDelete" className="destructive" onClick={confirmDelete}>确认删除</Button></div>
    </PresenceDialog>
    {settingsOpen && selection && <ShareSettings editing={editingShare != null} defaults={{ ...(shareState?.defaults ?? { selection:emptySelection(),duration:1,unit:"hours",note:"",hasPassword:false }), selection, note:editingShare?.note ?? shareState?.defaults.note ?? "" }} busy={shareBusy} error={shareError} close={() => setSettingsOpen(false)} save={settings => void saveShareSettings(settings)} />}
    {managerOpen && <ShareManager state={shareState} library={library} busy={shareBusy} error={shareError} close={() => setManagerOpen(false)} edit={share => void beginEditShare(share)} run={(action,body) => void runShare(action,body)} />}
  </section>
}


