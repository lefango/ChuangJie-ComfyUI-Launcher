import type { Context, Editor, Identity, Kind, LibraryRecord, OrganizePlan, Values, View } from './model'
import type { HostMessage } from '../../bridge/contracts'

export function stable(value: unknown): string {
  if (Array.isArray(value)) return `[${value.map(stable).join(',')}]`
  if (value && typeof value === 'object') return `{${Object.keys(value).sort().map(k => `${JSON.stringify(k)}:${stable((value as Record<string, unknown>)[k])}`).join(',')}}`
  return JSON.stringify(value) as string
}
const clone = <T,>(value: T): T => structuredClone(value)
const failure = (message: string, code = 'error') => Object.assign(new Error(message), { code })
const errorOf = (error: unknown) => error instanceof Error ? error as Error & { code?: string } : failure(String(error))
export function valuesFor(kind: Kind, record: LibraryRecord): Values {
  return kind === 'category'
    ? { name: record.name || '', scope: String(record.scope || 'lora'), parent: record.parent || null, cover: record.cover || null }
    : { name: record.name || '', notes: record.notes || '', trigger: record.trigger || '', categories: [...(record.categories || [])], cover: record.cover || null }
}
export function categoryPath(categories: LibraryRecord[], id: string): string {
  const names: string[] = [], seen = new Set<string>()
  while (id && !seen.has(id)) {
    seen.add(id)
    const entry = categories.find(c => c.id === id)
    if (!entry) { names.unshift(id); break }
    names.unshift(entry.name); id = entry.parent || ''
  }
  return names.join(' / ')
}
type Pending = { resolve: (message: HostMessage) => void; reject: (error: Error) => void; timer: ReturnType<typeof setTimeout>; context: Context; operation: string }
type WriteJob = { editor: Editor; body: Record<string, unknown>; operation: string; coverReady: boolean; optimistic: boolean; previewCover: string | null; resolve: () => void }
export type LibraryScope = 'lora' | 'model' | 'clip' | 'vae'
export interface ControllerOptions {
  scope?: LibraryScope
  resultType?: string
  itemLabel?: string
  categoryScope?: string
  supportsRelink?: boolean
  supportsFileDelete?: boolean
}

/** No transport fallback, retries, OS access or stop-state proof here.
 * The host owns process/port checks and the shared environment lease. */
