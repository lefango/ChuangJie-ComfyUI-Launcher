import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { stripTypeScriptTypes } from 'node:module'
import test from 'node:test'

const moduleUrl = source => 'data:text/javascript;base64,' + Buffer.from(source).toString('base64')
const { version } = JSON.parse(readFileSync(new URL('../../package.json', import.meta.url), 'utf8'))
const contracts = readFileSync(new URL('../bridge/contracts.ts', import.meta.url), 'utf8')
const source = readFileSync(new URL('./launcher.ts', import.meta.url), 'utf8')
globalThis.window = {}
const { initialState, reduceHost } = await import(moduleUrl(stripTypeScriptTypes(source, { mode: 'transform' })
  .replace('"react"', JSON.stringify(import.meta.resolve('react')))
  .replace('"../../package.json"', JSON.stringify(moduleUrl('export const version = ' + JSON.stringify(version))))
  .replace('"../bridge/client"', JSON.stringify(moduleUrl('export const subscribe = () => {}')))
  .replace('"../bridge/contracts"', JSON.stringify(moduleUrl(stripTypeScriptTypes(contracts, { mode: 'transform' }))))))

test('the initial launcher state reports the build version', () => {
  assert.equal(initialState.appVersion, version)
})

test('the active Tela job owns its video output', () => {
  const state = reduceHost(initialState, { type: 'tela.job', id: 'current', status: 'in_progress' })
  const output = { type: 'tela.output', name: 'video.mp4', url: 'https://outputs.launcher.local/video.mp4' }
  assert.equal(reduceHost(state, { ...output, jobId: 'previous' }), state)
  const completed = reduceHost(state, { ...output, jobId: 'current' })
  assert.equal(completed.tela.output?.jobId, 'current')
  assert.equal(reduceHost(completed, { ...output, jobId: 'previous' }), completed)
})
