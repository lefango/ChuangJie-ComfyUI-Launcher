import test from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { stripTypeScriptTypes } from 'node:module'

const source = readFileSync(new URL('./controller.ts', import.meta.url), 'utf8')
const js = stripTypeScriptTypes(source, { mode: 'transform' })
const { LoraController } = await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`)
const identity = { comfyPath: 'X:/isolated/ComfyUI', userDirectory: 'X:/isolated/user', userId: 'default', libraryPath: 'X:/isolated/library', roots: ['X:/isolated/loras'], capabilities: { crossProcessLock: true } }
const record = { id: 'a.safetensors', file: 'a.safetensors', name: '原资料', notes: '', trigger: '', categories: [], cover: null, revision: 2, strength_model: 0.7, strength_clip: 0.8 }
const other = { ...record, id: 'b', file: 'b.safetensors' }
const tick = () => new Promise(resolve => setTimeout(resolve, 0))
function setup(testContext, timeout = 1000) {
  const sent = []
  const controller = new LoraController((command, payload) => { sent.push({ command, ...payload }); return true }, timeout)
  testContext.after(() => controller.dispose())
  controller.setEnvironment('env-a', 'config-a')
  function reply(job, result = {}, extra = {}) {
    controller.receive({ type: 'lora.result', requestId: job.requestId, environmentId: job.environmentId, ok: true, mode: 'offline', identity, result, ...extra })
  }
  async function connect(currentIdentity = identity) {
    const work = controller.refresh(true)
    reply(sent.at(-1), currentIdentity, { identity: currentIdentity })
    await tick()
    reply(sent.at(-1), { items: [record], categories: [], total: 1, offset: 0, limit: 24 }, { identity: currentIdentity })
    await work
  }
  return { controller, sent, reply, connect }
}

test('wrong environments and late responses cannot settle a request', async testContext => {
  const { controller, sent, reply } = setup(testContext)
  const work = controller.request('describe'), job = sent.at(-1)
  assert.match(job.requestId, /^lora-/)
  reply({ ...job, environmentId: 'other' })
  controller.setEnvironment('env-b', 'config-b')
  await assert.rejects(work, error => error.code === 'switched')
  reply(job)
  assert.equal(controller.getSnapshot().connected, false)
})

test('plain save submits once and preserves identity, revision, categories and strengths', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.openEditor('lora', record); controller.updateValues({ name: '修改资料', categories: ['unknown-category'] })
  const work = controller.save(), job = sent.at(-1)
  assert.equal(controller.getSnapshot().editor, null)
  assert.equal(job.operation, 'lora')
  assert.equal(job.confirmed, true)
  assert.deepEqual(job.expectedIdentity, identity)
  assert.equal(job.body.revision, 2)
  assert.equal(job.body.strength_model, .7)
  assert.equal(job.body.strength_clip, .8)
  assert.deepEqual(job.body.categories, ['unknown-category'])
  reply(job, { ...record, name: '修改资料', revision: 3 }); await work
  assert.equal(controller.getSnapshot().items[0].revision, 3)
  assert.equal(controller.getSnapshot().editor, null)
})

test('blank names cannot submit', async testContext => {
  const { controller, sent, connect } = setup(testContext); await connect()
  controller.createCategory(); controller.updateValues({ name: '  ' })
  const count = sent.length
  await controller.save()
  assert.equal(sent.length, count)
  assert.match(controller.getSnapshot().editor.message, /请填写名称/)
})

test('read-only capability and host tasks block writes', async testContext => {
  const { controller, sent, connect } = setup(testContext)
  await connect({ ...identity, capabilities: { crossProcessLock: false } })
  controller.openEditor('lora', record)
  let count = sent.length
  await controller.save(); assert.equal(sent.length, count)
  await connect()
  controller.openEditor('lora', record)
  controller.setHostBlocked(true); count = sent.length
  await controller.save(); assert.equal(sent.length, count)
  controller.setHostBlocked(false); assert.equal(controller.canWrite(), true)
})

test('delete requires confirmation and sends the original path and revision once', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record); controller.updateValues({ name: '未保存名称' })
  const count = sent.length
  await controller.deleteConfirmed(); assert.equal(sent.length, count)
  controller.askDelete(); controller.cancelDelete()
  assert.equal(controller.getSnapshot().editor.values.name, '未保存名称')
  await controller.deleteConfirmed(); assert.equal(sent.length, count)
  controller.askDelete()
  const work = controller.deleteConfirmed(), job = sent.at(-1)
  assert.equal(job.operation, 'delete-lora-file')
  assert.deepEqual(job.body, { file: record.file, revision: 2 })
  await controller.deleteConfirmed(); assert.equal(sent.length, count + 1)
  reply(job); await work
  assert.equal(controller.getSnapshot().editor, null)
})

test('legacy and missing files and new categories cannot open delete confirmation', async testContext => {
  const { controller, connect } = setup(testContext); await connect()
  for (const extra of [{ legacy: true }, { missing: true }]) {
    controller.openEditor('lora', { ...record, ...extra }); controller.askDelete()
    assert.equal(controller.getSnapshot().confirmDelete, false)
  }
  controller.createCategory(); controller.askDelete()
  assert.equal(controller.getSnapshot().confirmDelete, false)
})

test('newest library response wins across search changes', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  const first = controller.loadLibrary(), stale = sent.at(-1)
  controller.setQuery('newest')
  const second = controller.loadLibrary(), current = sent.at(-1)
  assert.equal(current.query.q, 'newest')
  reply(current, { items: [{ ...record, name: 'newest' }], categories: [], total: 1, offset: 0, limit: 24 }); await second
  reply(stale, { items: [{ ...record, name: 'stale' }], categories: [], total: 1, offset: 0, limit: 24 }); await first
  assert.equal(controller.getSnapshot().items[0].name, 'newest')
  assert.equal(controller.getSnapshot().requestBusy, false)
})

test('deleted categories return to surviving parents and last-page deletion clamps offset', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  const parent = { id: 'parent', name: '父', revision: 1, scope: 'lora' }
  const child = { id: 'child', name: '子', revision: 1, scope: 'lora', parent: 'parent' }
  let work = controller.loadLibrary()
  reply(sent.at(-1), { items: [], categories: [parent, child], total: 0, offset: 0, limit: 24 }); await work
  controller.selectFilter('categories', 'child'); work = controller.loadLibrary()
  reply(sent.at(-1), { items: [], categories: [parent], total: 0, offset: 0, limit: 24 }); await tick()
  assert.equal(sent.at(-1).query.category, 'parent')
  reply(sent.at(-1), { items: [], categories: [parent], total: 0, offset: 0, limit: 24 }); await work
  controller.selectFilter('categories'); controller.page(1); work = controller.loadLibrary()
  reply(sent.at(-1), { items: [], categories: [parent], total: 1, offset: 24, limit: 24 }); await tick()
  assert.equal(sent.at(-1).query.offset, 0)
  reply(sent.at(-1), { items: [record], categories: [parent], total: 1, offset: 0, limit: 24 }); await work
  assert.equal(controller.getSnapshot().offset, 0)
})

test('relink selection submits only on save and uses target strengths and revision', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record); controller.updateValues({ notes: '保留备注' }); controller.openRelink()
  const target = { ...other, revision: 9, strength_model: .4, strength_clip: .5 }
  reply(sent.at(-1), { items: [target], total: 1, offset: 0, limit: 24 }); await tick()
  const count = sent.length
  controller.chooseRelink(target)
  assert.equal(sent.length, count)
  assert.equal(controller.getSnapshot().editor.values.notes, '保留备注')
  const work = controller.save(), job = sent.at(-1)
  assert.equal(job.body.file, target.file); assert.equal(job.body.revision, 9)
  assert.equal(job.body.strength_model, .4); assert.equal(job.body.strength_clip, .5)
  reply(job, { ...target, revision: 10 }); await work
})

test('background save leaves search, paging and another editor usable', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record)
  const work = controller.save(), job = sent.at(-1)
  assert.equal(controller.getSnapshot().editor, null)
  controller.setQuery('other'); controller.page(1)
  assert.equal(controller.getSnapshot().query, 'other'); assert.equal(controller.getSnapshot().offset, 24)
  controller.openEditor('lora', other); controller.updateValues({ notes: '新弹窗内容' })
  const current = controller.getSnapshot().editor
  reply(job, { ...record, revision: 3 }); await work
  assert.equal(controller.getSnapshot().editor, current)
  assert.equal(current.values.notes, '新弹窗内容')
})

test('deletion completion cannot close a later confirmation for another record', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record); controller.askDelete()
  const work = controller.deleteConfirmed(), job = sent.at(-1)
  controller.openEditor('lora', other); controller.askDelete()
  const current = controller.getSnapshot().editor
  reply(job); await work
  assert.equal(controller.getSnapshot().editor, current)
  assert.equal(controller.getSnapshot().confirmDelete, true)
})

test('different records save in FIFO order', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record)
  const first = controller.save(), job = sent.at(-1)
  controller.openEditor('lora', other)
  const second = controller.save()
  assert.equal(sent.filter(request => request.operation === 'lora').length, 1)
  reply(job, { ...record, revision: 3 }); await first; await tick()
  assert.equal(sent.at(-1).body.file, other.file)
  reply(sent.at(-1), { ...other, revision: 3 }); await second
})

test('background rejection reports errors without replacing an unrelated form', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record)
  const work = controller.save(), job = sent.at(-1)
  controller.openEditor('lora', other); controller.updateValues({ notes: '保留当前输入' })
  const current = controller.getSnapshot().editor
  reply(job, {}, { ok: false, mode: 'error', code: 'INVALID', error: '拒绝保存' }); await work
  assert.equal(controller.getSnapshot().editor, current)
  assert.equal(current.values.notes, '保留当前输入')
  assert.match(controller.getSnapshot().writeMessage, /拒绝保存/)
})

test('environment switch cancels unsent jobs and ignores old completion after returning', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record)
  const first = controller.save(), job = sent.at(-1)
  controller.openEditor('lora', other)
  const second = controller.save()
  controller.setEnvironment('env-b', 'config-b'); controller.setEnvironment('env-a', 'config-a'); await connect()
  controller.openEditor('lora', { ...record, id: 'c', file: 'c.safetensors' })
  const current = controller.getSnapshot().editor
  reply(job, { ...record, revision: 3 }); await Promise.all([first, second])
  assert.equal(controller.getSnapshot().editor, current)
  assert.equal(sent.filter(request => request.operation === 'lora').length, 1)
})

test('hostBlocked pauses queued writes until unblocked', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record)
  const first = controller.save(), job = sent.at(-1)
  controller.openEditor('lora', other)
  const second = controller.save()
  controller.setHostBlocked(true); reply(job, { ...record, revision: 3 }); await first; await tick()
  assert.equal(sent.filter(request => request.operation === 'lora').length, 1)
  controller.setHostBlocked(false)
  assert.equal(sent.at(-1).body.file, other.file)
  reply(sent.at(-1), { ...other, revision: 3 }); await second
})

test('cover upload rechecks hostBlocked and uploads only once when work resumes', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record); controller.getSnapshot().editor.coverData = 'cG5n'
  const work = controller.save(), cover = sent.at(-1)
  assert.equal(cover.operation, 'covers')
  controller.openEditor('lora', other)
  const current = controller.getSnapshot().editor
  controller.setHostBlocked(true); reply(cover, { cover: 'hash.png' }); await tick()
  assert.equal(sent.filter(request => request.operation === 'lora').length, 0)
  controller.setHostBlocked(false)
  assert.equal(sent.at(-1).body.cover, 'hash.png')
  reply(sent.at(-1), { ...record, cover: 'hash.png', revision: 3 }); await work
  assert.equal(controller.getSnapshot().editor, current)
  assert.equal(sent.filter(request => request.operation === 'covers').length, 1)
})

test('switching during cover upload never sends a mutation to the next environment', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record); controller.getSnapshot().editor.coverData = 'cG5n'
  const work = controller.save(), cover = sent.at(-1)
  controller.setEnvironment('env-b', 'config-b'); reply(cover, { cover: 'hash.png' }); await work
  assert.equal(sent.filter(request => request.operation === 'lora').length, 0)
  assert.equal(controller.getSnapshot().editor, null)
})

test('unknown writes are not retried when queued work resumes after reconnect', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record)
  const first = controller.save(), job = sent.at(-1)
  controller.openEditor('lora', other)
  const second = controller.save()
  reply(job, {}, { ok: false, mode: 'error', code: 'CONNECTION_ERROR', error: 'lost' }); await first
  assert.equal(controller.getSnapshot().connected, false)
  await connect()
  assert.equal(sent.at(-1).body.file, other.file)
  reply(sent.at(-1), { ...other, revision: 3 }); await second
  assert.equal(sent.filter(request => request.operation === 'lora' && request.body.file === record.file).length, 1)
  assert.match(controller.getSnapshot().writeMessage, /lost/)
})

test('paging remains usable while a library read waits behind a write', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record)
  const work = controller.save(), job = sent.at(-1)
  const read = controller.loadLibrary(), library = sent.at(-1)
  controller.page(1)
  reply(library, { items: [record], categories: [], total: 100, offset: 0, limit: 24 }); await read
  assert.equal(controller.getSnapshot().offset, 24)
  reply(job, { ...record, revision: 3 }); await work
})

test('identity changes cancel queued writes instead of submitting them to the new library', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record)
  const first = controller.save(), job = sent.at(-1)
  controller.openEditor('lora', other)
  const second = controller.save(), changed = { ...identity, libraryPath: 'X:/another-library' }
  reply(job, {}, { identity: changed }); await first
  assert.equal(controller.getSnapshot().connected, false)
  await connect(changed); await second
  assert.equal(sent.filter(request => request.operation === 'lora').length, 1)
})

test('pending relink target cannot be resubmitted from another editor', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext); await connect()
  controller.openEditor('lora', record); controller.openRelink()
  reply(sent.at(-1), { items: [other], total: 1, offset: 0, limit: 24 }); await tick()
  controller.chooseRelink(other)
  const work = controller.save(), job = sent.at(-1)
  controller.openEditor('lora', other); controller.updateValues({ notes: '继续编辑目标' })
  const count = sent.length
  await controller.save(); assert.equal(sent.length, count)
  reply(job, { ...other, revision: 3 }); await work
  assert.equal(controller.getSnapshot().editor.base.revision, 3)
  assert.equal(controller.getSnapshot().editor.values.notes, '继续编辑目标')
})
