// Isolated headless-test shell. Never imported by the launcher entry point.
import React from 'react'
import { createRoot } from 'react-dom/client'
import { flushSync } from 'react-dom'
import { VersionPage } from './VersionPage'
import { RouteSurfaces } from '../../components/RouteSurfaces'
import { receive } from '../../bridge/client'
import { initialState, reduceHost } from '../../state/launcher'
import '../../styles.css'
import '../../application.css'

const routes = ['versions', 'plugins', 'python', 'torch', 'packages', 'git']
const environment = { id: 'a', name: '隔离测试', rootPath: 'X:/isolated', comfyPath: 'X:/isolated/ComfyUI', pythonPath: 'X:/isolated/python.exe', gitPath: 'X:/isolated/git.exe' }
const detection = {
  pythonPath: environment.pythonPath, pythonVersion: '3.12.8', basePythonPath: 'X:/isolated/base/python.exe', pythonTag: 'cp312', platform: 'win_amd64', isVenv: true,
  gitPath: environment.gitPath, gitVersion: '2.48.1', torchVersion: '2.9.1+cu128', torchVisionVersion: '0.24.1+cu128', torchAudioVersion: '2.9.1+cu128',
  cudaRuntime: '12.8', driverVersion: '580.1', driverCuda: '13.0', gpuComputeCapabilities: ['8.9'], gpuNames: ['测试显卡'], toolkitVersion: '12.8', cudaAvailable: true,
  warnings: [], packages: [{ name: 'numpy', version: '2.2.0' }, { name: 'torch', version: '2.9.1+cu128' }, { name: 'torchvision', version: '0.24.1+cu128' }, { name: 'torchaudio', version: '2.9.1+cu128' }, { name: 'pip', version: '25.0' }, { name: 'setuptools', version: '80.0' }],
}
const page = component => ({ component, key: `a|${environment.pythonPath}|${component}`, detection, options: component === 'packages' ? [] : [
  ...(component === 'torch' ? [
    { id: 'newer-current-cuda', version: '2.10.0+cu128', cuda: '12.8' },
    { id: 'next', version: '2.10.0+cu130', cuda: '13.0' },
    { id: 'older-next-cuda', version: '2.9.1+cu130', cuda: '13.0' },
    { id: 'cpu', version: '2.10.0+cpu', cuda: 'cpu' },
  ] : []),
  component === 'torch' ? { id: 'current', version: '2.9.1+cu128', detail: '当前兼容组合', source: '目录来源', packages: ['torch==2.9.1+cu128', 'torchvision==0.24.1+cu128', 'torchaudio==2.9.1+cu128'], cuda: '12.8' }
    : { id: 'current', version: component === 'python' ? '3.12.8' : '2.48.1', detail: '当前兼容版本', source: '目录来源' },
  ...(component === 'torch' ? [] : [{ id: 'next', version: '测试新版', detail: '兼容说明\n第二行', source: '已验证来源' }]),
], hasCatalog: true, loading: false, detectedAt: '2026-12-07T10:00:00Z', catalogAt: '2026-12-07T10:00:00Z', catalogCompatibility: 'cp312|win_amd64' })
const reference = (name, isCurrent) => ({ name, isCurrent, kind: '稳定版', commitHash: isCurrent ? 'aaaaaaa111' : 'bbbbbbb222', subject: `更新内容 ${name}`, date: '2026-12-07T10:00:00Z' })
const seed = {
  ...initialState, environment, currentProfileId: 'a', profiles: [environment], status: '隔离测试', canRollbackComponents: true,
  componentPages: Object.fromEntries(['python', 'torch', 'packages', 'git'].map(component => [component, page(component)])),
  plugins: [
    { name: 'Other', displayName: '其他插件', enabled: true, isGit: true, remote: 'https://github.com/test/other.git', updatedAt: '2026-12-07' },
    { name: 'ComfyUI-ChuangJie', displayName: '创界插件', enabled: true, isGit: true, remote: 'https://github.com/lefango/ComfyUI-ChuangJie.git' },
    { name: 'Local.disabled', displayName: '本地插件', enabled: false, isGit: false, remote: '' },
  ], versions: [reference('v0.4.0', true), reference('v0.3.0', false), { ...reference('main', false), kind: '分支' }],
}
const commands = [], notices = []
window.chrome = { webview: { postMessage: message => commands.push(structuredClone(message)), addEventListener() {}, removeEventListener() {} } }
const root = createRoot(document.getElementById('test-root'))
let state = structuredClone(seed), route = 'versions'
function render() {
  const h = React.createElement
  const view = h('div', { className: 'launcher' },
    h('header', { className: 'titlebar' }), h('header', { className: 'commandbar' }),
    h('main', { className: 'workspace-pages' },
      h(RouteSurfaces, { route, routes }, name => h(React.Fragment, null,
        h('div', { className: 'subtabs-container' }, h('nav', { className: 'primary-tabs', id: name === route ? 'versionTabs' : `subtabs-${name}` }, '版本管理')),
        h(VersionPage, { route: name, state, notify: message => notices.push(message) })))),
    h('footer', { className: 'statusbar' }))
  flushSync(() => root.render(h(React.StrictMode, null, view)))
}
function navigate(next, refresh = false) {
  route = next; render()
  if (refresh) commands.push({ command: ['python', 'torch', 'packages', 'git'].includes(next) ? 'components.refresh' : next === 'plugins' ? 'plugins.refresh' : 'kernel.refresh', payload: ['python', 'torch', 'packages', 'git'].includes(next) ? { component: next, background: true } : {} })
}
window.launcherUi = { navigate: next => navigate(next, true) }
window.versionsTest = {
  routes, commands, notices, navigate, references: [reference('v1', true), reference('v2', false)],
  clear() { commands.length = 0; notices.length = 0 },
  patch(patch) { state = { ...state, ...patch }; render() },
  page(component, patch) { state = { ...state, componentPages: { ...state.componentPages, [component]: { ...state.componentPages[component], ...patch } } }; render() },
  emit(message) { receive(message); const next = reduceHost(state, message); if (next !== state) { state = next; render() } },
  snapshot() { return structuredClone(state) },
  reset() { state = structuredClone(seed); commands.length = 0; notices.length = 0; render() },
}
render()
window.versionsTest.ready = true
