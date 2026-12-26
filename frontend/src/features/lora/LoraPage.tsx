import { modelDrop } from '../models/modelDrop'
import { useEffect, useRef, useState, useSyncExternalStore, type FormEvent } from 'react'
import { LayoutGroup, motion } from 'motion/react'
import { AlertCircle, Check, ChevronLeft, ChevronRight, FileImage, FolderPlus, ImagePlus, LoaderCircle, Pencil, RefreshCw, Search, Trash2 } from 'lucide-react'
import type { HostMessage, LauncherState } from '../../bridge/contracts'
import { sendCommand, subscribe } from '../../bridge/client'
import { selectionSpring } from '../../components/motion'
import { useReducedMotion } from '../../components/useMotionPreference'
import { Button } from '../../components/ui/button'
import { Input } from '../../components/ui/input'
import { LoraController, categoryPath, stable } from './controller'
import type { Editor, LibraryRecord, View } from './model'
import { LoraDialog } from './LoraDialog'
import './lora.css'

declare global {
  interface Window {
    launcherLora?: { request: (operation: string, options?: Record<string, unknown>) => Promise<HostMessage>; refresh: (force?: boolean) => Promise<void> }
  }
}

const filters = [
  { value: 'categories', id: 'loraFilterCategories', label: '全部分类' },
  { value: 'uncategorized', id: 'loraFilterUncategorized', label: '未分类 LoRA' },
] as const

export function Cover({ controller, cover, data, scope, refresh, alt, id }: {
  controller: LoraController; cover?: string | null; data?: string | null; scope: string
  refresh: LibraryRecord[]; alt: string; id?: string
}) {
  const [image, setImage] = useState({ key: '', src: '', failed: false })
  const key = `${scope}:${cover || ''}`
  useEffect(() => {
    if (!cover || data) return
    let current = true
    void controller.cover(cover).then(src => { if (current) setImage({ key, src, failed: false }) })
      .catch(() => { if (current) setImage({ key, src: '', failed: true }) })
    return () => { current = false }
  }, [controller, cover, data, key, refresh])
  const src = data ? `data:image/png;base64,${data}` : image.key === key ? image.src : ''
  return src ? <img id={id} src={src} alt={alt} onError={() => setImage({ key, src: '', failed: true })} />
    : <><FileImage size={25} strokeWidth={1.3} /><span>{image.key === key && image.failed && cover ? '封面读取失败，刷新可重试' : '无封面'}</span></>
}

