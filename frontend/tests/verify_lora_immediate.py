"""Headless immediate-list regression using the existing explicit synthetic host."""
import json
import os
from pathlib import Path

from playwright.sync_api import sync_playwright

import verify_application as fixture


def main():
    output = Path(os.environ.get(
        "LAUNCHER_UI_EVIDENCE", fixture.SOURCE.parent / "文档/验收/0.4.8/即时界面"))
    output.mkdir(parents=True, exist_ok=True)
    state = {**fixture.STATE, "appVersion": "0.8.6"}
    initialization = fixture.INIT.replace(
        "if(p.operation==='delete-lora-file')",
        "if(p.operation==='delete-empty-category')window.__loraCategories="
        "(window.__loraCategories||[]).filter(item=>item.id!==p.body.id);"
        "if(p.operation==='delete-lora-file')")
    checks = []
    errors = []
    with sync_playwright() as runtime:
        cached = sorted((Path(os.environ["LOCALAPPDATA"]) / "ms-playwright").glob(
            "chromium_headless_shell-*/chrome-headless-shell-win64/chrome-headless-shell.exe"))
        browser = runtime.chromium.launch(
            headless=True, executable_path=str(cached[-1]) if cached else None)
        context = browser.new_context(viewport={"width": 1280, "height": 800})
        context.add_init_script(f"({initialization})({json.dumps(state, ensure_ascii=False)})")
        page = context.new_page()
        page.on("pageerror", lambda error: errors.append(str(error)))
        try:
            page.goto(os.environ.get("LAUNCHER_UI_BASE", "http://127.0.0.1:4187/"))
            page.wait_for_selector("#homeStart:not(:disabled)")
            page.evaluate("launcherUi.navigate('model-lora')")
            page.wait_for_selector("#createLoraCategory:not(:disabled)")
            page.evaluate("window.__holdLora=true;window.__heldLora=[]")
            page.locator("#createLoraCategory").click()
            page.locator("#loraCategoryName").fill("立即显示的分类")
            page.locator("#loraCategoryForm button[type=submit]").click()
            page.wait_for_selector("[data-category-open]")
            assert page.evaluate("__heldLora.length===1 && !(window.__loraCategories||[]).length")
            assert page.locator(".category-name").inner_text() == "立即显示的分类"
            checks.append("category card appears while the create response is held")
            page.screenshot(path=str(output / "创建后立即显示.png"))
            page.evaluate("launcherLora.refresh(true)")
            page.wait_for_timeout(150)
            assert page.locator("[data-category-open]").count() == 1
            checks.append("refresh cannot remove a category being created")
            page.evaluate("window.__holdLora=false;window.__heldLora.shift()()")
            page.wait_for_function("!document.querySelector('#loraStatus').textContent.includes('正在创建')")
            assert page.locator("[data-category-open]").count() == 1
            checks.append("create acknowledgement keeps exactly one card")
            page.locator("[data-category-edit]").evaluate("element=>element.click()")
            page.locator("#loraCategoryDelete").click()
            page.locator("#loraConfirmCancel").click()
            assert page.locator("[data-category-open]").count() == 1
            checks.append("cancelling deletion preserves the card")
            page.locator("#loraCategoryDelete").click()
            page.evaluate("window.__holdLora=true")
            page.locator("#loraConfirmSave").click()
            page.wait_for_selector("[data-category-open]", state="detached")
            assert page.evaluate("__heldLora.length===1 && __loraCategories.length===1")
            checks.append("category disappears while the delete response is held")
            page.screenshot(path=str(output / "确认删除后立即消失.png"))
            page.evaluate("launcherLora.refresh(true)")
            page.wait_for_timeout(150)
            assert page.locator("[data-category-open]").count() == 0
            checks.append("refresh cannot resurrect a category being deleted")
            page.evaluate("window.__holdLora=false;window.__heldLora.shift()()")
            page.wait_for_function("!document.querySelector('#loraStatus').textContent.includes('正在删除')")
            assert page.locator("[data-category-open]").count() == 0
            checks.append("delete acknowledgement keeps the card removed")
            assert not errors, errors
            checks.append("no browser errors")
        finally:
            (output / "结果.json").write_text(json.dumps({
                "syntheticHost": True, "screenOperations": False,
                "heldResponses": True, "checks": checks, "pageErrors": errors,
            }, ensure_ascii=False, indent=2), encoding="utf-8")
            context.close()
            browser.close()
    print(json.dumps({"passed": len(checks), "report": str(output / "结果.json")}, ensure_ascii=True))


if __name__ == "__main__":
    main()
