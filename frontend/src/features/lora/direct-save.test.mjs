import test from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { stripTypeScriptTypes } from 'node:module'

const source = readFileSync(new URL('./controller.ts', import.meta.url), 'utf8')
const js = stripTypeScriptTypes(source, { mode: 'transform' })
const { LoraController } = await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`)
const identity = { comfyPath: 'X:/isolated/ComfyUI', userDirectory: 'X:/isolated/user', userId: 'default', libraryPath: 'X:/isolated/library', roots: ['X:/isolated/loras'], capabilities: { crossProcessLock: true } }
const record = { id: 'a.safetensors', file: 'a.safetensors', name: '原资料', notes: '', trigger: '', categories: [], cover: null, revision: 2, strength_model: 0.7, strength_clip: 0.8 }
const tick = () => new Promise(resolve => setTimeout(resolve, 0))

function setup(testContext, timeout = 1000) {
  const sent = []
  const controller = new LoraController((command, payload) => { sent.push({ command, ...payload }); return true }, timeout)
  testContext.after(() => controller.dispose())
  controller.setEnvironment('env-a', 'config-a')
  function reply(job, result = {}, extra = {}) {
    controller.receive({ type: 'lora.result', requestId: job.requestId, environmentId: job.environmentId, ok: true, mode: 'offline', identity, result, ...extra })
  }
  async function connect() {
    const work = controller.refresh(true)
    reply(sent.at(-1), identity)
    await tick()
    reply(sent.at(-1), { items: [record], categories: [], total: 1, offset: 0, limit: 24 })
    await work
  }
  return { controller, sent, reply, connect }
}

test('creation and deletion change the list before persistence replies', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.createCategory(); controller.updateValues({ name: '响应分类' })
  const created = { ...controller.getSnapshot().editor.base, name: '响应分类', revision: 1 }
  const save = controller.save(), saving = sent.at(-1)
  assert.match(controller.syncingMessage(), /正在创建分类.*响应分类/)
  assert.equal(controller.getSnapshot().categories.length, 1)
  assert.equal(controller.getSnapshot().categories[0].name, '响应分类')
  reply(saving, created); await save
  assert.equal(controller.syncingMessage(), '')
  controller.openEditor('category', created); controller.askDelete()
  const remove = controller.deleteConfirmed(), deleting = sent.at(-1)
  assert.match(controller.syncingMessage(), /正在删除分类.*响应分类/)
  assert.equal(controller.getSnapshot().categories.length, 0)
  reply(deleting, { deleted: created.id }); await remove
  assert.equal(controller.syncingMessage(), '')
  assert.equal(controller.getSnapshot().categories.length, 0)
})

test('a pending model deletion stays hidden across refreshes and updates the visible count', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.askDelete(); controller.cancelDelete()
  assert.equal(controller.getSnapshot().items.length, 1)
  controller.askDelete()
  const removing = controller.deleteConfirmed(), mutation = sent.at(-1)
  assert.equal(controller.getSnapshot().items.length, 0)
  assert.equal(controller.getSnapshot().total, 0)
  const reading = controller.loadLibrary()
  reply(sent.at(-1), { items: [record], categories: [], total: 1, offset: 0, limit: 24 }); await reading
  assert.equal(controller.getSnapshot().items.length, 0)
  assert.equal(controller.getSnapshot().total, 0)
  reply(mutation, {}); await removing
  assert.equal(controller.getSnapshot().items.length, 0)
  assert.equal(controller.getSnapshot().total, 0)
})

test('pending categories survive fresh snapshots and appear in queue order', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.createCategory(); controller.updateValues({ name: '第一分类' })
  const firstBase = structuredClone(controller.getSnapshot().editor.base)
  const first = controller.save(), mutation = sent.at(-1)
  controller.createCategory(); controller.updateValues({ name: '第二分类' })
  const secondBase = structuredClone(controller.getSnapshot().editor.base)
  const second = controller.save()
  assert.deepEqual(controller.getSnapshot().categories.map(entry => entry.name), ['第一分类', '第二分类'])
  const reading = controller.loadLibrary()
  reply(sent.at(-1), { items: [record], categories: [], total: 1, offset: 0, limit: 24 }); await reading
  assert.deepEqual(controller.getSnapshot().categories.map(entry => entry.name), ['第一分类', '第二分类'])
  reply(mutation, { ...firstBase, name: '第一分类', revision: 1 }); await first; await tick()
  assert.deepEqual(controller.getSnapshot().categories.map(entry => entry.name), ['第一分类', '第二分类'])
  assert.equal(controller.getSnapshot().categories[0].revision, 1)
  reply(sent.at(-1), { ...secondBase, name: '第二分类', revision: 1 }); await second
  assert.equal(new Set(controller.getSnapshot().categories.map(entry => entry.id)).size, 2)
})

test('a new category can be opened and given a child while its directory is being created', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.createCategory(); controller.updateValues({ name: '父分类' })
  const parent = { ...controller.getSnapshot().editor.base, name: '父分类', revision: 1 }
  const creating = controller.save(), mutation = sent.at(-1)
  controller.selectFilter('categories', parent.id)
  const count = sent.length
  await controller.loadLibrary()
  assert.equal(sent.length, count, 'do not query an unsaved directory')
  assert.equal(controller.getSnapshot().categoryId, parent.id)
  controller.createCategory(); controller.updateValues({ name: '子分类' })
  assert.equal(controller.getSnapshot().editor.values.parent, parent.id)
  const child = { ...controller.getSnapshot().editor.base, name: '子分类', revision: 1 }
  const creatingChild = controller.save()
  assert.equal(controller.getSnapshot().categories.length, 2)
  reply(mutation, parent); await creating; await tick()
  const childWrite = sent.at(-1)
  assert.equal(childWrite.operation, 'category')
  assert.equal(childWrite.body.parent, parent.id)
  reply(childWrite, child); await creatingChild
})

test('only a rejected operation is removed from the immediate list', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.createCategory(); controller.updateValues({ name: '被拒绝的分类' })
  const first = controller.save(), mutation = sent.at(-1)
  controller.createCategory(); controller.updateValues({ name: '保留的分类' })
  const secondBase = structuredClone(controller.getSnapshot().editor.base)
  const second = controller.save()
  assert.equal(controller.getSnapshot().categories.length, 2)
  reply(mutation, {}, { ok: false, mode: 'conflict', error: '已有同名目录' }); await first; await tick()
  assert.deepEqual(controller.getSnapshot().categories.map(entry => entry.name), ['保留的分类'])
  reply(sent.at(-1), { ...secondBase, name: '保留的分类', revision: 1 }); await second
})

test('reconnecting inside a new category resumes its queued directory creation', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.createCategory(); controller.updateValues({ name: '第一分类' })
  const first = controller.save(), firstWrite = sent.at(-1)
  controller.createCategory(); controller.updateValues({ name: '第二分类' })
  const secondBase = structuredClone(controller.getSnapshot().editor.base)
  const second = controller.save()
  controller.selectFilter('categories', secondBase.id)
  reply(firstWrite, {}, { ok: false, mode: 'error', code: 'CONNECTION_ERROR', error: '连接断开' })
  await first
  const reconnecting = controller.refresh(true)
  reply(sent.at(-1), identity); await reconnecting; await tick()
  const resumed = sent.at(-1)
  assert.equal(resumed.operation, 'category')
  assert.equal(resumed.body.id, secondBase.id)
  assert.equal(controller.getSnapshot().categoryId, secondBase.id)
  reply(resumed, { ...secondBase, name: '第二分类', revision: 1 }); await second
})

test('edited names and local covers appear immediately without waiting for upload', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.updateValues({ name: '立即显示的名字' })
  controller.getSnapshot().editor.coverData = 'cG5n'
  const saving = controller.save(), upload = sent.at(-1)
  const preview = controller.getSnapshot().items[0]
  assert.equal(preview.name, '立即显示的名字')
  assert.equal(await controller.cover(preview.cover), 'data:image/png;base64,cG5n')
  assert.equal(sent.at(-1), upload)
  reply(upload, { cover: 'saved.png' }); await tick()
  assert.equal(sent.at(-1).body.cover, 'saved.png')
  reply(sent.at(-1), { ...record, name: preview.name, cover: 'saved.png', revision: 3 }); await saving
  assert.equal(controller.getSnapshot().items[0].cover, 'saved.png')
})

test('a renamed model keeps its immediate card when the service returns its new file key', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.updateValues({ name: '新模型名' })
  const saving = controller.save()
  assert.equal(controller.getSnapshot().items[0].name, '新模型名')
  reply(sent.at(-1), { ...record, id: '新模型名/新模型名.safetensors', file: '新模型名/新模型名.safetensors', name: '新模型名', revision: 3 })
  await saving
  assert.equal(controller.getSnapshot().items[0].name, '新模型名')
  assert.equal(controller.getSnapshot().items[0].file, '新模型名/新模型名.safetensors')
})

for (const deleting of [false, true]) test(`late refresh cannot undo a confirmed category ${deleting ? 'deletion' : 'creation'}`, async testContext => {
  const { controller, sent, reply, connect } = setup(testContext, 3000)
  await connect()
  controller.createCategory(); controller.updateValues({ name: '响应分类' })
  const created = { ...controller.getSnapshot().editor.base, name: '响应分类', revision: 1 }
  if (deleting) {
    const save = controller.save()
    reply(sent.at(-1), created); await save
    controller.openEditor('category', created); controller.askDelete()
  }
  controller.setActive(true)
  const refreshing = controller.refresh(), stale = sent.at(-1)
  const writing = deleting ? controller.deleteConfirmed() : controller.save(), mutation = sent.at(-1)
  reply(mutation, deleting ? { deleted: created.id } : created); await writing
  const categories = () => controller.getSnapshot().categories.map(record => record.id)
  assert.deepEqual(categories(), deleting ? [] : [created.id])
  reply(stale, { items: [record], categories: deleting ? [created] : [], total: 1, offset: 0, limit: 24 })
  await refreshing; await tick()
  assert.deepEqual(categories(), deleting ? [] : [created.id])
  const latest = sent.at(-1)
  assert.equal(latest.operation, 'library')
  assert.notEqual(latest.requestId, stale.requestId, 'a fresh read follows an obsolete in-flight refresh')
  reply(latest, { items: [record], categories: deleting ? [] : [created], total: 1, offset: 0, limit: 24 })
  await tick()
  assert.equal(controller.getSnapshot().requestBusy, false)
})

test('closing an unsaved LoRA form discards edits and never restores a local draft', async testContext => {
  const { controller, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record)
  controller.updateValues({ name: '未保存名称', notes: '未保存备注' })
  controller.closeEditor()
  controller.openEditor('lora', record)
  assert.equal(controller.getSnapshot().editor.values.name, record.name)
  assert.equal(controller.getSnapshot().editor.values.notes, record.notes)
})

test('cancelling a new category opens a fresh empty form next time', async testContext => {
  const { controller, connect } = setup(testContext)
  await connect()
  controller.createCategory()
  const previousId = controller.getSnapshot().editor.base.id
  controller.updateValues({ name: '取消的分类' })
  controller.closeEditor()
  controller.createCategory()
  assert.equal(controller.getSnapshot().editor.values.name, '')
  assert.notEqual(controller.getSnapshot().editor.base.id, previousId)
})

test('same-record background completion never asks for review before the next save', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record)
  controller.updateValues({ name: '第一次保存' })
  const first = controller.save(), job = sent.at(-1)
  controller.openEditor('lora', record)
  controller.updateValues({ notes: '继续编辑' })
  reply(job, { ...record, name: '第一次保存', revision: 3 })
  await first
  assert.doesNotMatch(controller.getSnapshot().editor.message, /草稿|复核/)
  assert.equal(controller.getSnapshot().editor.base.revision, 3)
  const second = controller.save(), next = sent.at(-1)
  assert.equal(next.operation, 'lora')
  assert.equal(next.body.notes, '继续编辑')
  assert.equal(next.body.revision, 3)
  reply(next, { ...record, revision: 4 })
  await second
})

test('editing and saving never reads or writes legacy local storage', async testContext => {
  const previous = Object.getOwnPropertyDescriptor(globalThis, 'localStorage')
  let accesses = 0
  Object.defineProperty(globalThis, 'localStorage', { configurable: true, get() { accesses++; throw new Error('storage must not be accessed') } })
  testContext.after(() => {
    if (previous) Object.defineProperty(globalThis, 'localStorage', previous)
    else delete globalThis.localStorage
  })
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.updateValues({ notes: '直接提交' })
  const work = controller.save()
  reply(sent.at(-1), { ...record, notes: '直接提交', revision: 3 }); await work
  controller.openEditor('lora', record); controller.closeEditor()
  controller.setEnvironment('env-b', 'config-b')
  assert.equal(accesses, 0)
})

test('conflict needs only another save click and automatically refreshes the revision', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.updateValues({ notes: '我的备注' })
  const first = controller.save(), initial = sent.at(-1)
  reply(initial, {}, { ok: false, mode: 'conflict', error: '版本变化' }); await first
  assert.equal(controller.getSnapshot().editor.values.notes, '我的备注')
  assert.doesNotMatch(controller.getSnapshot().editor.message, /草稿|复核/)
  assert.equal(sent.filter(job => job.operation === 'lora').length, 1)
  const second = controller.save()
  assert.equal(sent.at(-1).operation, 'library')
  reply(sent.at(-1), { items: [{ ...record, revision: 5, name: '远端名称', trigger: 'remote' }], categories: [], total: 1 })
  await tick()
  const retried = sent.at(-1)
  assert.equal(retried.operation, 'lora')
  assert.equal(retried.body.revision, 5)
  assert.equal(retried.body.notes, '我的备注')
  assert.equal(retried.body.name, '远端名称')
  assert.equal(retried.body.trigger, 'remote')
  reply(retried, { ...record, revision: 6 }); await second
})

test('retry preserves deliberately cleared values instead of merging them away', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.updateValues({ notes: '第一次备注' })
  const first = controller.save(), initial = sent.at(-1)
  controller.openEditor('lora', record)
  controller.updateValues({ notes: '中间备注' }); controller.updateValues({ notes: '' })
  reply(initial, { ...record, notes: '第一次备注', trigger: '未修改的触发词', revision: 3 }); await first
  assert.equal(controller.getSnapshot().editor.values.notes, '')
  assert.equal(controller.getSnapshot().editor.values.trigger, '未修改的触发词')
  const second = controller.save(), retried = sent.at(-1)
  assert.equal(retried.body.notes, '')
  assert.equal(retried.body.revision, 3)
  reply(retried, { ...record, revision: 4 }); await second
})

test('category completion preserves an explicitly restored name and removed cover', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  const category = { id: 'category', name: '原分类', revision: 3, cover: null, scope: 'lora', parent: null }
  controller.openEditor('category', category); controller.updateValues({ name: '第一版分类', cover: 'old.png' })
  const first = controller.save(), initial = sent.at(-1)
  controller.openEditor('category', category); controller.updateValues({ name: '原分类' }); controller.clearCover()
  reply(initial, { ...category, name: '第一版分类', cover: 'old.png', parent: 'parent', revision: 4 }); await first
  const second = controller.save(), retried = sent.at(-1)
  assert.equal(retried.body.name, '原分类')
  assert.equal(retried.body.cover, null)
  assert.equal(retried.body.parent, 'parent')
  assert.equal(retried.body.revision, 4)
  reply(retried, { ...category, revision: 5 }); await second
})

for (const alreadyCreated of [true, false]) {
  test(`lost category response retries with its original ID; created=${alreadyCreated}`, async testContext => {
    const { controller, sent, reply, connect } = setup(testContext)
    await connect()
    controller.createCategory(); controller.updateValues({ name: '新分类' })
    const id = controller.getSnapshot().editor.base.id
    const first = controller.save()
    reply(sent.at(-1), {}, { ok: false, mode: 'error', code: 'STORAGE_ERROR', error: '响应丢失' }); await first
    const second = controller.save()
    const latest = { id, name: '新分类', revision: 1, scope: 'lora' }
    reply(sent.at(-1), { items: [], categories: alreadyCreated ? [latest] : [], total: 0 })
    await tick()
    const retried = sent.at(-1)
    assert.equal(retried.operation, 'category')
    assert.equal(retried.body.id, id)
    assert.equal(retried.body.revision, alreadyCreated ? 1 : 0)
    reply(retried, { ...latest, revision: alreadyCreated ? 2 : 1 }); await second
  })
}

test('failed authority read leaves the form editable and sends no mutation', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.updateValues({ notes: '不丢输入' })
  const first = controller.save()
  reply(sent.at(-1), {}, { ok: false, mode: 'conflict', error: '版本变化' }); await first
  const second = controller.save()
  reply(sent.at(-1), { invalid: true }); await second
  assert.equal(sent.filter(job => job.operation === 'lora').length, 1)
  assert.equal(controller.getSnapshot().editor.reading, false)
  assert.equal(controller.getSnapshot().editor.values.notes, '不丢输入')
  assert.match(controller.getSnapshot().editor.message, /保存失败/)
})

test('closing the form during retry cannot save or reopen it when the read completes', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record)
  const first = controller.save()
  reply(sent.at(-1), {}, { ok: false, mode: 'conflict', error: '版本变化' }); await first
  const second = controller.save(), read = sent.at(-1)
  controller.closeEditor()
  reply(read, { items: [{ ...record, revision: 3 }], categories: [], total: 1 }); await second
  assert.equal(controller.getSnapshot().editor, null)
  assert.equal(sent.filter(job => job.operation === 'lora').length, 1)
})

test('timeouts and late success never trigger automatic writes or review', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext, 80)
  await connect()
  controller.openEditor('lora', record)
  const work = controller.save(), job = sent.at(-1)
  await work
  assert.equal(controller.getSnapshot().connected, false)
  reply(job, { ...record, revision: 3 })
  assert.equal(sent.filter(request => request.operation === 'lora').length, 1)
  assert.doesNotMatch(controller.getSnapshot().editor.message, /草稿|复核/)
})

test('cancelling deletion during automatic version read prevents the deletion', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.askDelete()
  const first = controller.deleteConfirmed()
  reply(sent.at(-1), {}, { ok: false, mode: 'conflict', error: '版本变化' }); await first
  controller.askDelete()
  const second = controller.deleteConfirmed(), read = sent.at(-1)
  assert.equal(read.operation, 'library')
  controller.cancelDelete()
  reply(read, { items: [{ ...record, revision: 3 }], categories: [], total: 1 }); await second
  assert.equal(sent.filter(job => job.operation === 'delete-lora-file').length, 1)
})

test('relink cannot redirect a save while its current revision is being read', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.updateValues({ notes: '只写入原记录' })
  const first = controller.save()
  reply(sent.at(-1), {}, { ok: false, mode: 'conflict', error: '版本变化' }); await first
  controller.openRelink()
  const target = { ...record, id: 'b', file: 'b.safetensors', revision: 8 }
  reply(sent.at(-1), { items: [target], categories: [], total: 1 }); await tick()
  const second = controller.save(), read = sent.at(-1)
  controller.chooseRelink(target)
  reply(read, { items: [{ ...record, revision: 3 }, target], categories: [], total: 2 }); await tick()
  const mutation = sent.at(-1)
  assert.equal(mutation.operation, 'lora')
  assert.equal(mutation.body.file, record.file)
  assert.equal(mutation.body.id, record.id)
  assert.equal(mutation.body.revision, 3)
  reply(mutation, { ...record, revision: 4 }); await second
})

test('failed submitted values remain retryable after an unrelated form is cancelled', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.updateValues({ notes: '已提交但失败的内容' })
  const first = controller.save()
  controller.openEditor('lora', { ...record, id: 'b', file: 'b.safetensors' })
  controller.updateValues({ notes: '取消的未提交内容' })
  reply(sent.at(-1), {}, { ok: false, mode: 'error', code: 'INVALID', error: '拒绝保存' }); await first
  controller.closeEditor()
  controller.openEditor('lora', record)
  assert.equal(controller.getSnapshot().editor.values.notes, '已提交但失败的内容')
  const second = controller.save()
  assert.equal(sent.at(-1).operation, 'library')
  reply(sent.at(-1), { items: [record], categories: [], total: 1 }); await tick()
  assert.equal(sent.at(-1).body.notes, '已提交但失败的内容')
  reply(sent.at(-1), { ...record, revision: 3 }); await second
})

test('a reopened form merges failed submitted fields while preserving newer explicit changes', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.updateValues({ notes: '第一次已提交内容', name: '第一次名称' })
  const first = controller.save(), original = sent.at(-1)
  controller.openEditor('lora', record); controller.updateValues({ trigger: 'new-trigger', name: '后续名称' })
  reply(original, {}, { ok: false, mode: 'conflict', error: '版本变化' }); await first
  const second = controller.save()
  reply(sent.at(-1), { items: [{ ...record, revision: 3 }], categories: [], total: 1 }); await tick()
  assert.equal(sent.at(-1).body.notes, '第一次已提交内容')
  assert.equal(sent.at(-1).body.name, '后续名称')
  assert.equal(sent.at(-1).body.trigger, 'new-trigger')
  reply(sent.at(-1), { ...record, revision: 4 }); await second
})

test('explicitly cancelling a failed form abandons its submitted input', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.updateValues({ notes: '明确取消' })
  const work = controller.save()
  reply(sent.at(-1), {}, { ok: false, mode: 'error', code: 'INVALID', error: '拒绝保存' }); await work
  controller.closeEditor(); controller.openEditor('lora', record)
  assert.equal(controller.getSnapshot().editor.values.notes, '')
})