export function LoraPage({ state, active }: { state: LauncherState; active: boolean; notify: (message: string) => void }) {
  const [controller] = useState(() => new LoraController(sendCommand))
  const view = useSyncExternalStore(controller.subscribe, controller.getSnapshot)
  const life = useRef(0)
  const trigger = useRef<HTMLElement | null>(null)
  const deleteTrigger = useRef<HTMLElement | null>(null)
  const reduced = useReducedMotion()
  const environmentId = state.currentProfileId || ''
  const environment = state.environment ?? state.profiles.find(p => p.id === environmentId)
  // Include launch arguments: user/model directories can change within a profile.
  const fingerprint = stable({ environment, launch: state.launch })
  const blocked = state.taskBusy || /^(starting|stopping|updating)$/i.test(state.launchState)
  useEffect(() => {
    const generation = ++life.current
    const unsubscribe = subscribe(controller.receive)
    const compatibility = { request: controller.request.bind(controller), refresh: controller.refresh.bind(controller) }
    window.launcherLora = compatibility
    return () => {
      unsubscribe()
      if (window.launcherLora === compatibility) delete window.launcherLora
      // StrictMode replays effects. Only a real unmount cancels pending work.
      queueMicrotask(() => { if (life.current === generation) controller.dispose() })
    }
  }, [controller])
  useEffect(() => { controller.setHostBlocked(blocked) }, [controller, blocked])
  useEffect(() => {
    controller.setEnvironment(environmentId, fingerprint)
    controller.setActive(active)
    if (active) void controller.refresh(true)
    return () => controller.setActive(false)
  }, [controller, environmentId, fingerprint, active])
  useEffect(() => {
    if (!active) return
    const refresh = () => { if (!document.hidden) void controller.refresh(true) }
    const timer = window.setInterval(refresh, 5000)
    document.addEventListener('visibilitychange', refresh)
    return () => { window.clearInterval(timer); document.removeEventListener('visibilitychange', refresh) }
  }, [controller, active])
  const scope = `${view.environmentId}:${stable(view.identity)}`
  useEffect(() => subscribe(message => {
    if (active && message.type === 'models.moved' && message.environmentId === environmentId && message.scope === 'lora') {
      controller.setQuery('')
      controller.selectFilter('categories', message.category)
    }
  }), [active, controller, environmentId, 'lora'])
  const categoryOverview = view.filter === 'categories' && !view.categoryId && !view.query.trim()
  const currentCategory = view.categories.find(c => c.id === view.categoryId)
  const selectedTab = filters.findIndex(f => f.value === view.filter)
  const locked = !!view.editor?.saving || !!view.editor?.coverBusy
  const syncingMessage = controller.syncingMessage()
  function open(record: LibraryRecord, kind: 'lora' | 'category', element: HTMLElement) {
    trigger.current = element; controller.openEditor(kind, record)
  }
  return <section {...modelDrop(controller, 'lora', blocked || state.running || locked)} className="lora-page lora-live" aria-label="LoRA管理器" hidden={!active} inert={!active || undefined}>
    <div className="lora-toolbar">
      <div className="search-field"><Search size={16} /><Input id="loraSearch" type="search" aria-label="搜索 LoRA" placeholder="搜索 LoRA" autoComplete="off" maxLength={200} value={view.query} onChange={event => controller.setQuery(event.target.value)} /></div>
      <Button id="createLoraCategory" variant="outline" disabled={!controller.canWrite() || locked} onClick={event => { trigger.current = event.currentTarget; controller.createCategory() }}><FolderPlus />创建分类</Button>
    </div>
    <p id="loraEnvironment" hidden>当前环境：{environment?.name || environmentId || '未选择'}</p>
    <div className="lora-live-status" data-mode={!view.connected || view.writeMessage ? 'error' : !controller.canWrite() ? 'readonly' : view.mode} hidden={!view.status && !view.writeMessage && !view.hostBlocked && !syncingMessage}>
      <span id="loraStatus" role="status">{[view.writeMessage, syncingMessage, view.status || (view.hostBlocked ? '宿主正在执行任务或切换运行状态，请稍后保存。' : '')].filter(Boolean).join('\n')}</span>
      {!view.connected && <Button id="loraRetry" variant="outline" disabled={view.requestBusy || locked} onClick={() => void controller.refresh(true)}><RefreshCw />重试连接</Button>}
    </div>
    <LayoutGroup id="lora-live-filters"><div id="loraFilters" className="filter-tabs" role="tablist" aria-label="LoRA 分类" onKeyDown={event => {
      const direction = { ArrowRight: 1, ArrowLeft: -1, Home: -selectedTab, End: 1 - selectedTab }[event.key]
      if (direction === undefined) return
      event.preventDefault()
      const next = (selectedTab + direction + 2) % 2
      controller.selectFilter(filters[next].value)
      event.currentTarget.querySelectorAll<HTMLButtonElement>('[role=tab]')[next]?.focus()
    }}>
      {filters.map(filter => <button key={filter.value} id={filter.id} type="button" role="tab" aria-controls="loraFilterPanel" aria-selected={view.filter === filter.value} tabIndex={view.filter === filter.value ? 0 : -1} className={`filter-tab ${view.filter === filter.value ? 'selected' : ''}`} onClick={() => controller.selectFilter(filter.value)}>
        {view.filter === filter.value && <motion.span className="filter-selection" layoutId="selection" transition={reduced ? { duration: 0 } : selectionSpring} />}<span>{filter.label}</span>
      </button>)}
    </div></LayoutGroup>
    <div id="loraFilterPanel" role="tabpanel" aria-labelledby={filters[selectedTab].id}>
      <nav id="loraBreadcrumbs" className="breadcrumbs" aria-label="分类层级" hidden={view.filter !== 'categories' || !view.categoryId}>
        {view.categoryId && <Button variant="ghost" onClick={() => controller.selectFilter('categories', currentCategory?.parent || '')}>返回上一级</Button>}
        {currentCategory && <><ChevronRight size={14} /><span title={categoryPath(view.categories, currentCategory.id)}>{currentCategory.name}</span></>}
      </nav>
      <div id="loraResults" aria-busy={view.requestBusy}>
        {view.filter === 'categories' && <div className="lora-grid lora-category-grid">
          {view.categories.filter(c => (c.parent || '') === view.categoryId).map(category => <article key={category.id} data-drop-category={category.id} className="category-card">
            <button type="button" className="category-cover" data-category-open={category.id} aria-label={`进入分类：${category.name}`} onClick={() => controller.selectFilter('categories', category.id)}>
              <Cover controller={controller} scope={scope} refresh={view.items} cover={category.cover} alt={`${category.name}分类封面`} />
            </button>
            <div className="category-meta">
              <button type="button" className="category-name" title={category.name} onClick={() => controller.selectFilter('categories', category.id)}>{category.name}</button>
              <div className="lora-category-actions"><Button variant="outline" data-category-edit={category.id} disabled={!view.connected || locked} onClick={event => open(category, 'category', event.currentTarget)}><Pencil size={13} />编辑</Button></div>
            </div>
          </article>)}
        </div>}
        {view.items.length > 0 && <div className="lora-grid">
          {view.items.map(record => <article draggable={!locked && !record.missing && !record.ambiguous && controller.canWrite()}
            onDragStart={event => { event.dataTransfer.effectAllowed = 'move'; event.dataTransfer.setData('application/x-chuangjie-model', record.file || '') }}
            className="lora-card model-item-card"  key={record.id || record.file}>
            <button type="button" className="card-cover library-cover-action" aria-label={`编辑 LoRA 资料：${record.name || record.file}`} title={record.missing ? '文件缺失' : undefined} data-lora-edit={record.id || record.file} disabled={!view.connected || locked} onClick={event => open(record, 'lora', event.currentTarget)}>
              <Cover controller={controller} scope={scope} refresh={view.items} cover={record.cover} alt="" />
            </button>
            <div className="card-copy"><strong title={record.name}>{record.name || '未命名 LoRA'}</strong></div>
          </article>)}
        </div>}
        {view.connected && (view.items.length === 0 && (!categoryOverview || view.categories.length === 0)) && <p className="lora-empty">{categoryOverview ? '暂无分类，点击“创建分类”开始。' : '没有匹配的 LoRA。可调整搜索或分类。'}</p>}
      </div>
      <div id="loraPagination" className="lora-pagination lora-page-footer" hidden={categoryOverview && view.total === 0}>
        <Button id="loraPrev" variant="outline" disabled={!view.connected || view.offset === 0} onClick={() => controller.page(-1)}><ChevronLeft />上一页</Button>
        <span id="loraPageInfo">共 {view.total} 个 LoRA · 第 {Math.floor(view.offset / view.limit) + 1} 页</span>
        <Button id="loraNext" variant="outline" disabled={!view.connected || view.offset + view.limit >= view.total} onClick={() => controller.page(1)}>下一页<ChevronRight /></Button>
      </div>
    </div>
    {/* Unmount portals immediately on route exit. Controller/editor stay alive. */}
    {active && <EditorDialogs controller={controller} view={view} scope={scope} trigger={trigger} deleteTrigger={deleteTrigger} />}
  </section>
}

