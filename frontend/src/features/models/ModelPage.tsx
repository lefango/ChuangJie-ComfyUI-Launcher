import { modelDrop } from '../models/modelDrop'
import { useEffect, useRef, useState, useSyncExternalStore, type FormEvent } from 'react'
import { LayoutGroup, motion } from 'motion/react'
import { AlertCircle, Check, ChevronLeft, ChevronRight, FolderPlus, ImagePlus, LoaderCircle, Pencil, RefreshCw, Search } from 'lucide-react'
import type { LauncherState } from '../../bridge/contracts'
import { sendCommand, subscribe } from '../../bridge/client'
import { selectionSpring } from '../../components/motion'
import { useReducedMotion } from '../../components/useMotionPreference'
import { Button } from '../../components/ui/button'
import { Input } from '../../components/ui/input'
import { LoraController, categoryPath, stable, type LibraryScope } from '../lora/controller'
import type { LibraryRecord, View } from '../lora/model'
import { CategoryChecks, Cover } from '../lora/LoraPage'
import { LoraDialog } from '../lora/LoraDialog'
import './models.css'

type ModelScope = Exclude<LibraryScope, 'lora'>
type Config = {
  scope: ModelScope; prefix: string; label: string; search: string; unclassified: string; categories: string
}

const configs: Record<ModelScope, Config> = {
  model: { scope: 'model', prefix: 'model', label: '主模型', search: '搜索主模型', unclassified: '未分类主模型', categories: '主模型分类' },
  clip: { scope: 'clip', prefix: 'modelClip', label: 'CLIP 文本编码器', search: '搜索 CLIP 文本编码器', unclassified: '未分类 CLIP', categories: 'CLIP 分类' },
  vae: { scope: 'vae', prefix: 'modelVae', label: 'VAE', search: '搜索 VAE', unclassified: '未分类 VAE', categories: 'VAE 分类' },
}

