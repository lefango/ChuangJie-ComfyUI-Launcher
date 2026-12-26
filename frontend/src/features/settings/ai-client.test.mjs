import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { stripTypeScriptTypes } from 'node:module'
import test from 'node:test'

const moduleUrl = source => 'data:text/javascript;base64,' + Buffer.from(source).toString('base64')
const bridgeUrl = moduleUrl(
  'export const requests = []; let receive; export const reply = m => receive(m); ' +
  'export const subscribe = handler => { receive = handler }; ' +
  'export const sendCommand = (command, payload) => (requests.push({ command, ...payload }), true);',
)
const { requests, reply } = await import(bridgeUrl)
const source = readFileSync(new URL('./ai-client.ts', import.meta.url), 'utf8')
const reactUrl = import.meta.resolve('react')
const { getAiConfigs } = await import(moduleUrl(stripTypeScriptTypes(source, { mode: 'transform' })
  .replace('"react"', JSON.stringify(reactUrl))
  .replace('"../../bridge/client"', JSON.stringify(bridgeUrl))))

const respond = (request, name) => reply({
  type: 'aiConfigs', requestId: request.requestId, ok: true, configs: [{ id: 'one', name }], defaultId: 'one',
})

test('out-of-order configuration replies keep the most recently requested state', async () => {
  const first = getAiConfigs(1000)
  const second = getAiConfigs(1000)
  const [older, newer] = requests.slice(-2)
  respond(newer, 'current')
  respond(older, 'stale')
  assert.equal((await second).configs[0].name, 'current')
  assert.equal((await first).configs[0].name, 'current')
})

test('a different AI response type cannot settle a configuration request', async () => {
  const pending = getAiConfigs(1000)
  const request = requests.at(-1)
  reply({ type: 'aiTestResult', requestId: request.requestId, ok: false })
  respond(request, 'correct type')
  assert.equal((await pending).configs[0].name, 'correct type')
})