function EditorDialogs({ controller, view, scope, trigger, deleteTrigger }: {
  controller: LoraController; view: View; scope: string
  trigger: React.RefObject<HTMLElement | null>; deleteTrigger: React.RefObject<HTMLElement | null>
}) {
  const upload = useRef<HTMLInputElement>(null)
  const editor = view.editor
  const category = editor?.kind === 'category'
  const busy = !!editor && (editor.saving || editor.coverBusy)
  const syncing = !!editor && controller.isSyncing(editor)
  const disabled = busy || syncing || !!editor?.reading || !controller.canWrite()
  const prefix = category ? 'loraCategory' : 'loraEdit'
  const coverPrefix = category ? 'loraCover' : 'loraEditCover'
  const important = !!editor && (!controller.canWrite() || /失败|冲突|超时|请填写|尚未关联|无法|未确认/.test(editor.message))
  const coverPreview = editor && <div className={`editor-cover${category ? '' : ' library-editor-preview'}`}><Cover controller={controller} scope={scope} refresh={view.items} cover={editor.values.cover} data={editor.coverData} id={`${coverPrefix}Preview`} alt={category ? '分类封面预览' : 'LoRA封面预览'} /></div>
  function save(event: FormEvent) {
    event.preventDefault()
    void controller.save()
  }
  return <>
    <LoraDialog id={`${prefix}Dialog`} open={!!editor} title={category ? editor!.base.revision > 0 ? '编辑分类' : '创建分类' : '编辑 LoRA 资料'}
      description={category ? editor!.base.revision > 0 ? 'LoRA 分类' : '填写名称后直接创建分类。' : undefined}
      className={category ? 'category-dialog' : 'library-editor-dialog'} busy={busy} returnFocus={trigger} onClose={() => controller.closeEditor()}>
      {editor && <form id={`${prefix}Form`} onSubmit={save}>
        <div className={category ? undefined : 'library-editor-layout'}>
          {!category && coverPreview}
          <fieldset className="editor-fields" disabled={busy || editor.reading}>
          {!category && <label className="field-label">本地权重文件<Input id="loraEditFile" className="path-input" readOnly value={editor.base.file || ''} /></label>}
          {!category && <label className="field-label">显示名称<Input id="loraEditName" required maxLength={256} autoFocus value={editor.values.name} onChange={event => controller.updateValues({ name: event.target.value })} /></label>}
          {!category && <>
            <label className="field-label">触发词<textarea id="loraEditTrigger" rows={3} maxLength={32000} value={String(editor.values.trigger || '')} onChange={event => controller.updateValues({ trigger: event.target.value })} /></label>
            <label className="field-label">备注<textarea id="loraEditNotes" rows={4} maxLength={32000} value={String(editor.values.notes || '')} onChange={event => controller.updateValues({ notes: event.target.value })} /></label>
            <CategoryChecks controller={controller} editor={editor} categories={view.categories} />
          </>}
          <div className={`cover-row ${category ? 'category-cover-row' : ''}`}>
            {category && coverPreview}
            <div className="cover-actions">
              <input id={`${coverPrefix}Input`} ref={upload} type="file" accept="image/*" aria-label={category ? '选择分类封面' : '选择 LoRA 封面'} hidden onChange={event => { const file = event.target.files?.[0]; event.target.value = ''; if (file) void controller.prepareCover(file) }} />
              <Button id={`${coverPrefix}Upload`} variant="outline" type="button" onClick={() => upload.current?.click()}><ImagePlus />上传或更换封面</Button>
              <Button id={`${coverPrefix}Remove`} variant="ghost" type="button" onClick={() => controller.clearCover()}>移除封面</Button>
            </div>
          </div>
          {category && <label className="field-label">显示名称<Input id="loraCategoryName" autoFocus required maxLength={128} value={editor.values.name} onChange={event => controller.updateValues({ name: event.target.value })} /></label>}
          {/* Parent remains determined by navigation, as in the shipping UI. */}
          {category && <input id="loraCategoryParent" type="hidden" value={String(editor.values.parent || '')} readOnly />}
          </fieldset>
        </div>
        <div id={`${prefix}Status`} className={`editor-status ${important ? 'important' : ''}`} role="status" aria-live="polite" hidden={category && !important && !busy}>
          {important ? <AlertCircle size={16} /> : busy ? <LoaderCircle size={16} className="spinner" /> : <Check size={16} />}<span>{!controller.canWrite() && !editor.saving ? `${view.status || '暂不能保存，请稍后重试。'}\n` : ''}{editor.message}</span>
        </div>
        <div className="editor-tools" hidden={category && view.connected}>
          {!category && <Button id="loraRelinkOpen" variant="outline" type="button" disabled={busy || syncing || editor.reading} onClick={() => controller.openRelink()}>人工重新关联</Button>}
          {!view.connected && <Button id={category ? 'loraCategoryRetry' : 'loraEditRetry'} variant="outline" type="button" disabled={busy || editor.reading} onClick={() => void controller.refresh(true)}>重试连接</Button>}
        </div>
        {editor.relink && <Relink controller={controller} editor={editor} busy={busy || editor.reading} />}
        <footer className="dialog-actions">
          <Button id={`${prefix}Delete`} className="delete-button" type="button" variant="outline" hidden={category ? editor.base.revision <= 0 : !editor.base.file || editor.base.legacy} disabled={disabled || !!editor.base.missing} onClick={event => { deleteTrigger.current = event.currentTarget; controller.askDelete() }}><Trash2 />{category ? '删除分类' : '删除 LoRA'}</Button>
          <Button id={`${prefix}Cancel`} variant="outline" type="button" disabled={busy} onClick={() => controller.closeEditor()}>取消</Button>
          <Button id={`${prefix}Save`} type="submit" disabled={disabled}>{editor.saving || editor.reading ? <LoaderCircle className="spinner" /> : <Check />}{editor.saving || editor.reading ? '保存中…' : category ? '保存分类' : '保存资料'}</Button>
        </footer>
      </form>}
    </LoraDialog>
    <LoraDialog id="loraConfirmDialog" open={!!editor && view.confirmDelete} title="是否删除" className="confirm-dialog" busy={!!editor?.saving} returnFocus={deleteTrigger} onClose={() => controller.cancelDelete()}>
      <p id="loraConfirmCopy" className="lora-confirm-copy">{category ? `是否删除分类“${editor?.base.name}”？仅可删除空分类。` : `是否删除 LoRA“${editor?.base.name}”及其本地文件和专属附件？\n${editor?.base.file || ''}`}</p>
      <div className="dialog-actions"><Button id="loraConfirmCancel" autoFocus variant="outline" disabled={!!editor?.saving} onClick={() => controller.cancelDelete()}>取消</Button><Button id="loraConfirmSave" className="destructive" disabled={disabled} onClick={() => void controller.deleteConfirmed()}>{editor?.saving ? '删除中…' : '确认删除'}</Button></div>
    </LoraDialog>
  </>
}