export class LoraController {
  private view: View = {
    environmentId: '', identity: null, connected: false, mode: 'error', status: '尚未选择环境，请先在启动器中选择环境。',
    writeMessage: '', categories: [], items: [], total: 0, offset: 0, limit: 24, filter: 'categories', categoryId: '', query: '', requestBusy: false,
    editor: null, confirmDelete: false, organize: null, hostBlocked: false,
  }
  private snapshot = this.view
  private listeners = new Set<() => void>()
  private pending = new Map<string, Pending>()
  private failedWrites = new Map<string, Editor>()
  private writeQueue: WriteJob[] = []
  private runningWrite: WriteJob | null = null
  private covers = new Map<string, Promise<string>>()
  private epoch = 0
  private sequence = 0
  private queryVersion = 0
  private fingerprint = ''
  private connecting: Promise<void> | null = null
  private active = false
  private searchTimer: ReturnType<typeof setTimeout> | undefined
  private scope: LibraryScope
  private resultType: string
  private itemLabel: string
  private categoryScope: string
  private supportsRelink: boolean
  private supportsFileDelete: boolean
  constructor(private send: (command: string, payload?: Record<string, unknown>) => boolean, private timeout?: number, options: ControllerOptions = {}) {
    this.scope = options.scope ?? 'lora'
    this.resultType = options.resultType ?? (this.scope === 'lora' ? 'lora.result' : 'model.result')
    this.itemLabel = options.itemLabel ?? 'LoRA'
    this.categoryScope = options.categoryScope ?? (this.scope === 'lora' ? 'lora' : 'model')
    this.supportsRelink = options.supportsRelink ?? this.scope === 'lora'
    this.supportsFileDelete = options.supportsFileDelete ?? this.scope === 'lora'
  }
  getSnapshot = (): View => this.snapshot
  subscribe = (listener: () => void) => { this.listeners.add(listener); return () => { this.listeners.delete(listener) } }
  private emit() { this.snapshot = { ...this.view, ...this.visibleLibrary() }; this.listeners.forEach(listener => listener()) }
  private visibleLibrary(categories = this.view.categories, items = this.view.items, total = this.view.total) {
    for (const job of [this.runningWrite, ...this.writeQueue]) {
      if (!job?.optimistic || !this.same(job.editor.context)) continue
      const { editor, body, operation } = job
      if (operation === 'delete-empty-category') {
        categories = categories.filter(record => record.id !== editor.base.id)
      } else if (operation === 'delete-lora-file') {
        const remaining = items.filter(record => record.file !== editor.base.file)
        total = Math.max(0, total - (items.length - remaining.length)); items = remaining
      } else {
        const latest = { ...editor.base, ...body, cover: job.previewCover || body.cover || null } as LibraryRecord
        if (editor.kind === 'category') {
          categories = categories.some(record => record.id === latest.id)
            ? categories.map(record => record.id === latest.id ? latest : record)
            : [...categories, latest]
        } else items = items.map(record => record.id === latest.id || record.file === latest.file ? latest : record)
      }
    }
    return { categories, items, total }
  }
  private context(): Context { return { epoch: this.epoch, environmentId: this.view.environmentId, identity: stable(this.view.identity) } }
  private same(context: Context) { return context.epoch === this.epoch && context.environmentId === this.view.environmentId && context.identity === stable(this.view.identity) }
  private sameEditor(editor: Editor) { return this.view.editor === editor && this.same(editor.context) }
  private editorTarget(editor: Editor) { return stable([editor.kind, editor.key, editor.base.id, editor.base.file || null]) }
  canWrite() { return this.view.connected && !!this.view.identity && this.view.identity.capabilities?.crossProcessLock !== false && !this.view.hostBlocked && !this.view.organize?.busy }
  setHostBlocked(blocked: boolean) { if (this.view.hostBlocked !== blocked) { this.view.hostBlocked = blocked; this.emit(); this.drainWrites() } }
  private sameRecord(editor: Editor, other: Editor) {
    return editor.kind === other.kind && (editor.key === other.key || editor.base.id === other.base.id ||
      (editor.kind === 'lora' && !!editor.base.file && editor.base.file === other.base.file))
  }
  private clearFailedWrite(editor: Editor) {
    for (const [key, failed] of this.failedWrites) if (this.sameRecord(editor, failed)) this.failedWrites.delete(key)
  }
  isSyncing(editor: Editor) {
    return [this.runningWrite, ...this.writeQueue].some(job => job && this.same(job.editor.context) && this.sameRecord(editor, job.editor))
  }
  syncingMessage() {
    const jobs = [this.runningWrite, ...this.writeQueue].filter((job): job is WriteJob => !!job && this.same(job.editor.context))
    const job = jobs[0]
    if (!job) return ''
    const action = job.operation.startsWith('delete-') ? '删除' : job.editor.kind === 'category' && job.editor.base.revision === 0 ? '创建' : '保存'
    return `正在${action}${job.editor.kind === 'category' ? '分类' : ` ${this.itemLabel}`}“${job.editor.values.name}”…${jobs.length > 1 ? `（另有 ${jobs.length - 1} 项等待处理）` : ''}`
  }
  setActive(active: boolean) { this.active = active; if (!active) clearTimeout(this.searchTimer) }
  setEnvironment(id: string, fingerprint: string) {
    if (this.view.environmentId === id && this.fingerprint === fingerprint) return
    this.resetContext(); this.view.environmentId = id; this.fingerprint = fingerprint
    this.view.status = id ? '正在连接资料库…' : '尚未选择环境，请先在启动器中选择环境。'
    this.emit()
  }
  private resetContext() {
    this.cancelWrites(); this.failedWrites.clear(); this.epoch++; this.queryVersion++
    clearTimeout(this.searchTimer)
    this.cancelPending(); this.connecting = null; this.covers.clear()
    Object.assign(this.view, { identity: null, connected: false, editor: null, confirmDelete: false, organize: null, categories: [], items: [], total: 0, offset: 0, categoryId: '', requestBusy: false, writeMessage: '', mode: 'error' })
  }
  private cancelPending() {
    this.pending.forEach(job => { clearTimeout(job.timer); job.reject(failure('环境或资料库已切换。', 'switched')) })
    this.pending.clear()
  }
  dispose() { this.cancelWrites(); this.failedWrites.clear(); this.epoch++; clearTimeout(this.searchTimer); this.cancelPending(); this.view.editor = null; this.listeners.clear() }
  request(operation: string, options: Record<string, unknown> = {}): Promise<HostMessage> {
    return new Promise((resolve, reject) => {
      if (!this.view.environmentId) return reject(failure('尚未选择环境。', 'environment'))
      if (operation !== 'describe' && !this.view.identity) return reject(failure('尚未核实资料库身份，请重试连接。', 'identity'))
      const requestId = `${this.scope === 'lora' ? 'lora' : 'model'}-${Date.now()}-${crypto.randomUUID()}-${++this.sequence}`
      const payload: Record<string, unknown> = { ...options, requestId, environmentId: this.view.environmentId, operation }
      if (this.scope !== 'lora') payload.scope = this.scope
      if (operation !== 'describe') payload.expectedIdentity = clone(this.view.identity)
      const mutation = ['lora', 'category', 'delete-empty-category', 'delete-lora-file', 'organize'].includes(operation)
      const deadline = this.scope === 'lora' ? (mutation ? 130000 : 45000)
        : (mutation || operation === 'model' || operation === 'covers' ? 155000 : 55000)
      const timer = setTimeout(() => {
        this.pending.delete(requestId)
        reject(failure('连接超时，请重新连接后再操作。', 'timeout'))
      }, this.timeout ?? deadline)
      this.pending.set(requestId, { resolve, reject, timer, context: this.context(), operation })
      try {
        if (!this.send('lora.request', payload)) throw failure('未连接启动器宿主，请在启动器中打开此页面。', 'bridge')
      } catch (error) {
        clearTimeout(timer); this.pending.delete(requestId); reject(failure(errorOf(error).message, 'bridge'))
      }
    })
  }
  receive = (message: HostMessage) => {
    if (message.type !== this.resultType || typeof message.requestId !== 'string') return
    const job = this.pending.get(message.requestId)
    if (!job || message.environmentId !== job.context.environmentId || !this.same(job.context)) return
    this.pending.delete(message.requestId); clearTimeout(job.timer)
    if (job.operation !== 'describe' && message.identity != null && stable(message.identity) !== job.context.identity) {
      this.view.connected = false; this.emit()
      job.reject(failure('资料库身份已变化，请重新连接后操作。', 'identity')); return
    }
    if (!message.ok || message.mode === 'conflict' || message.mode === 'error') {
      job.reject(failure(typeof message.error === 'string' ? message.error : message.error?.message || '资料库操作失败。', message.mode === 'conflict' ? 'conflict' : String(message.code || 'error').toLowerCase())); return
    }
    this.view.mode = message.mode === 'online' ? 'online' : 'offline'
    job.resolve(message)
  }
  async refresh(force = false) {
    if (!this.view.environmentId || this.view.editor?.saving || this.view.organize?.busy) return
    if (this.connecting) return this.connecting
    const epoch = this.epoch
    const work = (async () => {
      try {
        if (!this.view.connected || force) {
          const response = await this.request('describe')
          if (epoch !== this.epoch) return
          const identity: Identity = response.identity ?? response.result?.identity ?? response.result
          if (!identity || typeof identity !== 'object' || !['comfyPath','userDirectory','userId','libraryPath'].every(k => typeof identity[k] === 'string') || !Array.isArray(identity.roots)) throw failure('宿主未提供完整资料库身份，已停用编辑。', 'identity')
          if (this.view.identity && stable(identity) !== stable(this.view.identity)) this.resetContext()
          this.view.identity = clone(identity); this.view.connected = true
        }
        await this.loadLibrary()
      } catch (error) {
        if (errorOf(error).code === 'switched' || epoch !== this.epoch) return
        this.view.connected = false; this.view.mode = 'error'
        this.view.status = `连接失败：${errorOf(error).message} 点击“重试连接”恢复。`
        if (this.view.editor) this.view.editor.message = this.view.status
        this.emit()
      }
    })()
    this.connecting = work
    try { await work } finally { if (this.connecting === work) this.connecting = null }
  }
  private query() {
    const { filter, categoryId, query, offset, limit } = this.view
    const uncategorized = filter === 'uncategorized' || (filter === 'categories' && !categoryId && this.scope !== 'lora')
    return { category: uncategorized ? 'uncategorized' : filter === 'categories' ? categoryId : '', q: query.trim(), offset, limit, refresh: true }
  }
  private restoreCategory(next: LibraryRecord[]) {
    next = this.visibleLibrary(next).categories
    if (this.view.filter !== 'categories' || !this.view.categoryId || next.some(c => c.id === this.view.categoryId)) return false
    const seen = new Set<string>()
    while (this.view.categoryId && !next.some(c => c.id === this.view.categoryId) && !seen.has(this.view.categoryId)) {
      seen.add(this.view.categoryId); this.view.categoryId = this.view.categories.find(c => c.id === this.view.categoryId)?.parent || ''
    }
    if (seen.has(this.view.categoryId)) this.view.categoryId = ''
    this.view.offset = 0; return true
  }
  async loadLibrary() {
    if ([this.runningWrite, ...this.writeQueue].some(job => job?.optimistic && this.same(job.editor.context) && job.operation === 'category' && job.editor.base.revision === 0 && job.editor.base.id === this.view.categoryId)) {
      this.view.items = []; this.view.total = 0; this.view.requestBusy = false; this.emit(); this.drainWrites(); return
    }
    const stamp = this.context(), version = ++this.queryVersion
    this.view.requestBusy = true; this.emit()
    try {
      let response: HostMessage
      try { response = await this.request('library', { query: this.query() }) }
      catch (error) {
        if (!this.same(stamp) || version !== this.queryVersion || !this.view.categoryId || !['invalid','http_400'].includes(errorOf(error).code || '')) throw error
        const latest = await this.request('library', { query: { category: '', q: '', offset: 0, limit: 1, refresh: true } })
        if (!this.same(stamp) || version !== this.queryVersion) return
        if (!Array.isArray(latest.result?.categories)) throw error
        const categories = (latest.result.categories as LibraryRecord[]).filter(c => c.scope === this.categoryScope)
        if (!this.restoreCategory(categories)) throw error
        this.view.categories = categories; await this.loadLibrary(); return
      }
      if (!this.same(stamp) || version !== this.queryVersion) return
      const result = response.result
      if (!Array.isArray(result?.items) || !Array.isArray(result?.categories)) throw failure('资料库返回格式不完整，请重试。')
      const categories = (result.categories as LibraryRecord[]).filter(c => c.scope === this.categoryScope)
      const restore = this.restoreCategory(categories)
      this.view.categories = categories
      if (restore) { await this.loadLibrary(); return }
      this.view.items = result.items; this.view.total = Math.max(0, Number(result.total) || 0)
      this.view.offset = Math.max(0, Number(result.offset) || 0); this.view.limit = Math.min(200, Math.max(1, Number(result.limit) || 24))
      if (this.view.offset >= this.view.total && this.view.offset > 0) {
        this.view.offset = Math.max(0, Math.floor((this.view.total - 1) / this.view.limit) * this.view.limit)
        await this.loadLibrary(); return
      }
      this.view.connected = true
      this.view.status = this.view.identity?.capabilities?.crossProcessLock === false ? '离线只读：需升级共享服务，暂不允许保存。' : ''
      this.drainWrites()
    } finally { if (version === this.queryVersion) { this.view.requestBusy = false; this.emit() } }
  }
  private runRead() {
    if (!this.active) return
    void (async () => { if (this.connecting) await this.connecting; if (this.active) await this.refresh() })()
  }
  setQuery(query: string) {
    this.view.query = query.slice(0,200); this.view.offset = 0; this.queryVersion++
    clearTimeout(this.searchTimer); this.searchTimer = setTimeout(() => this.runRead(), 250); this.emit()
  }
  selectFilter(filter: View['filter'], categoryId = '') {
    this.view.filter = filter; this.view.categoryId = categoryId; this.view.offset = 0; this.queryVersion++
    this.emit(); this.runRead()
  }
  page(direction: number) {
    if (!this.view.connected) return
    this.view.offset = Math.max(0,this.view.offset + direction * this.view.limit); this.queryVersion++
    this.emit(); this.runRead()
  }
  openEditor(kind: Kind, record: LibraryRecord) {
    if (!this.view.connected || !this.view.identity || this.view.editor?.saving || this.view.organize?.busy) return
    if (kind === 'category' && !record.id) record = { ...record, id: crypto.randomUUID().replaceAll('-',''), revision: 0 }
    const key = `${kind}:${record.id || record.file}`
    this.view.confirmDelete = false
    this.view.editor = {
      kind, key, base: clone(record), values: { ...valuesFor(kind, record), ...(kind === 'category' ? { scope: this.categoryScope } : {}) }, coverData: null, editedFields: [], refreshBeforeSave: false,
      context: this.context(), saving: false, coverBusy: false, reading: false, relink: null,
      message: '填写完成后点击保存。',
    }
    const current = this.view.editor
    const failed = [...this.failedWrites.values()].find(entry => this.sameRecord(current, entry))
    if (failed) this.mergeFailedWrite(current, failed)
    if (this.isSyncing(this.view.editor)) this.view.editor.message = '此记录正在保存，请等待完成后再提交。'
    this.emit()
  }
  createCategory() {
    const parent = this.view.filter === 'categories' ? this.view.categoryId || null : null
    this.openEditor('category', { id: '', name: '', scope: this.categoryScope, parent, cover: null, revision: 0 })
  }
  closeEditor() {
    const editor = this.view.editor
    if (!editor || editor.saving || editor.coverBusy) return
    this.clearFailedWrite(editor)
    this.view.editor = null; this.view.confirmDelete = false; this.emit()
  }
  updateValues(values: Partial<Values>) {
    const editor = this.view.editor
    if (!editor || editor.saving || editor.coverBusy || editor.reading) return
    editor.values = { ...editor.values, ...values }
    editor.editedFields = [...new Set([...(editor.editedFields || []), ...Object.keys(values)])]
    this.emit()
  }
  editorMessage(message: string) { if (this.view.editor) { this.view.editor.message = message; this.emit() } }
  async prepareCover(file: File) {
    const editor = this.view.editor
    if (!editor || editor.saving || editor.coverBusy) return
    editor.coverBusy = true; editor.message = '正在准备封面…'; this.emit()
    let url = ''
    try {
      if (!file.type.startsWith('image/') || file.size > 20*1024*1024) throw failure('请选择不超过 20MiB 的图片；保存时将缩为 512px PNG。')
      url = URL.createObjectURL(file)
      const image = await new Promise<HTMLImageElement>((resolve,reject) => { const image = new Image(); image.onload = () => resolve(image); image.onerror = () => reject(failure('图片无法解码，请更换图片。')); image.src = url })
      if (!this.sameEditor(editor)) return
      const scale = Math.min(1,512 / Math.max(image.naturalWidth,image.naturalHeight))
      const canvas = document.createElement('canvas'); canvas.width = Math.max(1,Math.round(image.naturalWidth*scale)); canvas.height = Math.max(1,Math.round(image.naturalHeight*scale))
      const context = canvas.getContext('2d'); if (!context) throw failure('无法处理封面图片。')
      context.drawImage(image,0,0,canvas.width,canvas.height)
      const data = canvas.toDataURL('image/png').split(',')[1]
      if (!data || data.length > 2796200) throw failure('封面超过 2MiB，请换用较小的图片。')
      editor.coverData = data; editor.editedFields = [...new Set([...(editor.editedFields || []), 'cover'])]
      editor.message = '封面已选择，点击保存后上传。'
    } catch (error) { if (this.sameEditor(editor)) editor.message = errorOf(error).message }
    finally { if (url) URL.revokeObjectURL(url); if (this.sameEditor(editor)) { editor.coverBusy = false; this.emit() } }
  }
  clearCover() {
    const editor = this.view.editor
    if (!editor || editor.saving || editor.coverBusy) return
    editor.coverData = null; this.updateValues({ cover: null })
  }
  cover(key: string): Promise<string> {
    const stamp = this.context()
    if (!this.covers.has(key)) {
      const loading = this.request('cover', { body: { key } }).then(response => {
        if (!this.same(stamp)) throw failure('封面所属环境已切换。','switched')
        const result = response.result
        if (result?.mime !== 'image/png' || typeof result.data !== 'string' || result.data.length > 3*1024*1024 || !/^[A-Za-z0-9+/=\r\n]+$/.test(result.data)) throw failure('封面数据无效。')
        return `data:image/png;base64,${result.data}`
      })
      this.covers.set(key,loading)
      void loading.catch(() => { if (this.covers.get(key) === loading) this.covers.delete(key) })
    }
    return this.covers.get(key)!
  }
  async save() {
    const editor = this.view.editor
    if (!editor || editor.saving || editor.coverBusy || editor.reading || this.isSyncing(editor) || !this.canWrite()) return
    if (!editor.values.name.trim()) { editor.message = '请填写名称。'; this.emit(); return }
    const target = this.editorTarget(editor)
    if (editor.refreshBeforeSave && !await this.readCurrent(editor)) return
    if (!this.sameEditor(editor) || this.editorTarget(editor) !== target) return
    const body: Record<string, unknown> = { ...clone(editor.values), revision: editor.base.revision || 0 }
    if (editor.base.id) body.id = editor.base.id
    if (editor.kind === 'lora') {
      body.file = editor.base.file
      for (const key of ['strength_model','strength_clip'] as const) if (Object.hasOwn(editor.base,key)) body[key] = editor.base[key]
    }
    await this.commit(editor,body,editor.kind === 'category' ? 'category' : this.scope === 'lora' ? 'lora' : 'model')
  }
  askDelete() {
    const editor = this.view.editor
    if (!editor || editor.saving || editor.coverBusy || editor.reading || this.isSyncing(editor) || !this.canWrite()) return
    if (editor.kind === 'lora' && !this.supportsFileDelete) return
    if (editor.kind === 'category' ? editor.base.revision <= 0 : !editor.base.file || editor.base.legacy || editor.base.missing) return
    this.view.confirmDelete = true; this.emit()
  }
  cancelDelete() { if (!this.view.editor?.saving) { this.view.confirmDelete = false; this.emit() } }
  async deleteConfirmed() {
    const editor = this.view.editor
    if (!editor || editor.reading || !this.view.confirmDelete) return
    const target = this.editorTarget(editor)
    if (editor.refreshBeforeSave && !await this.readCurrent(editor)) return
    if (!this.sameEditor(editor) || this.editorTarget(editor) !== target || !this.view.confirmDelete) return
    const category = editor.kind === 'category'
    await this.commit(editor,category ? { id: editor.base.id, revision: editor.base.revision } : { file: editor.base.file, revision: editor.base.revision || 0 },category ? 'delete-empty-category' : 'delete-lora-file')
  }
  private commit(editor: Editor, body: Record<string, unknown>, operation: string): Promise<void> | undefined {
    if (!this.sameEditor(editor) || editor.saving || editor.coverBusy || editor.reading || this.isSyncing(editor) || !this.canWrite()) return
    this.clearFailedWrite(editor)
    editor.saving = true; editor.message = '正在保存…'; this.view.writeMessage = ''
    const previewCover = editor.coverData ? `preview:${crypto.randomUUID()}` : null
    if (previewCover) this.covers.set(previewCover, Promise.resolve(`data:image/png;base64,${editor.coverData}`))
    const work = new Promise<void>(resolve => {
      this.writeQueue.push({ editor: clone(editor), body: clone(body), operation, coverReady: false, optimistic: true, previewCover, resolve })
    })
    this.queryVersion++; this.view.requestBusy = false
    if (operation === 'delete-empty-category' && this.view.categoryId === editor.base.id) { this.view.categoryId = editor.base.parent || ''; this.view.offset = 0 }
    this.view.editor = null; this.view.confirmDelete = false; this.emit()
    this.drainWrites()
    return work
  }
  private cancelWrites() {
    for (const job of this.writeQueue) {
      job.resolve()
    }
    this.writeQueue = []; this.runningWrite = null
  }
  private drainWrites() {
    if (this.runningWrite || !this.canWrite()) return
    const job = this.writeQueue.shift()
    if (!job) return
    this.runningWrite = job
    void this.runWrite(job)
  }
  private applyLatest(editor: Editor, latest: LibraryRecord) {
    const values = valuesFor(editor.kind, latest)
    for (const key of Object.keys(editor.values)) {
      if (!editor.editedFields.includes(key)) editor.values[key] = values[key]
    }
    editor.base = clone(latest); editor.refreshBeforeSave = false
  }
  private mergeFailedWrite(editor: Editor, failed: Editor) {
    for (const field of failed.editedFields) {
      if (editor.editedFields.includes(field)) continue
      editor.values[field] = clone(failed.values[field])
      if (field === 'cover') editor.coverData = failed.coverData
      editor.editedFields.push(field)
    }
    editor.refreshBeforeSave = true; editor.message = failed.message
  }
  private async runWrite(job: WriteJob) {
    const { editor, body, operation } = job
    let deferred = false
    try {
      if (!this.same(editor.context)) return
      if (editor.coverData && !job.coverReady && !operation.startsWith('delete-')) {
        const response = await this.request('covers',{ body: { data: editor.coverData }, ...(this.scope === 'lora' ? {} : { confirmed: true }) })
        if (!this.same(editor.context)) return
        if (typeof response.result?.cover !== 'string' || !response.result.cover) throw failure('封面上传未返回引用，资料未保存。')
        body.cover = response.result.cover; job.coverReady = true
      }
      if (!this.same(editor.context)) return
      if (!this.canWrite()) { this.writeQueue.unshift(job); deferred = true; return }
      const response = await this.request(operation,{ body, confirmed: true })
      if (!this.same(editor.context)) return
      job.optimistic = false
      this.queryVersion++; this.view.requestBusy = false
      if (operation === 'delete-empty-category' && this.view.categoryId === editor.base.id) { this.view.categoryId = editor.base.parent || ''; this.view.offset = 0 }
      const current = this.view.editor
      const sameRecord = current && this.sameRecord(current, editor)
      if (operation.startsWith('delete-')) {
        if (editor.kind === 'category') this.view.categories = this.view.categories.filter(record => record.id !== editor.base.id)
        else {
          const remaining = this.view.items.filter(record => record.file !== editor.base.file)
          this.view.total = Math.max(0, this.view.total - (this.view.items.length - remaining.length)); this.view.items = remaining
        }
        if (sameRecord) { this.view.editor = null; this.view.confirmDelete = false }
      } else if (typeof response.result?.id === 'string' && typeof response.result?.revision === 'number') {
        const latest = response.result as LibraryRecord
        if (editor.kind === 'category') this.view.categories = [...this.view.categories.filter(record => record.id !== latest.id), clone(latest)]
        else this.view.items = this.view.items.map(record => record.id === editor.base.id || record.file === editor.base.file || record.id === latest.id || record.file === latest.file ? clone(latest) : record)
        if (sameRecord) { this.applyLatest(current, latest); current.message = '保存已完成，可继续修改并保存。' }
      } else if (sameRecord) {
        current.refreshBeforeSave = true; current.message = '保存已完成，可继续修改并保存。'
      }
      if (this.active) void this.refreshAfterWrite(editor.context)
    } catch (error) {
      if (!this.same(editor.context)) return
      job.optimistic = false
      const e = errorOf(error)
      if (['bridge','bridge_error','timeout','identity','identity_mismatch','environment_mismatch','server_running','offline_unproven','service_missing','service_upgrade_required','connection_error'].includes(e.code || '')) this.view.connected = false
      const message = `${operation.startsWith('delete-') ? '删除' : '保存'}失败（${editor.values.name}）：${e.message}`
      this.view.writeMessage = message
      const failed = { ...clone(editor), saving: false, reading: false, refreshBeforeSave: true, message }
      this.failedWrites.set(editor.key, failed)
      if (!this.view.editor) this.view.editor = clone(failed)
      else if (this.sameRecord(this.view.editor, editor)) this.mergeFailedWrite(this.view.editor, failed)
    } finally {
      if (!deferred) job.resolve()
      if (this.runningWrite === job) { this.runningWrite = null; this.emit(); this.drainWrites() }
    }
  }
  private async refreshAfterWrite(context: Context) {
    if (this.connecting) await this.connecting
    if (this.active && this.same(context)) await this.refresh()
  }
  private async readCurrent(editor: Editor): Promise<boolean> {
    const target = this.editorTarget(editor), base = clone(editor.base), kind = editor.kind
    editor.reading = true; editor.message = '正在保存…'; this.emit()
    try {
      let latest: LibraryRecord | undefined
      for (let offset = 0; offset < 100000; offset += 200) {
        const response = await this.request('library',{ query: { category: '', q: '', offset, limit: 200, refresh: true } })
        if (!this.sameEditor(editor) || this.editorTarget(editor) !== target) return false
        if (!Array.isArray(response.result?.items) || !Array.isArray(response.result?.categories)) throw failure('资料库返回格式不完整。')
        if (kind === 'category') { latest = response.result.categories.find((c: LibraryRecord) => c.id === base.id); break }
        latest = response.result.items.find((r: LibraryRecord) => r.id === base.id || r.file === base.file)
        if (latest || offset + 200 >= response.result.total) break
      }
      if (!latest && kind === 'category' && base.revision === 0) latest = { ...base, revision: 0 }
      if (!latest) throw failure('原记录已不存在或已改名，请重新打开记录或人工重新关联。')
      this.applyLatest(editor, latest)
      return true
    } catch (error) {
      if (this.sameEditor(editor)) editor.message = `保存失败：${errorOf(error).message}`
      return false
    } finally { if (this.sameEditor(editor)) { editor.reading = false; this.emit() } }
  }
  openRelink() {
    const editor = this.view.editor
    if (!editor || editor.kind !== 'lora' || !this.supportsRelink || editor.saving || editor.coverBusy || editor.reading || this.isSyncing(editor)) return
    editor.relink = { query: '', offset: 0, limit: 24, total: 0, version: 0, busy: false, items: [], message: '' }
    this.emit(); void this.searchRelink()
  }
  async searchRelink(query?: string, direction = 0) {
    const editor = this.view.editor, search = editor?.relink
    if (!editor || !search || editor.saving || editor.reading) return
    if (query !== undefined) { search.query = query.slice(0,200); search.offset = 0 }
    else search.offset = Math.max(0,search.offset + direction*search.limit)
    const version = ++search.version
    search.busy = true; search.items = []; search.message = '正在搜索当前资料库…'
    this.emit()
    try {
      const response = await this.request('library',{ query: { category: '', q: search.query.trim(), offset: search.offset, limit: 24, refresh: true } })
      if (!this.sameEditor(editor) || editor.relink !== search || version !== search.version) return
      if (!Array.isArray(response.result?.items)) throw failure('资料库返回格式不完整。')
      search.items = response.result.items.filter((r: LibraryRecord) => r.id && r.file)
      search.total = Math.max(0,Number(response.result.total) || 0); search.limit = Math.max(1,Number(response.result.limit) || 24); search.offset = Math.max(0,Number(response.result.offset) || 0)
      search.message = `共 ${search.total} 个结果 · 第 ${Math.floor(search.offset/search.limit)+1} 页。请选择并核对，系统不会自动匹配。`
    } catch (error) { if (this.sameEditor(editor) && editor.relink === search && search.version === version) search.message = `搜索失败：${errorOf(error).message} 请点击“搜索 / 重试”。` }
    finally { if (this.sameEditor(editor) && editor.relink === search && search.version === version) { search.busy = false; this.emit() } }
  }
  chooseRelink(record: LibraryRecord) {
    const editor = this.view.editor
    if (!editor?.relink || editor.saving || editor.coverBusy || editor.reading || this.isSyncing({ ...editor, base: record, key: `lora:${record.id || record.file}` })) return
    this.clearFailedWrite(editor)
    this.applyLatest(editor, record); editor.key = `lora:${record.id || record.file}`; editor.relink = null
    editor.message = '已选择关联记录，点击保存后写入。'
    this.emit()
  }
  cancelRelink() {
    const editor = this.view.editor
    if (!editor || editor.saving || editor.reading) return
    editor.relink = null
    editor.message = '已取消重新关联。'
    this.emit()
  }
  async previewOrganize() {
    if (!this.canWrite() || this.view.editor || this.view.organize?.busy || this.runningWrite || this.writeQueue.length) return
    const planView: NonNullable<View['organize']> = { plan: null, context: this.context(), busy: true, uncertain: false, message: '正在读取本地整理预览…' }
    this.view.organize = planView; this.emit()
    try {
      const response = await this.request('organize-preview',{ body: {}, confirmed: true })
      if (this.view.organize !== planView || !this.same(planView.context)) return
      if (!Array.isArray(response.result?.items)) throw failure('整理预览格式不完整。')
      planView.plan = response.result as OrganizePlan
      planView.message = '请逐项核对源路径、目标路径及附件。确认后才执行整理；文件变化时须重新预览。'
    } catch (error) { if (this.view.organize === planView) planView.message = `无法预览：${errorOf(error).message}` }
    finally { if (this.view.organize === planView) { planView.busy = false; this.emit() } }
  }
  closeOrganize() { if (!this.view.organize?.busy) { this.view.organize = null; this.emit() } }
  async organizeConfirmed() {
    const organize = this.view.organize
    if (!organize?.plan?.token || organize.busy || organize.uncertain || !this.same(organize.context) || !this.canWrite() || organize.plan.items.some(i => i.status === 'blocked')) return
    organize.busy = true; organize.message = '正在整理，请等待完成。'; this.emit()
    try {
      const response = await this.request('organize',{ body: { token: organize.plan.token }, confirmed: true })
      if (this.view.organize !== organize || !this.same(organize.context)) return
      organize.plan = null; organize.message = `整理完成，共 ${Number(response.result?.count) || 0} 个 LoRA。`
    } catch (error) {
      if (this.view.organize !== organize) return
      organize.uncertain = true; organize.plan = null
      organize.message = `整理未确认完成：${errorOf(error).message} 不会自动重试；请关闭后刷新资料库并重新预览核对。`
    } finally {
      if (this.view.organize === organize) { organize.busy = false; this.emit(); if (this.active) void this.refresh() }
    }
  }
}
