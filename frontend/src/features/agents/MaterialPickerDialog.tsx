import { useEffect, useMemo, useState } from "react"
import { motion } from "motion/react"
import { ArrowLeft, Check, ChevronRight, FileImage, Folder, Images, X } from "lucide-react"
import { Button } from "../../components/ui/button"
import { PresenceDialog } from "../../components/motion"
import { useReducedMotion } from "../../components/useMotionPreference"
import { categoryChain, categoryPath } from "../materials/categoryPath"
import { categoryScope } from "../materials/sync"
import { requestMaterials, type MaterialItem, type MaterialLibrary } from "../materials/storage"
import { EmptyLibrary, LibraryTools } from "./LibraryTools"

export function MaterialPickerDialog({ open, selected, onOpenChange, onConfirm }: {
  open: boolean
  selected: MaterialItem[]
  onOpenChange: (open: boolean) => void
  onConfirm: (items: MaterialItem[]) => void
}) {
  const [library, setLibrary] = useState<MaterialLibrary | null>(null)
  const [error, setError] = useState("")
  const [loading, setLoading] = useState(false)
  const [query, setQuery] = useState("")
  const [view, setView] = useState("分类浏览")
  const [categoryId, setCategoryId] = useState("")
  const [chosen, setChosen] = useState<MaterialItem[]>(selected)
  const reduced = useReducedMotion()
  const { categories, materials } = library ?? { categories: [], materials: [] }
  const chain = categoryChain(categories, categoryId)
  const term = query.trim().toLowerCase()
  const folders = view === "分类浏览" && !term
  const atRoot = folders && !categoryId
  const categoryCards = useMemo(() => categories
    .filter(category => category.parent === categoryId)
    .sort((a,b) => a.name.localeCompare(b.name))
    .map(category => {
      const scope = categoryScope(categories, category.id)
      const items = materials.filter(item => scope.has(item.categoryId))
      return { ...category, count: items.length, cover: category.cover || items.find(item => item.cover)?.cover }
    }), [categories, materials, categoryId])
  const visibleMaterials = useMemo(() => {
    if (view === "已选图片") return chosen
    if (folders) return materials.filter(item => item.categoryId === categoryId).sort((a,b) => a.name.localeCompare(b.name))
    return [...materials].sort((a,b) => b.updatedAt.localeCompare(a.updatedAt))
  }, [view, folders, chosen, materials, categoryId])
  const recent = atRoot && !visibleMaterials.length && categoryCards.length > 0
  const items = useMemo(() => {
    if (recent) return [...materials].sort((a,b) => b.updatedAt.localeCompare(a.updatedAt)).slice(0, 6)
    if (!term) return visibleMaterials
    return visibleMaterials.filter(item => [item.name, item.note, categoryPath(categories, item.categoryId)].join(" ").toLowerCase().includes(term))
  }, [materials, categories, recent, visibleMaterials, term])
  const order = useMemo(() => new Map(chosen.map((item, index) => [item.id, index + 1])), [chosen])

  useEffect(() => {
    if (!open) return
    let active = true
    setChosen(selected)
    setQuery("")
    setView("分类浏览")
    setCategoryId("")
    setLoading(true)
    setError("")
    requestMaterials("library").then(result => {
      if (active) setLibrary(result.library)
    }).catch(err => {
      if (active) setError(err instanceof Error ? err.message : "素材库读取失败，请重新打开启动器。")
    }).finally(() => {
      if (active) setLoading(false)
    })
    return () => { active = false }
  }, [open, selected])

  function toggle(item: MaterialItem) {
    setChosen(current => current.some(entry => entry.id === item.id)
      ? current.filter(entry => entry.id !== item.id)
      : [...current, item])
  }

  function selectView(tab: string) {
    setQuery("")
    setView(tab)
    if (tab === "分类浏览") setCategoryId("")
  }

  function confirm() {
    onConfirm(chosen)
    onOpenChange(false)
  }

  return <PresenceDialog open={open} onOpenChange={onOpenChange} title="选择素材" className="agent-library material-picker-dialog">
    <LibraryTools label="搜索素材" placeholder="搜索名称、备注或分类" tabs={["分类浏览", "全部图片", "已选图片"]}
      query={query} search={setQuery} value={view} select={selectView} />
    <div key={view + categoryId + term} className="material-picker-scroll" role="region" aria-label="素材选择列表">
      {error || loading ? <p role="status">{error || "正在读取素材库…"}</p> : <>
        {folders && categoryId && <nav className="picker-path" aria-label="素材分类层级">
          <button type="button" aria-label="返回上一级" onClick={() => setCategoryId(chain.at(-1)?.parent ?? "")}><ArrowLeft size={16} />返回</button>
          {chain.map(category => <button key={category.id} type="button" onClick={() => setCategoryId(category.id)}>
            <ChevronRight size={14} />{category.name}
          </button>)}
        </nav>}
        {folders && !!categoryCards.length && <div className="album-grid">
          {categoryCards.map(category => <button key={category.id} type="button" className="picker-album"
            aria-label={"进入分类：" + category.name} onClick={() => setCategoryId(category.id)}>
            {category.cover && <img src={category.cover} alt="" loading="lazy" />}
            <span className="album-label"><Folder size={18} /><strong className="category-name">{category.name}</strong><small>{category.count} 张</small><ChevronRight size={17} /></span>
          </button>)}
        </div>}
        {atRoot && items.length > 0 && <div className="album-heading">
          <h3>{recent ? "最近添加" : "未分类"}</h3>
          <button type="button" onClick={() => selectView("全部图片")}>查看全部<ChevronRight size={14} /></button>
        </div>}
        {term && items.length > 0 && <p className="picker-results" role="status">找到 {items.length} 张图片</p>}
        <div className={"picker-photos" + (atRoot ? " compact" : "")}>
          {items.map(item => {
            const position = order.get(item.id)
            const active = !!position
            const path = categoryPath(categories, item.categoryId) || "未分类"
            return <motion.button type="button" key={item.id} className="material-picker-card" initial={false}
              title={[item.name, path, item.note].filter(Boolean).join(" · ")} aria-pressed={active}
              aria-label={"选择素材：" + item.name} onClick={() => toggle(item)}
              animate={{ y: active && !reduced ? -4 : 0 }} transition={reduced ? { duration: 0 } : { type: "spring", stiffness: 500, damping: 30 }}>
              <span className="picker-photo">
                {item.cover ? <img src={item.cover} alt="" loading="lazy" /> : <FileImage size={26} />}
                <span className="picker-order">{position}</span>
              </span>
              <strong>{item.name}</strong>
              {!atRoot && <small>{folders ? item.note || path : path}</small>}
            </motion.button>
          })}
        </div>
        {!items.length && !(folders && categoryCards.length) && <EmptyLibrary
          message={term ? "没有匹配的图片" : view === "已选图片" ? "在分类或全部图片中选择素材" : categories.length ? "这个分类里还没有图片" : "请先在素材管理中添加图片"}
          reset={term ? () => setQuery("") : undefined} />}
      </>}
    </div>
    <footer className="picker-tray">
      <span className="material-picker-count" role="status"><Images size={17} />已选 {chosen.length} 个</span>
      {chosen.length ? <div className="tray-thumbs">
        {chosen.map(item => <motion.button type="button" key={item.id} aria-label={"取消选择：" + item.name} title={"移除" + item.name}
          initial={reduced ? false : { y: 6, opacity: 0 }} animate={{ y: 0, opacity: 1 }} onClick={() => toggle(item)}>
          {item.cover ? <img src={item.cover} alt="" /> : <FileImage size={15} />}<X size={14} />
        </motion.button>)}
      </div> : <span className="tray-hint">可跨分类选择多张图片</span>}
      {!!chosen.length && <button type="button" className="tray-reset" onClick={() => setChosen([])}>清空</button>}
      <Button id="materialPickerConfirm" disabled={loading || !!error || (!chosen.length && !selected.length)} onClick={confirm}><Check />确定</Button>
    </footer>
  </PresenceDialog>
}