export function CategoryChecks({ controller, editor, categories, id = 'loraEditCategories', legend = '分类（支持多选；不修改时保留原归属）' }: {
  controller: LoraController; editor: Editor; categories: LibraryRecord[]; id?: string; legend?: string
}) {
  const selected = Array.isArray(editor.values.categories) ? editor.values.categories as string[] : []
  const ids = [...new Set([...categories.map(c => c.id), ...selected])]
  return <fieldset className="category-fieldset"><legend>{legend}</legend><div id={id} className="category-checks">
    {ids.map(id => <label key={id}><input type="checkbox" value={id} checked={selected.includes(id)} onChange={event => controller.updateValues({ categories: event.target.checked ? [...selected, id] : selected.filter(value => value !== id) })} />{categoryPath(categories, id)}</label>)}
    {!ids.length && <small>暂无分类，保存后可创建分类再分配。</small>}
  </div></fieldset>
}

function Relink({ controller, editor, busy }: { controller: LoraController; editor: Editor; busy: boolean }) {
  const search = editor.relink!
  const [query, setQuery] = useState(search.query)
  return <section id="loraRelinkPanel" className="latest-panel">
    <strong>人工重新关联</strong><p>搜索当前资料库，逐项核对完整路径与 ID 后选择。不会自动匹配或写入。</p>
    <div className="lora-relink-search"><Input id="loraRelinkSearch" type="search" aria-label="搜索重新关联目标" maxLength={200} value={query} disabled={busy} onChange={event => setQuery(event.target.value)} onKeyDown={event => { if (event.key === 'Enter') { event.preventDefault(); void controller.searchRelink(query) } }} /><Button type="button" id="loraRelinkSearchButton" variant="outline" disabled={busy} onClick={() => void controller.searchRelink(query)}>搜索 / 重试</Button></div>
    <p id="loraRelinkStatus" role="status">{search.message}</p>
    <div id="loraRelinkResults" className="lora-relink-results">{search.items.map(record => <Button key={record.id || record.file} type="button" variant="outline" disabled={busy || search.busy} onClick={() => controller.chooseRelink(record)}>{record.name} · {record.file} · ID：{record.id}</Button>)}</div>
    <div className="editor-tools"><Button id="loraRelinkPrev" type="button" variant="outline" disabled={busy || search.busy || search.offset === 0} onClick={() => void controller.searchRelink(undefined, -1)}>上一页</Button><Button id="loraRelinkNext" type="button" variant="outline" disabled={busy || search.busy || search.offset + search.limit >= search.total} onClick={() => void controller.searchRelink(undefined, 1)}>下一页</Button><Button id="loraRelinkCancel" type="button" variant="ghost" disabled={busy} onClick={() => controller.cancelRelink()}>取消重新关联</Button></div>
  </section>
}
