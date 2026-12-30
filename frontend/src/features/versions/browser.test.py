"""Isolated DOM/bridge regression. python src/features/versions/browser.test.py

Starts its own localhost Vite process; no screen, screenshots, host or user files.
"""
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import time
from urllib.request import urlopen

from playwright.sync_api import sync_playwright, expect

ROOT = Path(__file__).resolve().parents[3]
HTML = """<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"></head><body><div id="test-root" style="height:100%"></div>
<script type="module">
import RefreshRuntime from '/@react-refresh';
RefreshRuntime.injectIntoGlobalHook(window); window.$RefreshReg$ = () => {}; window.$RefreshSig$ = () => type => type; window.__vite_plugin_react_preamble_installed__ = true;
await import('/src/features/versions/browser.fixture.mjs');
</script></body></html>"""

with socket.socket() as sock:
    sock.bind(('127.0.0.1', 0))
    port = sock.getsockname()[1]
server_code = 'import {createServer} from "vite"; const server=await createServer({server:{host:"127.0.0.1",port:' + str(port) + ',strictPort:true,hmr:false}}); await server.listen();'
process = subprocess.Popen([shutil.which('node'), '--input-type=module', '-e', server_code], cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0)
checks = []
errors = []
try:
    base = f'http://127.0.0.1:{port}'
    for _ in range(100):
        if process.poll() is not None:
            raise RuntimeError('Isolated Vite server exited')
        try:
            with urlopen(base, timeout=.5):
                break
        except OSError:
            time.sleep(.1)
    with sync_playwright() as pw:
        # Reuse an existing cache, as in the approved sample verification.
        cache = Path(os.environ.get('LOCALAPPDATA', '')) / 'ms-playwright'
        executables = sorted(cache.glob('chromium_headless_shell-*/chrome-headless-shell-win64/chrome-headless-shell.exe'))
        browser = pw.chromium.launch(headless=True, args=['--disable-features=LocalNetworkAccessChecks'], **({'executable_path': str(executables[-1])} if executables else {}))
        page = browser.new_page(viewport={'width': 1280, 'height': 800}, reduced_motion='reduce')
        page.on('pageerror', lambda error: errors.append(str(error)))
        page.on('console', lambda message: errors.append(message.text) if message.type == 'error' else None)
        page.route('**/__versions_test', lambda route: route.fulfill(body=HTML, content_type='text/html'))
        page.goto(base + '/__versions_test')
        page.wait_for_function('window.versionsTest?.ready')

        def check(name, condition=True):
            assert condition, name + (': ' + json.dumps(errors, ensure_ascii=False) if errors else '')
            checks.append(name)

        def run(script, arg=None):
            return page.evaluate('(arg) => { const h = window.versionsTest; ' + script + ' }', arg)

        def nav(route):
            run('h.navigate(arg)', route)
            expect(page.locator('#page-' + route)).to_be_visible()

        def commands():
            return run('return h.commands')

        def confirm(label):
            page.get_by_role('dialog').get_by_role('button', name=label, exact=True).click()
            expect(page.get_by_role('dialog')).to_have_count(0)

        def other():
            return page.locator('#pluginRows tr[data-plugin="Other"]')

        check('mount performs no requests', commands() == [])
        check('six boundaries, single DOM per route', run('return h.routes.every(r => document.querySelectorAll("#page-"+r).length === 1) && document.querySelectorAll(".versions-feature").length === 6'))
        geometry = page.locator('#page-versions .kernel-list').bounding_box()
        notes = page.locator('#page-versions .kernel-notes').bounding_box()
        check('kernel version list is left of the update notes', geometry['x'] + geometry['width'] < notes['x'])
        expect(page.locator('#versionRows tr')).to_have_count(2)
        check('kernel only lists stable versions')
        switch = page.get_by_role('button', name='更新到所选版本')
        expect(switch).to_be_disabled()
        page.get_by_role('button', name='v0.3.0', exact=True).click()
        expect(page.locator('.kernel-notes-body')).to_contain_text('v0.3.0')
        check('selecting a kernel only changes its preview', commands() == [])
        switch.click()
        expect(page.get_by_role('dialog')).to_have_count(0)
        check('kernel switch payload', commands() == [{'command': 'kernel.switch', 'payload': {'revision': 'v0.3.0'}}])

        nav('plugins'); run('h.clear()')
        check('entering plugins performs no extra request', commands() == [])
        required = page.locator('#pluginRows tr[data-plugin="ComfyUI-ChuangJie"]')
        expect(required.locator('input')).to_be_checked()
        expect(required.locator('input')).to_be_disabled()
        expect(required.get_by_role('button', name='更新', exact=True)).to_have_count(0)
        expect(required.get_by_role('button', name='切换版本', exact=True)).to_have_count(0)
        expect(required.get_by_role('button', name='卸载', exact=True)).to_have_count(0)
        check('required plugin is default-enabled with no manual actions', commands() == [])
        check('required plugin remains first', page.locator('#pluginRows tr').first.get_attribute('data-plugin') == 'ComfyUI-ChuangJie')
        run('h.patch({plugins:h.snapshot().plugins.map(p=>p.name==="ComfyUI-ChuangJie"?{...p,name:p.name+".disabled",enabled:false}:p)}); h.clear()')
        required_disabled = page.locator('#pluginRows tr[data-plugin="ComfyUI-ChuangJie.disabled"]')
        expect(required_disabled.locator('input')).to_be_checked()
        expect(required_disabled.locator('input')).to_be_disabled()
        expect(required_disabled.get_by_role('button', name='更新', exact=True)).to_have_count(0)
        expect(required_disabled.get_by_role('button', name='切换版本', exact=True)).to_have_count(0)
        expect(required_disabled.get_by_role('button', name='卸载', exact=True)).to_have_count(0)
        check('required disabled copy still renders as enabled without manual actions', commands() == [])
        run('h.reset()')
        page.locator('#pluginUrl').fill('https://github.com/test/new.git')
        page.locator('#installPlugin').click()
        expect(page.get_by_role('dialog')).to_have_count(0)
        check('plugin install payload', commands()[-1] == {'command': 'plugins.install', 'payload': {'repository': 'https://github.com/test/new.git'}})
        run('h.clear()')
        page.locator('#pluginUrl').fill('ssh://git@github.com/test/new.git')
        page.locator('#installPlugin').click()
        check('SSH repository keeps original Core-supported install entry', commands() == [{'command': 'plugins.install', 'payload': {'repository': 'ssh://git@github.com/test/new.git'}}])
        for action, label in [('disable', '停用'), ('update', '更新'), ('uninstall', '卸载')]:
            run('h.clear()')
            if action == 'disable':
                other().locator('input').click()
                expect(other().locator('input')).to_be_checked()
            else:
                other().get_by_role('button', name=label, exact=True).click()
            expect(page.get_by_role('dialog')).to_have_count(0)
            check('plugin ' + action + ' payload', commands() == [{'command': 'plugins.' + action, 'payload': {'plugin': 'Other'}}])
        run('h.clear()')
        page.locator('#pluginRows tr[data-plugin="Local.disabled"] input').click()
        expect(page.get_by_role('dialog')).to_have_count(0)
        check('disabled plugin enable preserves original directory name', commands()[0]['payload']['plugin'] == 'Local.disabled')

        run('h.clear()')
        other().get_by_role('button', name='切换版本', exact=True).click()
        check('version request payload', commands() == [{'command': 'plugins.switch', 'payload': {'plugin': 'Other'}}])
        run('h.emit({type:"pluginVersions", plugin:"wrong", versions:h.references})')
        expect(page.get_by_role('dialog')).to_contain_text('正在读取')
        check('unrelated pluginVersions ignored')
        run('h.emit({type:"pluginVersions", plugin:"Other", versions:h.references})')
        expect(page.locator('#pluginVersionChoice option')).to_have_count(2)
        expect(page.get_by_role('dialog').get_by_role('button', name='确认切换')).to_be_enabled()
        page.locator('#pluginVersionChoice').select_option('v2')
        confirm('确认切换')
        check('version confirm payload and single subscription', commands() == [{'command': 'plugins.switch', 'payload': {'plugin': 'Other'}}, {'command': 'plugins.confirmSwitch', 'payload': {'revision': 'v2'}}])
        other().get_by_role('button', name='切换版本', exact=True).click()
        confirm('取消')
        run('h.emit({type:"pluginVersions", plugin:"Other", versions:h.references})')
        expect(page.get_by_role('dialog')).to_have_count(0)
        check('cancel clears pending host switch and ignores late response', commands()[-1]['command'] == 'plugins.cancelSwitch')
        other().get_by_role('button', name='切换版本', exact=True).click()
        nav('python')
        expect(page.get_by_role('dialog')).to_have_count(0)
        run('h.emit({type:"pluginVersions", plugin:"Other", versions:h.references})')
        expect(page.get_by_role('dialog')).to_have_count(0)
        check('hidden plugin page ignores response and closes portalled dialog')

        for component in ['python', 'torch', 'git']:
            nav(component); run('h.clear()')
            listing = page.locator(f'#page-{component} .component-list').bounding_box()
            check(component + ' list preserves its original position', abs(listing['y'] - 271.5) < 1)
            if component == 'torch':
                expect(page.locator('#torchRows tr td:first-child')).to_have_text(['12.8', '13.0'])
                expect(page.locator('#torchSummary')).to_contain_text('当前 CUDA 12.8')
                check('CUDA list groups versions, preserves the installed build and hides CPU')
            expect(page.locator(f'#page-{component} .component-details')).not_to_have_attribute('open', '')
            expect(page.locator(f'#{component}Detection')).not_to_be_visible()
            page.locator(f'#page-{component} .component-details summary').click()
            expect(page.locator(f'#{component}Detection')).to_be_visible()
            page.locator(f'#page-{component} .component-details summary').click()
            check(component + ' environment details expand without replacing list')
            expect(page.locator(f'#{component}Rows [data-id="current"]')).to_be_disabled()
            page.locator(f'#{component}Rows [data-id="next"]').click()
            check(component + ' install uses catalog ID', commands() == [{'command': 'components.install', 'payload': {'component': component, 'id': 'next'}}])
            run('h.clear(); h.page(arg, {hasCatalog:false, error:"离线"})', component)
            expect(page.locator(f'#{component}Rows [data-id="next"]')).to_be_disabled()
            expect(page.locator(f'#{component}Status')).to_contain_text('历史选项仅供查看')
            check(component + ' stale rows retained display-only', page.locator(f'#{component}Rows tr').count() == 2)
            page.locator(f'#page-{component} [data-command="components.refresh"]').click()
            check(component + ' explicit refresh once', commands() == [{'command': 'components.refresh', 'payload': {'component': component, 'background': True}}])
            run('h.page(arg, {hasCatalog:true, error:null})', component)

        nav('packages'); run('h.clear()')
        page.locator('#componentPackageSearch').fill('2.2.0')
        expect(page.locator('#packagesRows tr')).to_have_count(1)
        expect(page.locator('#packagesRows')).to_contain_text('numpy')
        page.locator('#componentPackageName').fill('numpy==2.3.0')
        nav('git'); nav('packages')
        expect(page.locator('#componentPackageSearch')).to_have_value('2.2.0')
        expect(page.locator('#componentPackageName')).to_have_value('numpy==2.3.0')
        check('package drafts survive route switches and snapshots', commands() == [])
        page.locator('#componentPackageForm button').click()
        check('pinned package install payload', commands() == [{'command': 'components.package', 'payload': {'action': 'install', 'package': 'numpy==2.3.0'}}])
        page.locator('#componentPackageSearch').fill('')
        for action in ['update', 'uninstall']:
            run('h.clear()')
            page.locator(f'#packagesRows [data-package="numpy"][data-action="{action}"]').click()
            check('package ' + action + ' payload', commands() == [{'command': 'components.package', 'payload': {'action': action, 'package': 'numpy'}}])
        for value in ['pip', 'setuptools==80.0', 'wheel', 'virtualenv']:
            page.locator('#componentPackageName').fill(value)
            expect(page.locator('#componentPackageForm button')).to_be_disabled()
        check('environment tools cannot use install form')
        expect(page.locator('#packagesRows [data-package="pip"]')).to_have_count(0)
        check('environment tools have no row mutation actions')
        run('h.clear()')
        page.locator('#componentPackageName').fill('numpy --upgrade')
        page.locator('#componentPackageForm button').click()
        check('command arguments rejected', commands() == [] and '单个包名' in run('return h.notices.at(-1)'))
        page.locator('#componentPackageName').fill('Torch==2.9.1')
        page.locator('#componentPackageForm button').click()
        expect(page.locator('#page-torch')).to_be_visible()
        check('torch form redirects through parent, never package command', commands() == [{'command': 'components.refresh', 'payload': {'component': 'torch', 'background': True}}])
        nav('packages'); run('h.clear()')
        page.locator('#packagesRows').get_by_role('button', name='管理配套组合').first.click()
        check('torch row redirects through parent once', commands() == [{'command': 'components.refresh', 'payload': {'component': 'torch', 'background': True}}])
        nav('packages'); run('h.clear()')
        page.locator('#page-packages [data-command="components.rollback"]').click()
        check('rollback payload', commands() == [{'command': 'components.rollback', 'payload': {}}])
        run('h.patch({canRollbackComponents:false})')
        expect(page.locator('#page-packages [data-command="components.rollback"]')).to_be_disabled()
        check('rollback requires available previous environment')

        for patch in [{'taskBusy': True}, {'running': True}, {'launchState': 'Starting'}, {'launchState': 'Stopping'}]:
            run('h.reset(); h.patch(arg)', patch)
            for component in ['python', 'torch', 'git']:
                expect(page.locator(f'#{component}Rows [data-id="next"]')).to_be_disabled()
            expect(page.locator('#packagesRows [data-package="numpy"][data-action="update"]')).to_be_disabled()
            expect(other().locator('[data-command="plugins.uninstall"]')).to_be_disabled()
            check('mutation guard ' + json.dumps(patch))
        run('h.reset()'); nav('plugins')
        other().get_by_role('button', name='切换版本', exact=True).click()
        run('h.clear()')
        run('h.patch({currentProfileId:"b", environment:{...h.snapshot().environment,id:"b"}})')
        expect(page.get_by_role('dialog')).to_have_count(0)
        run('h.emit({type:"pluginVersions", plugin:"Other", versions:h.references})')
        expect(page.get_by_role('dialog')).to_have_count(0)
        check('environment switch invalidates pending version request', commands() == [{'command': 'plugins.cancelSwitch', 'payload': {}}])
        run('h.reset()'); nav('plugins')
        other().get_by_role('button', name='切换版本', exact=True).click()
        run('h.emit({type:"pluginVersions", plugin:"Other", versions:h.references}); h.clear()')
        page.locator('#pluginVersionChoice').select_option('v2')
        run('h.patch({plugins:h.snapshot().plugins.filter(p=>p.name!=="Other")})')
        confirm('确认切换')
        check('removed plugin cannot be confirmed from stale version dialog', commands() == [{'command': 'plugins.cancelSwitch', 'payload': {}}])

        run('h.reset()'); nav('packages')
        page.locator('#componentPackageSearch').fill('numpy')
        page.locator('#componentPackageName').fill('numpy==2.3.0')
        run('h.patch({currentProfileId:"b", environment:{...h.snapshot().environment,id:"b"}})')
        expect(page.locator('#componentPackageSearch')).to_have_value('')
        expect(page.locator('#componentPackageName')).to_have_value('')
        check('environment change clears package search and install drafts')
        page.locator('#componentPackageName').fill('scipy')
        run('h.patch({environment:{...h.snapshot().environment,pythonPath:"X:/isolated/new-python.exe"}})')
        expect(page.locator('#componentPackageName')).to_have_value('')
        check('same-profile component path change also clears package draft')

        # Use the real persistent RouteSurfaces and the shared dynamic preference hook.
        run('h.reset()'); nav('plugins')
        page.emulate_media(reduced_motion='no-preference')
        other().get_by_role('button', name='切换版本', exact=True).click()
        run('h.emit({type:"pluginVersions", plugin:"Other", versions:h.references})')
        expect(page.locator('#pluginVersionChoice')).to_be_visible()
        nav('git')
        expect(page.locator('#page-plugins')).to_have_attribute('inert', '')
        expect(page.get_by_role('dialog')).to_have_count(0)
        check('animated outgoing route is inert and releases its modal')
        run('h.navigate("plugins"); h.navigate("torch"); h.navigate("plugins"); h.navigate("packages"); h.navigate("git")')
        expect(page.locator('#page-git')).to_have_class(__import__('re').compile(r'.*active.*'))
        check('rapid reverse navigation keeps six single DOMs', run('return h.routes.every(r=>document.querySelectorAll("#page-"+r).length===1)'))
        page.emulate_media(reduced_motion='reduce')

        for theme in ['gold', 'aurora', 'nebula']:
            run('h.reset(); document.documentElement.dataset.theme=arg', theme)
            for route in ['versions', 'plugins', 'python', 'torch', 'packages', 'git']:
                nav(route)
                check(theme + '/' + route + ' no document overflow', page.evaluate('document.documentElement.scrollWidth <= innerWidth'))
                bounds = page.locator(f'#page-{route} .plugin-list' if route == 'plugins' else f'#page-{route} .kernel-list').bounding_box()
                if route == 'versions':
                    check(theme + '/versions list centered within workspace', bounds['x'] > 22 and bounds['x'] + bounds['width'] < 1280)
                else:
                    check(theme + '/' + route + ' full width with 22px gutters', abs(bounds['x']-22) < .1 and abs(bounds['width']-1221) < .1)
        page.set_viewport_size({'width': 390, 'height': 740})
        for route in ['versions', 'plugins', 'python', 'torch', 'packages', 'git']:
            nav(route)
            check('narrow/' + route + ' table scroll contained', page.evaluate('document.documentElement.scrollWidth <= innerWidth'))
        check('no uncaught or console errors', errors == [])
        browser.close()
    print(json.dumps({'passed': len(checks), 'checks': checks, 'errors': errors}, ensure_ascii=False, indent=2))
finally:
    process.terminate()
    process.wait(timeout=10)
