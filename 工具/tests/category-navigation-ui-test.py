"""Headless production UI navigation with fixture transport; no real library writes."""
import argparse
import json
import os
from pathlib import Path
from playwright.sync_api import sync_playwright, expect

PROJECT = Path(__file__).resolve().parents[3]
UI = PROJECT / '源码/ChuangJie.Launcher.App/ui'
FIXTURE = PROJECT / '文档/验证/0.3.5-预览实装/前端/formal-test-host.js'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--evidence', type=Path, required=True)
    args = parser.parse_args()
    args.evidence.mkdir(parents=True, exist_ok=True)
    fixture = FIXTURE.read_text(encoding='utf-8').replace(
        'name:id, parent', "name:({parent:'1',child:'2',grandchild:'3'}[id] || id), parent").replace(
        "category('child','parent'),", "category('child','parent'),category('grandchild','child'),")
    report = {'kind': 'headless-production-ui-fixture-transport', 'checks': [], 'jsErrors': []}
    with sync_playwright() as pw:
        shells = sorted((Path(os.environ['LOCALAPPDATA']) / 'ms-playwright').glob(
            'chromium_headless_shell-*/chrome-headless-shell-win64/chrome-headless-shell.exe'))
        browser = pw.chromium.launch(headless=True, **({'executable_path': str(shells[-1])} if shells else {}))
        for mode in ('online', 'offline'):
            for theme in ('gold', 'aurora', 'nebula'):
                context = browser.new_context(viewport={'width': 1040, 'height': 800})
                context.add_init_script(script=fixture)
                page = context.new_page()
                page.on('pageerror', lambda e: report['jsErrors'].append(str(e)))
                page.goto(UI.as_uri() + '/index.html#model-lora')
                page.wait_for_function("document.querySelectorAll('[data-lora-edit]').length === 24")
                page.evaluate('(m) => formalTestHost.configure({mode:m})', mode)
                page.evaluate('(t) => launcherUi.setTheme(t)', theme)
                page.click('#loraFilterCategories')
                crumbs = page.locator('#loraBreadcrumbs button')
                def check(stage, labels, category):
                    expect(crumbs).to_have_text(labels)
                    page.wait_for_function("expected => formalTestHost.history().filter(m => m.command === 'lora.request' && m.payload.operation === 'library').at(-1)?.payload.query.category === expected", arg=category)
                    report['checks'].append({'mode': mode, 'theme': theme, 'stage': stage, 'labels': labels, 'queryCategory': category})
                check('overview', ['全部分类'], '')
                for category, name in [('parent', '1'), ('child', '2'), ('grandchild', '3')]:
                    page.locator('[data-category-open="' + category + '"]').click()
                    check('enter-' + category, ['返回上一级', name], category)
                page.screenshot(path=str(args.evidence / (mode + '-' + theme + '-nested.png')))
                for category, name in [('child', '2'), ('parent', '1')]:
                    crumbs.first.click()
                    check('return-' + category, ['返回上一级', name], category)
                crumbs.first.click()
                check('return-overview', ['全部分类'], '')
                writes = page.evaluate("formalTestHost.history().filter(m => m.command === 'lora.request' && !['describe','library','cover'].includes(m.payload.operation))")
                assert not writes, writes
                context.close()
        browser.close()
    assert not report['jsErrors'], report['jsErrors']
    report['passed'] = True
    (args.evidence / 'navigation-results.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    print(json.dumps({'passed': True, 'checks': len(report['checks']), 'jsErrors': report['jsErrors']}, ensure_ascii=False))


if __name__ == '__main__':
    main()
