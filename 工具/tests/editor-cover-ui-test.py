"""Production DOM regression with fixture transport, no personal files or desktop."""
import argparse
import base64
import json
import os
import struct
import zlib
from pathlib import Path
from playwright.sync_api import sync_playwright, expect

PROJECT = Path(__file__).resolve().parents[3]
UI = PROJECT / '源码/ChuangJie.Launcher.App/ui'
FIXTURE = PROJECT / '文档/验证/0.3.5-预览实装/前端/formal-test-host.js'


def png(width, height):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    rows = b''.join(b'\0' + bytes((40, 100 + y * 100 // height, 180)) * width for y in range(height))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b'')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--evidence', type=Path, required=True)
    args = parser.parse_args()
    args.evidence.mkdir(parents=True, exist_ok=True)
    report = {'checks': [], 'jsErrors': [], 'transport': 'fixture-only; no real file mutations'}
    with sync_playwright() as pw:
        exe = sorted((Path(os.environ['LOCALAPPDATA'])/'ms-playwright').glob('chromium_headless_shell-*/chrome-headless-shell-win64/chrome-headless-shell.exe'))[-1]
        browser = pw.chromium.launch(headless=True, executable_path=str(exe))
        for mode in ('online', 'offline'):
            for theme in ('gold', 'aurora', 'nebula'):
                context = browser.new_context(viewport={'width':1040, 'height':800})
                fixture = FIXTURE.read_text(encoding='utf-8')
                original = fixture.split("const png = '")[1].split("';")[0]
                fixture = fixture.replace(original, base64.b64encode(png(200, 600)).decode())
                context.add_init_script(script=fixture)
                page = context.new_page()
                page.on('pageerror', lambda e: report['jsErrors'].append(str(e)))
                page.goto(UI.as_uri() + '/index.html#model-lora')
                page.wait_for_function("document.querySelectorAll('[data-lora-edit]').length === 24")
                page.evaluate('(m) => formalTestHost.configure({mode:m})', mode)
                page.evaluate('(t) => launcherUi.setTheme(t)', theme)
                def check(name):
                    report['checks'].append(f'{mode}/{theme}/{name}')
                def writes():
                    return page.evaluate("formalTestHost.history().filter(m=>m.command==='lora.request'&&!['describe','library','cover'].includes(m.payload.operation))")
                def edit_category(id):
                    card = page.locator('.lora-category-card').filter(has=page.locator('[data-category-open="'+id+'"]'))
                    card.hover()
                    card.locator('[data-category-edit]').click()
                page.click('#loraFilterCategories')
                card = page.locator('.lora-category-card').first
                page.mouse.move(900, 20)
                expect(card.locator('[data-category-edit]')).to_have_text('编辑')
                expect(card.locator('[data-category-edit]')).to_be_hidden()
                card.hover()
                expect(card.locator('[data-category-edit]')).to_be_visible()
                expect(page.locator('.lora-category-card').nth(1).locator('[data-category-edit]')).to_be_hidden()
                check('only-hovered-edit-visible')
                image = card.locator('img')
                expect(image).to_be_visible()
                assert image.evaluate("e=>getComputedStyle(e).objectFit==='contain'")
                cover = card.locator('.lora-category-open').bounding_box()
                name = card.locator('.lora-category-nameplate').bounding_box()
                assert cover['height'] == 240 and name['y'] >= cover['y'] + cover['height']
                page.screenshot(path=str(args.evidence/f'{mode}-{theme}-category-covers.png'))
                check('full-portrait-cover-name-outside')
                page.mouse.move(900, 20)
                card.locator('.lora-category-open').focus()
                expect(card.locator('[data-category-edit]')).to_be_visible()
                check('keyboard-edit-access')
                edit_category('empty')
                page.fill('#loraCategoryName', '重命名分类')
                before = len(writes())
                page.click('#loraCategoryForm button[type=submit]')
                expect(page.locator('#loraCategoryDialog')).not_to_be_visible()
                expect(page.locator('#loraConfirmDialog')).not_to_be_visible()
                assert len(writes()) == before + 1 and writes()[-1]['payload']['confirmed'] is True
                check('rename-direct-single-write')
                page.click('#createLoraCategory')
                page.fill('#loraCategoryName', '新分类')
                page.locator('#loraCoverInput').set_input_files({'name':'wide.png', 'mimeType':'image/png', 'buffer':png(600, 200)})
                page.wait_for_function("!document.querySelector('#loraCategoryForm button[type=submit]').disabled")
                assert page.locator('#loraCoverPreview').evaluate("e=>getComputedStyle(e).objectFit==='contain'")
                before = len(writes())
                page.click('#loraCategoryForm button[type=submit]')
                expect(page.locator('#loraCategoryDialog')).not_to_be_visible()
                assert [m['payload']['operation'] for m in writes()[before:]] == ['covers', 'category']
                check('create-with-cover-no-confirm')
                edit_category('empty')
                before = len(writes())
                page.click('#loraCategoryDelete')
                expect(page.locator('#loraConfirmTitle')).to_have_text('是否删除')
                page.click('#loraConfirmCancel')
                assert len(writes()) == before
                page.click('#loraCategoryDelete')
                page.click('#loraConfirmSave')
                expect(page.locator('#loraCategoryDialog')).not_to_be_visible()
                assert len(writes()) == before + 1
                check('delete-confirm-cancel-and-approve')
                page.click('#loraFilterAll')
                page.locator('[data-lora-edit]').first.click()
                page.fill('#loraEditName', '修改模型名称')
                page.locator('#loraEditCoverInput').set_input_files({'name':'portrait.png','mimeType':'image/png','buffer':png(200,600)})
                page.wait_for_function("!document.querySelector('#loraEditSave').disabled")
                before = len(writes())
                page.click('#loraEditSave')
                expect(page.locator('#loraEditDialog')).not_to_be_visible()
                assert [m['payload']['operation'] for m in writes()[before:]] == ['covers','lora']
                check('lora-rename-cover-direct-save')
                page.locator('[data-lora-edit]').first.click()
                page.fill('#loraEditNotes', '冲突保留草稿')
                page.evaluate("formalTestHost.configure({nextError:{code:'CONFLICT',message:'测试冲突'}})")
                before = len(writes())
                page.click('#loraEditSave')
                expect(page.locator('#loraEditStatus')).to_contain_text('草稿已保留')
                expect(page.locator('#loraEditSave')).to_be_disabled()
                assert len(writes()) == before + 1
                check('conflict-retains-draft-no-retry')
                page.click('#loraEditCancel')
                for route in ['home','versions','plugins','python','torch','packages','git','materials','models','model-clip','model-vae','model-lora','console','settings','advanced','environment','patches','home']:
                    page.evaluate('(r)=>launcherUi.navigate(r)', route)
                    assert page.locator('#startButton').is_visible() == (route == 'home'), route
                    assert page.locator('#stopButton').is_visible() == (route == 'home'), route
                check('launch-controls-home-only-all-routes')
                context.close()
        browser.close()
    assert not report['jsErrors'], report['jsErrors']
    report['passed'] = True
    (args.evidence/'editor-cover-results.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf-8')
    print(json.dumps({'passed':True,'checks':len(report['checks']),'jsErrors':report['jsErrors']}))


if __name__ == '__main__':
    main()
