import test from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { stripTypeScriptTypes } from 'node:module'

const source = readFileSync(new URL('../lora/controller.ts', import.meta.url), 'utf8')
const js = stripTypeScriptTypes(source, { mode: 'transform' })
const { LoraController } = await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`)
const identity = {
  scope: 'model', comfyPath: 'X:/isolated/ComfyUI', userDirectory: 'X:/isolated/user',
  userId: 'default', libraryPath: 'X:/isolated/library', roots: ['X:/isolated/diffusion_models'],
  capabilities: { crossProcessLock: true },
}
const record = { id: 'a.safetensors', file: 'old.safetensors', name: '主模型', notes: '', categories: [], cover: null, revision: 1 }
const tick = () => new Promise(resolve => setTimeout(resolve, 0))

function setup(testContext) {
  const sent = []
  const controller = new LoraController((command, payload) => { sent.push({ command, ...payload }); return true }, 1000, {
    scope: 'model', resultType: 'model.result', itemLabel: '主模型', categoryScope: 'model',
    supportsRelink: false, supportsFileDelete: false,
  })
  testContext.after(() => controller.dispose())
  controller.setEnvironment('env-a', 'config-a')
  function reply(job, result = {}, extra = {}) {
    controller.receive({ type: 'model.result', requestId: job.requestId, environmentId: job.environmentId, ok: true, mode: 'offline', identity, result, ...extra })
  }
  async function connect() {
    const work = controller.refresh(true)
    reply(sent.at(-1), identity, { identity })
    await tick()
    reply(sent.at(-1), { items: [record], categories: [{ id: 'cat', name: '分类', scope: 'model', revision: 1 }], total: 1, offset: 0, limit: 24 })
    await work
  }
  return { controller, sent, reply, connect }
}

test('model controller isolates result type and scope without changing LoRA operations', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  assert.equal(controller.getSnapshot().categories[0].scope, 'model')
  controller.openEditor('lora', record)
  const saving = controller.save(), job = sent.at(-1)
  assert.equal(job.command, 'lora.request')
  assert.equal(job.scope, 'model')
  assert.equal(job.operation, 'model')
  assert.equal(job.confirmed, true)
  assert.deepEqual(job.expectedIdentity, identity)
  reply(job, { ...record, file: '分类/主模型/old.safetensors', revision: 2 })
  await saving
  assert.equal(controller.getSnapshot().items[0].file, '分类/主模型/old.safetensors')
})

test('model categories retain the model scope and file deletion is unavailable', async testContext => {
  const { controller, sent, reply, connect } = setup(testContext)
  await connect()
  controller.createCategory()
  controller.updateValues({ name: '新分类' })
  const saving = controller.save(), job = sent.at(-1)
  assert.equal(job.operation, 'category')
  assert.equal(job.scope, 'model')
  assert.equal(job.body.scope, 'model')
  reply(job, { ...controller.getSnapshot().categories[0], id: job.body.id, name: '新分类', revision: 2 })
  await saving
  assert.equal(controller.getSnapshot().categories.at(-1).scope, 'model')
  controller.openEditor('lora', record)
  controller.askDelete()
  assert.equal(controller.getSnapshot().confirmDelete, false)
})

test('late lora.result messages cannot settle model requests', async testContext => {
  const { controller, sent } = setup(testContext)
  const work = controller.request('describe'), job = sent.at(-1)
  controller.receive({ type: 'lora.result', requestId: job.requestId, environmentId: job.environmentId, ok: true, mode: 'offline', identity, result: identity })
  controller.setEnvironment('env-b', 'config-b')
  await assert.rejects(work, error => error.code === 'switched')
})
