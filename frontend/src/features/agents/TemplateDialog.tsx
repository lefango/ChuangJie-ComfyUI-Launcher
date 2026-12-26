import { useEffect, useMemo, useState } from "react"
import { Check, LayoutTemplate, Plus, RotateCcw, Trash2 } from "lucide-react"
import { PresenceDialog } from "../../components/motion"
import { Button } from "../../components/ui/button"
import { Input } from "../../components/ui/input"
import { EmptyLibrary, LibraryTools } from "./LibraryTools"
import {
  promptTemplateCategoryMaxLength,
  promptTemplateLimit,
  promptTemplateMaxLength,
  promptTemplateNameMaxLength,
  type PromptTemplate,
} from "./template-storage"

type TemplateDialogProps = {
  open: boolean
  onOpenChange: (value: boolean) => void
  templates: PromptTemplate[]
  selectedTemplateId: string
  onSave: (templates: PromptTemplate[]) => boolean
  onSelect: (template: PromptTemplate | null) => void
}

export function TemplateDialog({ open, onOpenChange, templates, selectedTemplateId, onSave, onSelect }: TemplateDialogProps) {
  const [query, setQuery] = useState("")
  const [tab, setTab] = useState("全部")
  const [activeId, setActiveId] = useState("")
  const [draft, setDraft] = useState<PromptTemplate | null>(null)
  const [error, setError] = useState("")
  const [deleteOpen, setDeleteOpen] = useState(false)
  const [discardOpen, setDiscardOpen] = useState(false)

  useEffect(() => {
    if (!open) {
      setDraft(null)
      setActiveId("")
      setError("")
      setDeleteOpen(false)
      setDiscardOpen(false)
      return
    }
    const initial = templates.find(item => item.id === selectedTemplateId) ?? templates[0] ?? null
    setDraft(initial ? { ...initial } : null)
    setActiveId(initial?.id ?? "")
    setQuery("")
    setTab("全部")
    setError("")
  }, [open])

  const categories = useMemo(() => {
    const values = [...new Set(templates.map(item => item.category).filter(Boolean))]
    return ["全部", ...values]
  }, [templates])
  const term = query.trim().toLocaleLowerCase()
  const visible = templates.filter(item =>
    (tab === "全部" || item.category === tab) &&
    [item.name, item.category, item.content].join(" ").toLocaleLowerCase().includes(term),
  )
  const saved = templates.find(item => item.id === activeId) ?? null
  const dirty = draft !== null && (!saved || saved.name !== draft.name || saved.category !== draft.category || saved.content !== draft.content)
  const canUse = !!draft && templates.some(item => item.id === draft.id) && !dirty

  useEffect(() => {
    if (!categories.includes(tab)) setTab("全部")
  }, [categories, tab])

  function selectForEditing(template: PromptTemplate) {
    if (dirty) return
    setActiveId(template.id)
    setDraft({ ...template })
    setError("")
  }

  function createTemplate() {
    if (dirty || templates.length >= promptTemplateLimit) return
    const template: PromptTemplate = { id: crypto.randomUUID(), name: "", category: "未分类", content: "" }
    setActiveId(template.id)
    setDraft(template)
    setQuery("")
    setTab("全部")
    setError("")
  }

  function updateDraft<K extends keyof PromptTemplate>(field: K, value: PromptTemplate[K]) {
    setDraft(current => current ? { ...current, [field]: value } : current)
    setError("")
  }

  function saveTemplate() {
    if (!draft) return false
    const name = draft.name.trim()
    const category = draft.category.trim() || "未分类"
    const content = draft.content.trim()
    if (!name) { setError("请填写模板名称。"); return false }
    if (!content) { setError("请填写模板内容。"); return false }
    if (name.length > promptTemplateNameMaxLength || category.length > promptTemplateCategoryMaxLength || content.length > promptTemplateMaxLength) {
      setError("模板名称、分类或内容超过了允许的长度。")
      return false
    }
    if (!saved && templates.length >= promptTemplateLimit) {
      setError("最多保存 " + promptTemplateLimit + " 个模板。")
      return false
    }
    const normalized = { ...draft, name, category, content }
    const next = saved
      ? templates.map(item => item.id === normalized.id ? normalized : item)
      : [...templates, normalized]
    if (!onSave(next)) {
      setError("模板未能保存到本机，请检查浏览器存储空间后重试。")
      return false
    }
    setDraft(normalized)
    setError("")
    return true
  }

  function discardChanges() {
    if (saved) {
      setDraft({ ...saved })
    } else {
      setDraft(null)
      setActiveId("")
    }
    setError("")
  }

  function useTemplate() {
    if (!canUse || !draft) {
      if (dirty) setError("请先保存或撤销未保存的修改。")
      return
    }
    onSelect(draft)
    onOpenChange(false)
  }

  function deleteTemplate() {
    if (!saved) return
    const next = templates.filter(item => item.id !== saved.id)
    if (!onSave(next)) {
      setError("模板未能删除，请检查浏览器存储空间后重试。")
      setDeleteOpen(false)
      return
    }
    if (selectedTemplateId === saved.id) onSelect(null)
    const nextTemplate = next[0] ?? null
    setActiveId(nextTemplate?.id ?? "")
    setDraft(nextTemplate ? { ...nextTemplate } : null)
    setError("")
    setDeleteOpen(false)
  }

  function requestClose(value: boolean) {
    if (value) {
      onOpenChange(true)
      return
    }
    if (dirty) {
      setDiscardOpen(true)
      return
    }
    onOpenChange(false)
  }

  return <>
    <PresenceDialog open={open} onOpenChange={requestClose} title="提示词模板" className="agent-library template-dialog">
      <div className="template-tools">
        <LibraryTools label="搜索模板" placeholder="搜索模板或关键词" tabs={categories}
          query={query} search={setQuery} value={tab} select={setTab} />
        <Button size="sm" variant="outline" disabled={dirty || templates.length >= promptTemplateLimit} onClick={createTemplate}>
          <Plus size={15} />新建模板
        </Button>
      </div>
      <div className="template-workspace">
        <div className="template-list" role="group" aria-label="模板列表" key={tab + term}>
          {visible.map(item => <button key={item.id} type="button" aria-pressed={item.id === activeId}
            aria-label={"编辑模板：" + item.name} disabled={dirty} onClick={() => selectForEditing(item)}>
            <span className="template-mark" aria-hidden="true">{item.name.slice(0, 1)}</span>
            <span><strong>{item.name}</strong><small>{item.category}{item.id === selectedTemplateId ? " · 当前使用" : ""}</small></span>
            {item.id === activeId && <Check size={16} />}
          </button>)}
          {!visible.length && <div className="template-list-empty">
            {templates.length ? <EmptyLibrary message="没有匹配的模板" reset={() => { setQuery(""); setTab("全部") }} />
              : <><LayoutTemplate size={27} strokeWidth={1.5} /><p>还没有提示词模板</p><span>新建并保存自己的模板后，可在对话中选择使用。</span></>}
          </div>}
        </div>
        {draft ? <div className="template-detail">
          <div className="template-art template-art-empty">
            <LayoutTemplate size={27} strokeWidth={1.4} />
            <span>{draft.category.trim() || "我的模板"}</span>
            <h3>{draft.name.trim() || "未命名模板"}</h3>
          </div>
          <div className="template-editor-fields">
            <label>
              <span>模板名称</span>
              <Input aria-label="模板名称" maxLength={promptTemplateNameMaxLength} value={draft.name}
                onChange={event => updateDraft("name", event.target.value)} placeholder="例如：电影感人像" />
            </label>
            <label>
              <span>分类</span>
              <Input aria-label="模板分类" maxLength={promptTemplateCategoryMaxLength} value={draft.category}
                onChange={event => updateDraft("category", event.target.value)} placeholder="未分类" />
            </label>
          </div>
          <div className="template-label">
            <label htmlFor="agentTemplateText"><LayoutTemplate size={15} />模板内容</label>
            {saved && <Button type="button" variant="ghost" size="sm" disabled={!dirty} onClick={discardChanges}><RotateCcw size={14} />撤销修改</Button>}
          </div>
          <textarea id="agentTemplateText" aria-label="模板内容" maxLength={promptTemplateMaxLength}
            value={draft.content} onChange={event => updateDraft("content", event.target.value)}
            placeholder="写下选择此模板后要发送给智能体的指令。" />
          <footer>
            <span className={error ? "template-error" : undefined} role={error ? "alert" : undefined}>
              {error || (dirty ? "修改尚未保存" : draft.content.length + "/" + promptTemplateMaxLength)}
            </span>
            <div className="template-actions">
              {saved && <Button type="button" variant="ghost" size="sm" className="template-delete" onClick={() => setDeleteOpen(true)}>
                <Trash2 size={14} />删除
              </Button>}
              {dirty && <Button type="button" variant="outline" size="sm" onClick={discardChanges}>撤销</Button>}
              {dirty && <Button type="button" variant="outline" size="sm" onClick={saveTemplate}>保存模板</Button>}
              <Button id="applyAgentTemplate" type="button" disabled={!canUse} onClick={useTemplate}>使用模板</Button>
            </div>
          </footer>
        </div> : <div className="template-detail template-detail-empty">
          <LayoutTemplate size={30} strokeWidth={1.4} />
          <h3>创建自己的提示词模板</h3>
          <p>模板会在对话发送时作为独立提示词注入，不会插入到输入框正文。</p>
          <Button onClick={createTemplate} disabled={templates.length >= promptTemplateLimit}><Plus size={15} />新建模板</Button>
        </div>}
      </div>
    </PresenceDialog>
    <PresenceDialog open={deleteOpen} onOpenChange={setDeleteOpen} title="删除模板"
      description={saved ? "是否删除“" + saved.name + "”？" : undefined} className="confirm-dialog">
      <div className="dialog-actions">
        <Button variant="outline" type="button" onClick={() => setDeleteOpen(false)}>取消</Button>
        <Button className="destructive" type="button" onClick={deleteTemplate}>删除</Button>
      </div>
    </PresenceDialog>
    <PresenceDialog open={discardOpen} onOpenChange={setDiscardOpen} title="未保存的修改"
      description="关闭后将放弃当前模板的未保存修改。" className="confirm-dialog">
      <div className="dialog-actions">
        <Button variant="outline" type="button" onClick={() => setDiscardOpen(false)}>继续编辑</Button>
        <Button className="destructive" type="button" onClick={() => { setDiscardOpen(false); onOpenChange(false) }}>放弃修改</Button>
      </div>
    </PresenceDialog>
  </>
}

