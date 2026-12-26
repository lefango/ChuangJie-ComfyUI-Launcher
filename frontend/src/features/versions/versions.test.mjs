// No host, network, user environment or generated files required.
// node --test src/features/versions/versions.test.mjs
import test from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { stripTypeScriptTypes } from 'node:module'

const source = readFileSync(new URL('./model.ts', import.meta.url), 'utf8')
const kernelPage = readFileSync(new URL('./KernelPage.tsx', import.meta.url), 'utf8')
const kernelStyles = readFileSync(new URL('./environment-workspace.css', import.meta.url), 'utf8')
const pluginsPage = readFileSync(new URL('./PluginsPage.tsx', import.meta.url), 'utf8')
// environmentBlocked is the only runtime dependency; load its real source too.
const launcher = readFileSync(new URL('../../state/launcher.ts', import.meta.url), 'utf8')
const guard = launcher.slice(launcher.indexOf('export function environmentBlocked'))
const js = stripTypeScriptTypes(source.replace(/^import type .*$/gm, '').replace('import { environmentBlocked } from "../../state/launcher"', guard))
const m = await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`)
const page = { component: 'packages', key: 'profile|python', detection: { packages: [] }, detectedAt: '2026-12-07T10:00:00Z', catalogAt: '2026-12-07T10:00:00Z', hasCatalog: true, options: [], loading: false }
const state = { currentProfileId: 'a', environment: { comfyPath: 'X:/test', pythonPath: 'X:/test/python', gitPath: 'X:/test/git' }, taskBusy: false, running: false, launchState: 'Stopped', componentPages: { packages: page } }

test('kernel versions explain scrollable results and identify fallback Git commit timestamps', () => {
  assert.match(kernelPage, /\{versions\.length\} 个稳定版本 · 上下滚动查看/)
  assert.match(kernelPage, /Git 提交时间/)
  assert.match(kernelPage, /（Git 提交时间）/)
  assert.match(kernelStyles, /min-height: clamp\(280px, 42dvh, 420px\)/)
})

test('package commands reject torch aliases, environment tools and pip arguments at the action boundary', () => {
  assert.equal(m.packageIssue('Torch==2.9.1+cu128'), 'torch')
  assert.equal(m.packageIssue('setuptools==80.0'), 'protected')
  assert.equal(m.packageIssue('pip'), 'protected')
  assert.equal(m.packageIssue('torch_vision'), '')
  for (const value of ['numpy --index-url https://other', '-r file', 'numpy>=2', 'numpy;whoami', 'https://host/a.whl', '']) assert.equal(m.packageIssue(value), 'invalid')
  assert.equal(m.packageIssue('numpy==2.3.0'), '')
})

test('component catalog invalidation keeps cache display-only and does not invent a current detection', () => {
  assert.equal(m.componentReady(state, 'packages'), true)
  for (const change of [{ hasCatalog: false }, { loading: true }, { detectedAt: null }, { detection: null }]) {
    assert.equal(m.componentReady({ ...state, componentPages: { packages: { ...page, ...change } } }, 'packages'), false)
  }
  for (const change of [{ running: true }, { taskBusy: true }, { launchState: 'Starting' }, { launchState: 'Stopping' }, { environment: null }, { currentProfileId: null }]) assert.equal(m.componentReady({ ...state, ...change }, 'packages'), false)
})

test('current torch requires all companion pins, local build and CUDA runtime', () => {
  const option = { version: '2.9.1+cu128', packages: ['torch==2.9.1+cu128', 'torchvision==0.24.1+cu128', 'torchaudio==2.9.1+cu128'], cuda: '12.8' }
  const detection = { torchVersion: '2.9.1+cu128', torchVisionVersion: '0.24.1+cu128', torchAudioVersion: '2.9.1+cu128', cudaRuntime: '12.8' }
  assert.equal(m.isCurrentComponent('torch', option, { ...page, detection }), true)
  for (const change of [{ torchVersion: '2.9.1' }, { torchAudioVersion: '2.9.0+cu128' }, { cudaRuntime: '12.6' }]) assert.equal(m.isCurrentComponent('torch', option, { ...page, detection: { ...detection, ...change } }), false)
})

test('required plugin cannot be disguised by display name or disabled suffix; repositories reject unsafe schemes', () => {
  assert.equal(m.requiredPlugin({ name: 'ComfyUI-ChuangJie.disabled', displayName: '其他名字' }, 'ComfyUI-ChuangJie'), true)
  assert.equal(m.requiredPlugin({ name: 'ordinary', displayName: 'COMFYUI-CHUANGJIE' }, 'ComfyUI-ChuangJie'), true)
  assert.equal(m.repositoryLink('javascript:alert(1)'), null)
  assert.equal(m.repositoryLink('file:///C:/private'), null)
  assert.equal(m.repositoryLink('git@github.com:owner/repo.git'), 'https://github.com/owner/repo')
})

test('status distinguishes failed catalog, stale rows, real empty catalog and detection warnings', () => {
  const failed = { ...page, options: [{ id: 'cached' }], hasCatalog: false, error: 'offline', detection: { warnings: ['驱动不兼容'] } }
  const text = m.componentStatus(state, 'packages', failed)
  assert.match(text, /历史选项仅供查看/)
  assert.match(text, /offline/)
  assert.match(text, /驱动不兼容/)
  assert.match(m.componentEmpty(state, 'python', { ...page, hasCatalog: true }), /无适用版本/)
  assert.match(m.componentEmpty(state, 'packages', page, 'missing'), /没有匹配/)
})

test('plugins toolbar persists automatic updates and refreshes only from the manual control', () => {
  assert.match(pluginsPage, /autoUpdatePlugins/)
  assert.match(pluginsPage, /settings\.setValue/)
  assert.match(pluginsPage, /id="refreshPlugins".*onClick=\{\(\) => sendCommand\("plugins\.refresh"\)\}/)
  assert.equal(pluginsPage.match(/sendCommand\("plugins\.refresh"\)/g)?.length, 1)
  assert.doesNotMatch(pluginsPage, /RefreshButton/)
})

test('launcher checks do not start or finish a progress dialog', () => {
  const updates = readFileSync(new URL('../../../../ChuangJie.Launcher.App/LauncherUpdates.cs', import.meta.url), 'utf8')
  const check = updates.slice(updates.indexOf('private async Task<bool> CheckLauncherUpdatesAsync'), updates.indexOf('private bool CanInstallLauncherUpdate'))
  const install = updates.slice(updates.indexOf('private async Task InstallLauncherUpdateAsync'))
  assert.match(check, /CheckAsync\(/)
  assert.doesNotMatch(check, /PostLauncherProgress|progressDone/)
  assert.match(check, /if\(foundUpdate\)[\s\S]*InstallLauncherUpdateAsync\(/)
  assert.match(install, /PostLauncherProgress/)
  assert.match(install, /progressDone/)
})

test('launcher installer restart still checks but avoids automatically repeating installation', () => {
  const host = readFileSync(new URL('../../../../ChuangJie.Launcher.App/MainWindow.cs', import.meta.url), 'utf8')
  const updates = readFileSync(new URL('../../../../ChuangJie.Launcher.App/LauncherUpdates.cs', import.meta.url), 'utf8')
  assert.match(host, /StartupSequence\.RunAsync\(\(\)=>CheckLauncherUpdatesAsync\(\)/)
  assert.match(updates, /if\(manual\|\|!SkipStartupUpdate\)await InstallLauncherUpdateAsync\(\)/)
})
