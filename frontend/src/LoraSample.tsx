import { useEffect, useRef, useState, type ChangeEvent, type FormEvent } from "react"
import { AnimatePresence, LayoutGroup, motion, useReducedMotion } from "motion/react"
import {
  AlertCircle,
  Check,
  ChevronLeft,
  ChevronRight,
  FileImage,
  FolderPlus,
  ImagePlus,
  LoaderCircle,
  Pencil,
  Search,
  Trash2,
} from "lucide-react"
import { Button } from "./components/ui/button"
import { Input } from "./components/ui/input"
import { PresenceDialog, selectionSpring } from "./components/motion"
import {
  initialCategories,
  initialRecords,
  prepareCover,
  readSample,
  sampleDelay,
  scenario,
  writeSample,
  type LoraRecord,
} from "./sample"

type Draft = { baseRevision: number; values: LoraRecord; needsReview: boolean }
const filters = ["全部 LoRA", "未分类 LoRA", "全部分类"]

export function LoraSample({ notify }: { notify: (message: string) => void }) {
  const reduced = useReducedMotion()
  const [records, setRecords] = useState<LoraRecord[]>(() =>
    readSample("records", scenario === "empty" ? [] : initialRecords),
  )
  const [categories, setCategories] = useState(() => readSample("categories", initialCategories))
  const [filter, setFilter] = useState(0)
  const [category, setCategory] = useState("")
  const [query, setQuery] = useState("")
  const [draft, setDraft] = useState<Draft | null>(null)
  const [open, setOpen] = useState(false)
  const [busy, setBusy] = useState(false)
  const [coverBusy, setCoverBusy] = useState(false)
  const [message, setMessage] = useState("")
  const [important, setImportant] = useState(false)
  const [latest, setLatest] = useState<LoraRecord | null>(null)
  const [relink, setRelink] = useState(false)
  const [relinkQuery, setRelinkQuery] = useState("")
  const [deleting, setDeleting] = useState(false)
  const [categoryOpen, setCategoryOpen] = useState(false)
  const [categoryName, setCategoryName] = useState(() => readSample("category-draft", ""))
  const [categoryError, setCategoryError] = useState("")
  const [categoryCover, setCategoryCover] = useState<string | null>(() =>
    readSample("category-cover-draft", null),
  )
  const [categoryCoverBusy, setCategoryCoverBusy] = useState(false)
  const trigger = useRef<HTMLElement | null>(null)
  const deleteTrigger = useRef<HTMLElement | null>(null)
  const upload = useRef<HTMLInputElement>(null)
  const categoryUpload = useRef<HTMLInputElement>(null)
  const requestGeneration = useRef(0)
  const conflictShown = useRef(false)
  useEffect(
    () => () => {
      requestGeneration.current++
    },
    [],
  )

  function storeDraft(next: Draft) {
    setDraft(next)
    const stored = writeSample(`draft:${next.values.id}`, next)
    if (!stored) {
      setImportant(true)
      setMessage("本机草稿存储不可用，请保持此窗口打开以保留编辑内容。")
    }
    return stored
  }
  function edit(record: LoraRecord, element: HTMLElement) {
    trigger.current = element
    const saved = readSample<Draft | null>(`draft:${record.id}`, null)
    const next = saved ?? {
      baseRevision: record.revision,
      values: structuredClone(record),
      needsReview: false,
    }
    next.needsReview ||= next.baseRevision !== record.revision
    setDraft(next)
    setLatest(null)
    setRelink(false)
    setImportant(next.needsReview || scenario === "readonly")
    setMessage(
      scenario === "readonly"
        ? "离线只读：需升级共享服务。可查看与保留草稿，暂不能保存。"
        : next.needsReview
          ? "草稿与最新资料存在差异，请读取最新资料后复核。"
          : saved
            ? "已恢复本机草稿；尚未写入资料库。"
            : "修改自动保留为本机草稿；点击保存后写入资料库。",
    )
    setOpen(true)
  }
  function update(values: Partial<LoraRecord>) {
    if (draft && !busy && !coverBusy)
      storeDraft({ ...draft, values: { ...draft.values, ...values } })
  }
  function close(next: boolean) {
    if (busy || coverBusy) return
    setOpen(next)
    if (!next) requestGeneration.current++
  }
  async function save(event: FormEvent) {
    event.preventDefault()
    if (!draft || busy || draft.needsReview || scenario === "readonly") return
    if (!draft.values.name.trim()) {
      setImportant(true)
      setMessage("请填写显示名称。")
      return
    }
    setBusy(true)
    setMessage("同步中：正在提交资料…")
    const generation = ++requestGeneration.current
    await sampleDelay()
    if (generation !== requestGeneration.current) return
    setBusy(false)
    if ((scenario === "conflict" && !conflictShown.current) || scenario === "unknown") {
      conflictShown.current = true
      storeDraft({ ...draft, needsReview: true })
      setImportant(true)
      setMessage(
        scenario === "unknown"
          ? "写入结果未确认；草稿已保留，请读取最新资料后复核。"
          : "资料已被其他窗口修改。草稿已保留，请读取最新资料并人工复核。",
      )
      return
    }
    if (scenario === "error") {
      setImportant(true)
      setMessage("保存失败：连接中断。编辑内容已保留，可重试连接。")
      return
    }
    const saved = {
      ...draft.values,
      name: draft.values.name.trim(),
      revision: draft.baseRevision + 1,
    }
    const next = records.map((record) => (record.id === saved.id ? saved : record))
    if (!writeSample("records", next)) {
      setImportant(true)
      setMessage("样板数据保存失败，草稿保持在当前窗口。")
      return
    }
    setRecords(next)
    writeSample(`draft:${saved.id}`, null)
    setOpen(false)
    notify("已保存演示资料")
  }
  function readLatest() {
    if (!draft) return
    const record = records.find((item) => item.id === draft.values.id)
    if (record) {
      setLatest({
        ...record,
        revision: Math.max(record.revision, draft.baseRevision + (draft.needsReview ? 1 : 0)),
      })
      setMessage("已读取最新资料，当前草稿保持不变。请核对后继续。")
    }
  }
  async function chooseCover(event: ChangeEvent<HTMLInputElement>) {
    const file = event.target.files?.[0]
    event.target.value = ""
    if (!file || !draft) return
    const generation = ++requestGeneration.current
    setCoverBusy(true)
    try {
      const cover = await prepareCover(file)
      if (generation === requestGeneration.current)
        storeDraft({ ...draft, values: { ...draft.values, cover } })
    } catch (error) {
      if (generation === requestGeneration.current) {
        setImportant(true)
        setMessage(error instanceof Error ? error.message : "封面读取失败，请更换图片。")
      }
    } finally {
      if (generation === requestGeneration.current) setCoverBusy(false)
    }
  }
  async function chooseCategoryCover(event: ChangeEvent<HTMLInputElement>) {
    const file = event.target.files?.[0]
    event.target.value = ""
    if (!file) return
    setCategoryCoverBusy(true)
    try {
      const cover = await prepareCover(file)
      setCategoryCover(cover)
      if (!writeSample("category-cover-draft", cover))
        setCategoryError("本机草稿存储不可用，请保留当前窗口。")
    } catch (error) {
      setCategoryError(error instanceof Error ? error.message : "封面读取失败，请更换图片。")
    } finally {
      setCategoryCoverBusy(false)
    }
  }
  const visible = records
    .filter(
      (record) =>
        record.name.toLowerCase().includes(query.toLowerCase()) ||
        record.file.toLowerCase().includes(query.toLowerCase()),
    )
    .filter((record) => filter !== 1 || record.categories.length === 0)
    .filter((record) => !category || record.categories.includes(category))
  const disabled = busy || coverBusy

  return (
    <section className="lora-page" aria-label="LoRA管理器">
      <div className="lora-toolbar">
        <div className="search-field">
          <Search size={16} />
          <Input
            type="search"
            aria-label="搜索 LoRA"
            placeholder="搜索 LoRA"
            maxLength={200}
            value={query}
            onChange={(event) => setQuery(event.target.value)}
          />
        </div>
        <Button
          variant="outline"
          disabled={scenario === "readonly"}
          onClick={(event) => {
            trigger.current = event.currentTarget
            setCategoryOpen(true)
          }}
        >
          <FolderPlus />
          创建分类
        </Button>
      </div>
      <LayoutGroup id="lora-filters">
        <div
          className="filter-tabs"
          role="tablist"
          aria-label="LoRA 分类"
          onKeyDown={(event) => {
            const direction = { ArrowRight: 1, ArrowLeft: -1, Home: -filter, End: 2 - filter }[
              event.key
            ]
            if (direction === undefined) return
            event.preventDefault()
            const next = (filter + direction + 3) % 3
            setFilter(next)
            setCategory("")
            event.currentTarget.querySelectorAll<HTMLButtonElement>("button")[next].focus()
          }}
        >
          {filters.map((name, index) => (
            <button
              key={name}
              role="tab"
              aria-selected={filter === index}
              tabIndex={filter === index ? 0 : -1}
              className={`filter-tab ${filter === index ? "selected" : ""}`}
              onClick={() => {
                setFilter(index)
                setCategory("")
              }}
            >
              {filter === index && (
                <motion.span
                  className="filter-selection"
                  layoutId="selection"
                  transition={reduced ? { duration: 0 } : selectionSpring}
                />
              )}
              <span>{name}</span>
            </button>
          ))}
        </div>
      </LayoutGroup>
      {category && (
        <div className="breadcrumbs">
          <Button variant="ghost" onClick={() => setCategory("")}>
            全部分类
          </Button>
          <ChevronRight size={14} />
          {categories.find((item) => item.id === category)?.name}
        </div>
      )}
      <div className="lora-grid">
        {filter === 2 && !category
          ? categories.map((item) => (
              <article key={item.id} className="category-card">
                <button
                  className="category-cover"
                  onClick={() => setCategory(item.id)}
                  aria-label={`打开${item.name}分类`}
                >
                  {item.cover ? (
                    <img src={item.cover} alt={`${item.name}分类封面`} />
                  ) : (
                    <>
                      <FileImage size={28} />
                      <span>无封面</span>
                    </>
                  )}
                </button>
                <button className="category-name" onClick={() => setCategory(item.id)}>
                  {item.name}
                </button>
              </article>
            ))
          : visible.map((record) => (
              <article className="lora-card" key={record.id}>
                <div className="card-cover">
                  {record.cover ? (
                    <img src={record.cover} alt={`${record.name}封面`} />
                  ) : (
                    <>
                      <FileImage size={25} strokeWidth={1.3} />
                      <span>无封面</span>
                    </>
                  )}
                </div>
                <div className="card-copy">
                  <strong title={record.name}>{record.name}</strong>
                  <small>{record.file}</small>
                  <Button variant="outline" onClick={(event) => edit(record, event.currentTarget)}>
                    <Pencil size={13} />
                    编辑资料
                  </Button>
                </div>
              </article>
            ))}
      </div>
      {(filter !== 2 || category) && visible.length === 0 && (
        <div className="lora-empty">{query ? "没有匹配的 LoRA。" : "当前分类暂无 LoRA。"}</div>
      )}
      <div className="lora-pagination">
        <Button variant="outline" disabled>
          <ChevronLeft />
          上一页
        </Button>
        <span>
          共 {filter === 2 && !category ? categories.length : visible.length} 个
          {filter === 2 && !category ? "分类" : " LoRA"} · 第 1 页
        </span>
        <Button variant="outline" disabled>
          下一页
          <ChevronRight />
        </Button>
      </div>

      <PresenceDialog
        open={open}
        onOpenChange={close}
        title="编辑 LoRA 资料"
        busy={disabled}
        returnFocus={trigger}
      >
        {draft && (
          <form onSubmit={save}>
            <fieldset disabled={disabled} className="editor-fields">
              <label className="field-label">
                本地权重文件
                <Input className="path-input" readOnly value={draft.values.file} />
              </label>
              <label className="field-label">
                显示名称
                <Input
                  required
                  maxLength={256}
                  autoFocus
                  value={draft.values.name}
                  onChange={(event) => update({ name: event.target.value })}
                />
              </label>
              <label className="field-label">
                触发词
                <textarea
                  rows={3}
                  maxLength={32000}
                  value={draft.values.trigger}
                  onChange={(event) => update({ trigger: event.target.value })}
                />
              </label>
              <label className="field-label">
                备注
                <textarea
                  rows={4}
                  maxLength={32000}
                  value={draft.values.notes}
                  onChange={(event) => update({ notes: event.target.value })}
                />
              </label>
              <fieldset className="category-fieldset">
                <legend>分类（支持多选；不修改时保留原归属）</legend>
                <div className="category-checks">
                  {categories.map((item) => (
                    <label key={item.id}>
                      <input
                        type="checkbox"
                        checked={draft.values.categories.includes(item.id)}
                        onChange={(event) =>
                          update({
                            categories: event.target.checked
                              ? [...draft.values.categories, item.id]
                              : draft.values.categories.filter((id) => id !== item.id),
                          })
                        }
                      />
                      {item.name}
                    </label>
                  ))}
                </div>
              </fieldset>
              <div className="cover-row">
                <div className="editor-cover">
                  {draft.values.cover ? (
                    <img src={draft.values.cover} alt="LoRA 封面预览" />
                  ) : (
                    <>
                      <FileImage size={22} />
                      <span>无封面</span>
                    </>
                  )}
                </div>
                <div className="cover-actions">
                  <input
                    ref={upload}
                    type="file"
                    accept="image/*"
                    aria-label="选择 LoRA 封面"
                    hidden
                    onChange={chooseCover}
                  />
                  <Button variant="outline" type="button" onClick={() => upload.current?.click()}>
                    {coverBusy ? <LoaderCircle className="spinner" /> : <ImagePlus />}上传或更换封面
                  </Button>
                  <Button variant="ghost" type="button" onClick={() => update({ cover: null })}>
                    移除封面
                  </Button>
                </div>
              </div>
            </fieldset>
            <div className={`editor-status ${important ? "important" : ""}`} role="status">
              {important ? <AlertCircle size={15} /> : <Check size={15} />}
              <span>{message}</span>
            </div>
            <div className="editor-tools">
              <Button variant="outline" type="button" disabled={disabled} onClick={readLatest}>
                读取最新，保留草稿
              </Button>
              <Button
                variant="outline"
                type="button"
                disabled={disabled}
                onClick={() => {
                  setImportant(false)
                  setMessage("连接已恢复，草稿内容保持不变。")
                }}
              >
                重试连接
              </Button>
              <Button
                variant="ghost"
                type="button"
                disabled={disabled}
                onClick={() => setRelink(!relink)}
              >
                人工重新关联当前记录
              </Button>
            </div>
            <AnimatePresence initial={false}>
              {latest && (
                <motion.section
                  className="latest-panel"
                  initial={{ opacity: 0 }}
                  animate={{ opacity: 1 }}
                  exit={{ opacity: 0 }}
                  transition={{ duration: reduced ? 0 : 0.14 }}
                >
                  <h3>最新 LoRA 资料</h3>
                  <p>{latest.name}</p>
                  <code>{latest.file}</code>
                  <p>
                    修订 {latest.revision} · {latest.trigger}
                  </p>
                  <Button
                    variant="outline"
                    type="button"
                    disabled={disabled}
                    onClick={() => {
                      const stored = storeDraft({
                        ...draft,
                        baseRevision: latest.revision,
                        needsReview: false,
                      })
                      setLatest(null)
                      if (!stored) return
                      setImportant(false)
                      setMessage("已复核最新资料，保留草稿。可以继续保存。")
                    }}
                  >
                    已复核最新资料，保留草稿
                  </Button>
                </motion.section>
              )}
            </AnimatePresence>
            {relink && (
              <section className="latest-panel">
                <h3>人工查找当前记录</h3>
                <Input
                  aria-label="搜索当前记录"
                  type="search"
                  value={relinkQuery}
                  onChange={(event) => setRelinkQuery(event.target.value)}
                />
                {records
                  .filter(
                    (item) => item.name.includes(relinkQuery) || item.file.includes(relinkQuery),
                  )
                  .map((item) => (
                    <Button
                      key={item.id}
                      variant="outline"
                      type="button"
                      onClick={() => {
                        const stored = storeDraft({
                          ...draft,
                          baseRevision: item.revision,
                          values: { ...draft.values, id: item.id, file: item.file },
                          needsReview: true,
                        })
                        if (!stored) return
                        if (draft.values.id !== item.id)
                          writeSample(`draft:${draft.values.id}`, null)
                        setRelink(false)
                        setImportant(true)
                        setMessage("已重新关联，请读取最新资料并复核。")
                      }}
                    >
                      {item.name} · {item.file}
                    </Button>
                  ))}
                <Button type="button" variant="ghost" onClick={() => setRelink(false)}>
                  取消重新关联
                </Button>
              </section>
            )}
            <footer className="dialog-actions">
              <Button
                className="delete-button"
                variant="outline"
                type="button"
                disabled={disabled || draft.needsReview || scenario === "readonly"}
                onClick={(event) => {
                  deleteTrigger.current = event.currentTarget
                  setDeleting(true)
                }}
              >
                <Trash2 />
                删除 LoRA
              </Button>
              <Button
                variant="ghost"
                type="button"
                disabled={disabled}
                onClick={() => {
                  if (!writeSample(`draft:${draft.values.id}`, null)) {
                    setImportant(true)
                    setMessage("无法清除本机草稿，编辑内容已保留。")
                    return
                  }
                  setOpen(false)
                }}
              >
                丢弃此草稿
              </Button>
              <Button
                variant="outline"
                type="button"
                disabled={disabled}
                onClick={() => close(false)}
              >
                关闭并保留草稿
              </Button>
              <Button
                type="submit"
                disabled={disabled || draft.needsReview || scenario === "readonly"}
              >
                {busy ? <LoaderCircle className="spinner" /> : <Check />}{" "}
                {busy ? "保存中…" : "保存资料"}
              </Button>
            </footer>
          </form>
        )}
      </PresenceDialog>
      <PresenceDialog
        open={deleting}
        onOpenChange={setDeleting}
        title="是否删除 LoRA"
        description={draft ? `将删除 ${draft.values.file}。` : "删除所选 LoRA"}
        className="confirm-dialog"
        returnFocus={deleteTrigger}
      >
        <div className="dialog-actions">
          <Button variant="outline" onClick={() => setDeleting(false)}>
            取消
          </Button>
          <Button
            className="destructive"
            onClick={() => {
              const next = records.filter((record) => record.id !== draft?.values.id)
              if (!writeSample("records", next)) {
                notify("样板数据存储失败，记录已保留")
                return
              }
              setRecords(next)
              writeSample(`draft:${draft?.values.id}`, null)
              setDeleting(false)
              setOpen(false)
              notify("已删除演示记录")
            }}
          >
            确认删除
          </Button>
        </div>
      </PresenceDialog>
      <PresenceDialog
        open={categoryOpen}
        onOpenChange={setCategoryOpen}
        title="创建分类"
        description="填写名称后直接创建分类。"
        className="category-dialog"
        returnFocus={trigger}
        busy={categoryCoverBusy}
      >
        <form
          onSubmit={(event) => {
            event.preventDefault()
            if (categoryCoverBusy || scenario === "readonly") return
            if (!categoryName.trim()) {
              setCategoryError("请填写显示名称。")
              return
            }
            const next = [
              ...categories,
              { id: crypto.randomUUID(), name: categoryName.trim(), cover: categoryCover },
            ]
            if (!writeSample("categories", next)) {
              setCategoryError("存储不可用，请保留当前草稿。")
              return
            }
            setCategories(next)
            setCategoryName("")
            setCategoryCover(null)
            writeSample("category-draft", null)
            writeSample("category-cover-draft", null)
            setCategoryOpen(false)
            notify("已创建演示分类")
          }}
        >
          <div className="cover-row category-cover-row">
            <div className="editor-cover">
              {categoryCover ? (
                <img src={categoryCover} alt="分类封面预览" />
              ) : (
                <>
                  <FileImage size={22} />
                  <span>无封面</span>
                </>
              )}
            </div>
            <div className="cover-actions">
              <input
                ref={categoryUpload}
                type="file"
                accept="image/*"
                aria-label="选择分类封面"
                hidden
                onChange={chooseCategoryCover}
              />
              <Button
                variant="outline"
                type="button"
                disabled={categoryCoverBusy}
                onClick={() => categoryUpload.current?.click()}
              >
                <ImagePlus />
                上传或更换封面
              </Button>
              <Button
                variant="ghost"
                type="button"
                disabled={categoryCoverBusy}
                onClick={() => {
                  setCategoryCover(null)
                  writeSample("category-cover-draft", null)
                }}
              >
                移除封面
              </Button>
            </div>
          </div>
          <label className="field-label">
            显示名称
            <Input
              autoFocus
              required
              maxLength={128}
              disabled={categoryCoverBusy}
              value={categoryName}
              onChange={(event) => {
                setCategoryName(event.target.value)
                writeSample("category-draft", event.target.value)
              }}
            />
          </label>
          {categoryError && (
            <p role="alert" className="field-error">
              {categoryError}
            </p>
          )}
          <div className="dialog-actions">
            <Button
              variant="outline"
              type="button"
              disabled={categoryCoverBusy}
              onClick={() => setCategoryOpen(false)}
            >
              取消
            </Button>
            <Button type="submit" disabled={categoryCoverBusy || scenario === "readonly"}>
              保存分类
            </Button>
          </div>
        </form>
      </PresenceDialog>
    </section>
  )
}