export function ModelPage({ scope, state, active }: { scope: ModelScope; state: LauncherState; active: boolean }) {
  const config = configs[scope]
  const id = (name: string) => `${config.prefix}${name}`
  const [controller] = useState(() => new LoraController(sendCommand, undefined, {
    scope, resultType: 'model.result', itemLabel: config.label, categoryScope: 'model',
    supportsRelink: false, supportsFileDelete: false,
  }))
  const view = useSyncExternalStore(controller.subscribe, controller.getSnapshot)
  const life = useRef(0)
  const trigger = useRef<HTMLElement | null>(null)
  const reduced = useReducedMotion()
  const environmentId = state.currentProfileId || ''
  const environment = state.environment ?? state.profiles.find(profile => profile.id === environmentId)
  const fingerprint = stable({ environment, launch: state.launch })
  const hostBusy = state.taskBusy || /^(starting|stopping|updating)$/i.test(state.launchState)
  const blocked = hostBusy || state.running
  useEffect(() => {
    const generation = ++life.current
    const unsubscribe = subscribe(controller.receive)
    return () => {
      unsubscribe()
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
  const scopeKey = `${config.scope}:${view.environmentId}:${stable(view.identity)}`
  useEffect(() => subscribe(message => {
    if (active && message.type === 'models.moved' && message.environmentId === environmentId && message.scope === scope) {
      controller.setQuery('')
      controller.selectFilter('categories', message.category)
    }
  }), [active, controller, environmentId, scope])
  const categoryOverview = view.filter === 'categories' && !view.categoryId && !view.query.trim()
  const items = view.categoryId ? view.items : view.items.filter(record => !record.categories?.length)
  const currentCategory = view.categories.find(category => category.id === view.categoryId)
  const locked = !!view.editor?.saving || !!view.editor?.coverBusy
  const syncingMessage = controller.syncingMessage()
  const filters = [
    { value: 'categories' as const, id: id('FilterCategories'), label: '全部分类' },
    { value: 'uncategorized' as const, id: id('FilterUncategorized'), label: config.unclassified },
  ]
  const selectedTab = view.filter === 'uncategorized' ? 1 : 0
  const blockedMessage = state.running
    ? 'ComfyUI 正在运行，模型管理当前为只读；停止环境后可创建分类、修改资料并移动文件。'
    : hostBusy ? '宿主正在执行任务或切换运行状态，请稍后保存。' : ''
  function open(record: LibraryRecord, kind: 'lora' | 'category', element: HTMLElement) {
    trigger.current = element
    controller.openEditor(kind, record)
  }
  return <section {...modelDrop(controller, scope, blocked || state.running || locked)} className="lora-page lora-live model-live" data-model-scope={config.scope} aria-label={`${config.label}管理器`} hidden={!active} inert={!active || undefined}>
    <div className="lora-toolbar">
      <div className="search-field"><Search size={16} /><Input id={id('Search')} type="search" aria-label={config.search} placeholder={config.search} autoComplete="off" maxLength={200} value={view.query} onChange={event => controller.setQuery(event.target.value)} /></div>
      <Button id={id('CreateCategory')} variant="outline" disabled={!controller.canWrite() || locked} onClick={event => { trigger.current = event.currentTarget; controller.createCategory() }}><FolderPlus />创建分类</Button>
    </div>
    <p id={id('Environment')} hidden>当前环境：{environment?.name || environmentId || '未选择'}</p>
    <div className="lora-live-status" data-mode={!view.connected || view.writeMessage ? 'error' : !controller.canWrite() ? 'readonly' : view.mode} hidden={!view.status && !view.writeMessage && !blockedMessage && !syncingMessage}>
      <span id={id('Status')} role="status">{[view.writeMessage, syncingMessage, blockedMessage, view.status].filter(Boolean).join('\n')}</span>
      {!view.connected && <Button id={id('Retry')} variant="outline" disabled={view.requestBusy || locked} onClick={() => void controller.refresh(true)}><RefreshCw />重试连接</Button>}
    </div>
    <LayoutGroup id={id('Filters')}><div id={id('Filters')} className="filter-tabs" role="tablist" aria-label={config.categories} onKeyDown={event => {
      const direction = { ArrowRight: 1, ArrowLeft: -1, Home: -selectedTab, End: 1 - selectedTab }[event.key]
      if (direction === undefined) return
      event.preventDefault()
      const next = (selectedTab + direction + 2) % 2
      controller.selectFilter(filters[next].value)
      event.currentTarget.querySelectorAll<HTMLButtonElement>('[role=tab]')[next]?.focus()
    }}>
      {filters.map(filter => <button key={filter.value} id={filter.id} type="button" role="tab" aria-controls={id('FilterPanel')} aria-selected={view.filter === filter.value} tabIndex={view.filter === filter.value ? 0 : -1} className={`filter-tab ${view.filter === filter.value ? 'selected' : ''}`} onClick={() => controller.selectFilter(filter.value)}>
        {view.filter === filter.value && <motion.span className="filter-selection" layoutId={id('Selection')} transition={reduced ? { duration: 0 } : selectionSpring} />}<span>{filter.label}</span>
      </button>)}
    </div></LayoutGroup>
    <div className="library-filter-panel" id={id('FilterPanel')} role="tabpanel" aria-labelledby={filters[selectedTab].id}>
      <nav id={id('Breadcrumbs')} className="breadcrumbs" aria-label="分类层级" hidden={view.filter !== 'categories' || !view.categoryId}>
        {view.categoryId && <Button variant="ghost" onClick={() => controller.selectFilter('categories', currentCategory?.parent || '')}>返回上一级</Button>}
        {currentCategory && <><ChevronRight size={14} /><span title={categoryPath(view.categories, currentCategory.id)}>{currentCategory.name}</span></>}
      </nav>
      <div className="library-results" id={id('Results')} aria-busy={view.requestBusy}>
        {view.filter === 'categories' && <div className="lora-grid lora-category-grid">
          {view.categories.filter(category => (category.parent || '') === view.categoryId).map(category => <article key={category.id} data-drop-category={category.id} className="category-card">
            <button type="button" className="category-cover" data-model-category-open={category.id} aria-label={`进入分类：${category.name}`} onClick={() => controller.selectFilter('categories', category.id)}>
              <Cover controller={controller} scope={scopeKey} refresh={view.items} cover={category.cover} alt={`${category.name}分类封面`} />
            </button>
            <div className="category-meta">
              <button type="button" className="category-name" title={category.name} onClick={() => controller.selectFilter('categories', category.id)}>{category.name}</button>
              <div className="lora-category-actions"><Button variant="outline" data-model-category-edit={category.id} disabled={!view.connected || locked} onClick={event => open(category, 'category', event.currentTarget)}><Pencil size={13} />编辑</Button></div>
            </div>
          </article>)}
        </div>}
        {items.length > 0 && <div className="lora-grid">
          {items.map(record => <article draggable={!locked && !record.missing && !record.ambiguous && controller.canWrite()}
            onDragStart={event => { event.dataTransfer.effectAllowed = 'move'; event.dataTransfer.setData('application/x-chuangjie-model', record.file || '') }}
            className="lora-card model-item-card"  key={record.id || record.file}>
            <button type="button" className="card-cover library-cover-action" aria-label={`编辑${config.label}资料：${record.name || record.file}`} title={record.missing ? '文件缺失' : record.ambiguous ? '多个根目录同名' : undefined} data-model-edit={record.id || record.file} disabled={!view.connected || locked || record.missing || !!record.ambiguous} onClick={event => open(record, 'lora', event.currentTarget)}>
              <Cover controller={controller} scope={scopeKey} refresh={view.items} cover={record.cover} alt="" />
            </button>
            <div className="card-copy"><strong title={record.name}>{record.name || '未命名模型'}</strong></div>
          </article>)}
        </div>}
        {view.connected && (items.length === 0 && (!categoryOverview || view.categories.length === 0)) && <p className="lora-empty">{categoryOverview ? '暂无分类，点击“创建分类”开始。' : `没有匹配的${config.label}。可调整搜索或分类。`}</p>}
      </div>
      <div id={id('Pagination')} className="lora-pagination lora-page-footer" hidden={categoryOverview && view.total === 0}>
        <Button id={id('Prev')} variant="outline" disabled={!view.connected || view.offset === 0} onClick={() => controller.page(-1)}><ChevronLeft />上一页</Button>
        <span id={id('PageInfo')}>共 {view.total} 个{config.label} · 第 {Math.floor(view.offset / view.limit) + 1} 页</span>
        <Button id={id('Next')} variant="outline" disabled={!view.connected || view.offset + view.limit >= view.total} onClick={() => controller.page(1)}>下一页<ChevronRight /></Button>
      </div>
    </div>
    {active && <ModelDialogs controller={controller} view={view} config={config} id={id} scope={scopeKey} trigger={trigger} />}
  </section>
}

function ModelDialogs({ controller, view, config, id, scope, trigger }: {
  controller: LoraController; view: View; config: Config; id: (name: string) => string
  scope: string; trigger: React.RefObject<HTMLElement | null>
}) {
  const upload = useRef<HTMLInputElement>(null)
  const editor = view.editor
  const category = editor?.kind === 'category'
  const busy = !!editor && (editor.saving || editor.coverBusy)
  const syncing = !!editor && controller.isSyncing(editor)
  const disabled = busy || syncing || !!editor?.reading || !controller.canWrite()
  const prefix = category ? id('Category') : id('Edit')
  const coverPrefix = category ? id('CategoryCover') : id('EditCover')
  const important = !!editor && (!controller.canWrite() || /失败|冲突|超时|请填写|尚未关联|无法|未确认/.test(editor.message))
  const coverPreview = editor && <div className={`editor-cover${category ? '' : ' library-editor-preview'}`}><Cover controller={controller} scope={scope} refresh={view.items} cover={editor.values.cover} data={editor.coverData} alt={category ? '分类封面预览' : `${config.label}封面预览`} /></div>
  function save(event: FormEvent) {
    event.preventDefault()
    void controller.save()
  }
  return <LoraDialog id={`${prefix}Dialog`} open={!!editor}
    title={category ? editor!.base.revision > 0 ? '编辑分类' : '创建分类' : `编辑${config.label}资料`}
    description={category ? editor!.base.revision > 0 ? '重命名会移动已管理的分类目录。' : undefined : '保存会在原注册根目录内按分类和显示名称整理文件。'}
    className={category ? 'category-dialog' : 'library-editor-dialog'} busy={busy} returnFocus={trigger} onClose={() => controller.closeEditor()}>
    {editor && <form id={`${prefix}Form`} onSubmit={save}>
      <div className={category ? undefined : 'library-editor-layout'}>
        {!category && coverPreview}
        <fieldset className="editor-fields" disabled={busy || editor.reading}>
        {!category && <label className="field-label">本地权重文件<Input id={id('EditFile')} className="path-input" readOnly value={editor.base.file || ''} /></label>}
        {!category && <label className="field-label">显示名称<Input id={id('EditName')} required maxLength={256} autoFocus value={editor.values.name} onChange={event => controller.updateValues({ name: event.target.value })} /></label>}
        {!category && <label className="field-label">备注<textarea id={id('EditNotes')} rows={5} maxLength={32000} value={String(editor.values.notes || '')} onChange={event => controller.updateValues({ notes: event.target.value })} /></label>}
        {!category && <CategoryChecks controller={controller} editor={editor} categories={view.categories} id={id('EditCategories')} legend="分类（按首个选中的分类移动文件）" />}
        <div className={`cover-row ${category ? 'category-cover-row' : ''}`}>
          {category && coverPreview}
          <div className="cover-actions">
            <input id={`${coverPrefix}Input`} ref={upload} type="file" accept="image/*" aria-label={category ? '选择分类封面' : `选择${config.label}封面`} hidden onChange={event => { const file = event.target.files?.[0]; event.target.value = ''; if (file) void controller.prepareCover(file) }} />
            <Button id={`${coverPrefix}Upload`} variant="outline" type="button" onClick={() => upload.current?.click()}><ImagePlus />上传或更换封面</Button>
            <Button id={`${coverPrefix}Remove`} variant="ghost" type="button" onClick={() => controller.clearCover()}>移除封面</Button>
          </div>
        </div>
        {category && <label className="field-label">显示名称<Input id={id('CategoryName')} autoFocus required maxLength={128} value={editor.values.name} onChange={event => controller.updateValues({ name: event.target.value })} /></label>}
        {category && <input id={id('CategoryParent')} type="hidden" value={String(editor.values.parent || '')} readOnly />}
        </fieldset>
      </div>
      <div id={`${prefix}Status`} className={`editor-status ${important ? 'important' : ''}`} role="status" aria-live="polite" hidden={category && !important && !busy}>
        {important ? <AlertCircle size={16} /> : busy ? <LoaderCircle size={16} className="spinner" /> : <Check size={16} />}<span>{!controller.canWrite() && !editor.saving ? `${view.status || '暂不能保存，请稍后重试。'}\n` : ''}{editor.message}</span>
      </div>
      <div className="editor-tools" hidden={category && view.connected}>
        {!view.connected && <Button id={category ? id('CategoryRetry') : id('EditRetry')} variant="outline" type="button" disabled={busy || editor.reading} onClick={() => void controller.refresh(true)}>重试连接</Button>}
      </div>
      <footer className="dialog-actions">
        <Button id={`${prefix}Cancel`} variant="outline" type="button" disabled={busy} onClick={() => controller.closeEditor()}>取消</Button>
        <Button id={`${prefix}Save`} type="submit" disabled={disabled}>{editor.saving || editor.reading ? <LoaderCircle className="spinner" /> : <Check />}{editor.saving || editor.reading ? '保存中…' : category ? '保存分类' : '保存资料'}</Button>
      </footer>
    </form>}
  </LoraDialog>
}

