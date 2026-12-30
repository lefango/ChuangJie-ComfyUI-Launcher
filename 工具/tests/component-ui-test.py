"""Offscreen browser contract tests; no launcher, downloads or user environments.

Run: python 工具/tests/component-ui-test.py
Uses installed Python Playwright and its headless Chromium. All host messages
are fixtures: passing these tests does not verify real component installation.
"""
import copy
import os
import unittest
from pathlib import Path
from playwright.sync_api import sync_playwright

UI = Path(__file__).resolve().parents[2] / "ChuangJie.Launcher.App" / "ui"
COMPONENTS = ("python", "torch", "packages", "git")
STAMP = "2026-12-06T12:00:00Z"


def component(name, **changes):
    page = dict(component=name, key=f"a:{name}:source", detection=None,
                options=[], hasCatalog=False, loading=False, error=None,
                detectedAt=None, catalogAt=None, catalogCompatibility="fixture-compatible")
    page.update(changes)
    return page


def detected():
    return dict(pythonPath="D:/isolated/a/Scripts/python.exe", pythonVersion="3.12.9",
                basePythonPath="D:/tools/python/python.exe", isVenv=True,
                pythonTag="cp312", platform="win_amd64", gitPath="D:/tools/git/git.exe",
                gitVersion="2.48.1.windows.1", torchVersion="2.6.0+cu124",
                torchVisionVersion="0.21.0+cu124", torchAudioVersion="2.6.0+cu124",
                cudaRuntime="12.4", driverVersion="570.0", driverCuda="12.8",
                toolkitVersion="12.6", cudaAvailable=True, warnings=[],
                packages=[dict(name="numpy", version="2.2.0"), dict(name="torch", version="2.6.0+cu124"), dict(name="pip", version="25.3")])


def snapshot(profile="a", pages=None, **changes):
    state = dict(currentProfileId=profile, environment=dict(id=profile, comfyPath=f"D:/{profile}/ComfyUI", pythonPath=f"D:/isolated/{profile}/Scripts/python.exe"),
                 profiles=[dict(id=x, name=x) for x in ("a", "b")], theme="gold", appVersion="test",
                 running=False, taskBusy=False, launchState="Stopped", canRollbackComponents=True,
                 versions=[], plugins=[], packages=[], logs=[],
                 componentPages=pages if pages is not None else {})
    state.update(changes)
    return dict(type="snapshot", state=state)


class ComponentUI(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.pw = sync_playwright().start()
        executable = os.environ.get("COMPONENT_UI_CHROMIUM")
        if not executable and not Path(cls.pw.chromium.executable_path).exists():
            shells = sorted((Path(os.environ["LOCALAPPDATA"]) / "ms-playwright").glob(
                "chromium_headless_shell-*/chrome-headless-shell-win64/chrome-headless-shell.exe"))
            executable = str(shells[-1]) if shells else None
        cls.browser = cls.pw.chromium.launch(headless=True, executable_path=executable)

    @classmethod
    def tearDownClass(cls):
        cls.browser.close()
        cls.pw.stop()

    def setUp(self):
        self.context = self.browser.new_context(viewport=dict(width=1100, height=800))
        self.page = self.context.new_page()
        self.errors = []
        self.page.on("pageerror", lambda error: self.errors.append(str(error)))
        self.page.add_init_script("""window.sent=[]; window.hostListeners=[];
            window.chrome={webview:{postMessage:m=>window.sent.push(m),
            addEventListener:(type,listener)=>window.hostListeners.push(listener)}};
            window.host=m=>window.hostListeners.forEach(fn=>fn({data:m}));""")
        self.page.goto(UI.as_uri() + "/index.html")
        self.page.wait_for_function("!!window.launcherUi")

    def tearDown(self):
        self.context.close()
        self.assertEqual(self.errors, [])

    def host(self, message):
        self.page.evaluate("message=>window.host(message)", message)

    def nav(self, name):
        self.page.evaluate("name=>window.launcherUi.navigate(name)", name)

    def text(self, selector):
        return self.page.locator(selector).inner_text()

    def ready(self, name="python", **changes):
        pages = {c: component(c, detection=detected(), detectedAt=STAMP, hasCatalog=True,
                              catalogAt=STAMP, options=[dict(id=f"{c}-test-id", version="9.9.9", detail="Compatible fixture", source="fixture")])
                 for c in COMPONENTS}
        pages[name].update(changes)
        self.host(snapshot(pages=pages))
        self.nav(name)
        return pages

    def test_navigation_and_keyboard(self):
        self.assertEqual(self.page.locator("#tabs button").all_text_contents(), ["一键启动", "版本管理"])
        self.assertFalse(self.page.locator(".rail-btn[data-section=extensions]").is_visible())
        self.assertFalse(self.page.locator(".rail-btn[data-section=versions]").is_visible())
        for name in ("versions", "plugins", *COMPONENTS):
            self.nav(name)
            self.assertEqual(self.text("#tabs .active"), "版本管理")
            self.assertEqual(self.page.locator("#versionTabs button").all_text_contents(),
                             ["内核", "插件", "Python", "PyTorch / CUDA", "依赖包", "Git"])
            self.assertTrue(self.page.locator(f"#page-{name}").is_visible())
        self.page.locator("#versionTabs button").nth(0).focus()
        self.page.keyboard.press("ArrowRight")
        self.assertEqual(self.text("#versionTabs .active"), "插件")
        self.page.keyboard.press("End")
        self.assertEqual(self.text("#versionTabs .active"), "Git")
        self.nav("home")
        self.assertFalse(self.page.locator("#versionTabs").is_visible())
        self.nav("extensions")
        self.assertTrue(self.page.locator("#page-home").is_visible())

    def test_first_load_auto_refresh_and_failure_retry(self):
        self.host(snapshot())
        for name in COMPONENTS:
            self.nav(name)
            self.assertIn("加载", self.text(f"#page-{name}"))
            self.assertTrue(self.page.evaluate("name=>sent.some(m=>m.command==='components.refresh' && m.payload.component===name && m.payload.background===true)", name))
        pages = {"python": component("python", error="timeout fixture")}
        self.host(dict(type="components", profileId="a", pages=pages))
        self.nav("python")
        self.assertIn("timeout fixture", self.text("#page-python"))
        self.assertIn("重试", self.text("#page-python"))
        self.assertEqual(self.page.locator('#page-python [data-command="components.install"]').count(), 0)

    def test_cached_list_error_empty_and_install_protocol(self):
        pages = self.ready()
        self.assertIn("3.12.9", self.text("#pythonDetection"))
        self.assertIn("D:/isolated/a/Scripts/python.exe", self.text("#pythonDetection"))
        self.assertIn("缓存", self.text("#pythonStatus"))
        self.page.locator('#page-python [data-command="components.install"]').click()
        self.assertEqual(self.page.evaluate("sent.at(-1)"), dict(command="components.install", payload=dict(component="python", id="python-test-id")))
        # Failed refresh with an empty payload must keep the successful catalog.
        self.host(dict(type="components", profileId="a", pages={"python": component("python", error="offline fixture")}))
        self.assertIn("9.9.9", self.text("#pythonRows"))
        self.assertIn("offline fixture", self.text("#pythonStatus"))
        # A newer successful empty catalog really clears the list.
        pages["python"].update(options=[], catalogAt="2026-12-06T13:00:00Z")
        self.host(dict(type="components", profileId="a", pages=pages))
        self.assertIn("无适用版本", self.text("#pythonRows"))

    def test_all_component_cache_errors_and_compatibility_invalidation(self):
        pages = self.ready()
        for name in COMPONENTS:
            self.nav(name)
            self.host(dict(type="components", profileId="a", pages={name: {
                **pages[name], "error": "offline / timeout / cancelled", "loading": False}}))
            self.assertIn("offline / timeout / cancelled", self.text(f"#{name}Status"))
            self.assertIn("numpy" if name == "packages" else "9.9.9", self.text(f"#{name}Rows"))
            self.assertIn("缓存", self.text(f"#{name}Status"))
            self.host(dict(type="components", profileId="a", pages={name: {
                **pages[name], "hasCatalog": False, "catalogCompatibility": "changed", "options": []}}))
            if name != "packages":
                self.assertIn("9.9.9", self.text(f"#{name}Rows"))
                self.assertTrue(self.page.locator(f'#page-{name} [data-command="components.install"]').is_disabled())
            else:
                self.page.locator("#componentPackageName").fill("numpy==2.2.1")
                self.assertTrue(self.page.locator('#componentPackageForm [data-action="install"]').is_disabled())

    def test_snapshot_replaces_all_pages_and_rollback_permissions(self):
        pages = self.ready()
        self.host(snapshot("b", canRollbackComponents=False))
        for name in COMPONENTS:
            self.nav(name)
            self.assertNotIn("9.9.9", self.text(f"#{name}Rows"))
            self.assertNotIn("D:/isolated/a", self.text(f"#{name}Detection"))
            self.assertTrue(self.page.locator(f'#page-{name} [data-command="components.rollback"]').is_disabled())
        self.host(dict(type="components", profileId="a", pages=pages))
        self.assertNotIn("3.12.9", self.text("#pythonDetection"))
        # A restart restores the host's persisted snapshot without manual refresh.
        self.page.reload()
        self.page.wait_for_function("!!window.launcherUi")
        self.host(snapshot(pages=pages))
        for name in COMPONENTS:
            self.nav(name)
            self.assertIn("numpy" if name == "packages" else "9.9.9", self.text(f"#{name}Rows"))

    def test_component_option_ids_and_successful_redetection(self):
        pages = self.ready()
        for name in ("python", "torch", "git"):
            self.nav(name)
            self.page.locator(f'#page-{name} [data-command="components.install"]').click()
            self.assertEqual(self.page.evaluate("sent.at(-1)"), dict(command="components.install", payload=dict(component=name, id=f"{name}-test-id")))
        updated = copy.deepcopy(pages)
        updated["python"]["detection"]["pythonVersion"] = "3.13.8"
        updated["python"]["detection"]["pythonPath"] = "D:/isolated/new/Scripts/python.exe"
        updated["python"]["detectedAt"] = "2026-12-06T15:00:00Z"
        updated["packages"]["detection"]["packages"] = [dict(name="numpy", version="2.2.1")]
        updated["packages"]["detectedAt"] = "2026-12-06T15:00:00Z"
        self.host(dict(type="components", profileId="a", pages=updated))
        self.nav("python")
        self.assertIn("3.13.8", self.text("#pythonDetection"))
        self.assertIn("D:/isolated/new", self.text("#pythonDetection"))
        self.nav("packages")
        self.assertIn("2.2.1", self.text("#packagesRows"))

    def test_current_markers_require_timed_detection_and_exact_combination(self):
        pages = self.ready()
        for name, version in (("python", "3.12.9"), ("git", "2.48.1.windows.1")):
            pages[name]["options"][0]["version"] = version
            self.host(snapshot(pages=pages))
            self.nav(name)
            self.assertEqual(self.page.locator(f"#{name}Rows .is-current").count(), 1)
            button = self.page.locator(f'#{name}Rows [data-command="components.install"]')
            self.assertEqual(button.inner_text(), "当前")
            self.assertTrue(button.is_disabled())
        option = dict(id="exact-torch", version="2.6.0+cu124", detail="exact fixture", source="fixture",
                      packages=["torch==2.6.0+cu124", "torchvision==0.21.0+cu124", "torchaudio==2.6.0+cu124"], cuda="12.4")
        pages["torch"]["options"] = [option]
        self.host(snapshot(pages=pages))
        self.nav("torch")
        self.assertEqual(self.page.locator("#torchRows .is-current").count(), 1)
        self.assertTrue(self.page.locator('#torchRows [data-command="components.install"]').is_disabled())
        for changes in (dict(cuda="12.6"), dict(packages=["torch==2.6.0+cu124", "torchvision==0.21.1+cu124", "torchaudio==2.6.0+cu124"]),
                        dict(packages=["torch==2.6.0", "torchvision==0.21.0+cu124", "torchaudio==2.6.0+cu124"])):
            pages["torch"]["options"] = [{**option, **changes}]
            self.host(snapshot(pages=pages))
            self.assertEqual(self.page.locator("#torchRows .is-current").count(), 0)
        # Without a detection time even a matching cached version is not fact.
        for name in ("python", "git", "torch"):
            pages[name].update(key=f"undetected:{name}", detectedAt=None)
        self.host(snapshot(pages=pages))
        for name in ("python", "git", "torch"):
            self.assertEqual(self.page.locator(f"#{name}Rows .is-current").count(), 0)

    def test_component_progress_and_readonly_running_snapshot(self):
        pages = self.ready("torch")
        self.host(snapshot(pages=pages, running=True, launchState="Running"))
        self.assertTrue(self.page.locator('#torchRows [data-command="components.install"]').is_disabled())
        self.assertIn("2.6.0+cu124", self.text("#torchDetection"))
        self.host(dict(type="progress", operation="componentUpdate", title="环境组件更新", detail="验证隔离环境", percent=None))
        self.assertEqual(self.text("#dependencyName"), "环境组件更新")
        self.assertIn("验证隔离环境", self.text("#dependencyDetail"))
        self.page.locator("#progressCancel").click()
        self.assertEqual(self.page.evaluate("sent.at(-1)"), dict(command="progress.cancel", payload=dict(operation="componentUpdate")))
        self.host(dict(type="progressDone", operation="componentUpdate"))
        self.assertFalse(self.page.locator("#dependencyProgress").is_visible())

    def test_corrupt_cache_input_and_twelve_routes(self):
        self.host(snapshot(pages={"python": "corrupt", "git": None}))
        self.nav("python")
        self.assertIn("加载", self.text("#page-python"))
        for name in ("home", "advanced", "environment", "patches", "versions", "plugins", *COMPONENTS, "console", "settings"):
            self.nav(name)
            self.assertEqual(self.page.locator(".page.active").count(), 1)
            self.assertTrue(self.page.locator(f"#page-{name}").is_visible())
        self.assertTrue(self.page.evaluate("sent.some(m=>m.command==='kernel.refresh' && m.payload.background===true)"))
        self.page.wait_for_function("sent.some(m=>m.command==='plugins.refresh' && m.payload.background===true)")

    def test_profile_isolation_and_stale_messages(self):
        pages = self.ready()
        self.host(snapshot("b"))
        self.assertNotIn("3.12.9", self.text("#page-python"))
        self.host(dict(type="components", profileId="a", currentProfileId="a", pages=pages))
        self.assertNotIn("9.9.9", self.text("#pythonRows"))
        b = component("python", key="b:python", detection={**detected(), "pythonVersion": "3.13.2"},
                      detectedAt="2026-12-06T14:00:00Z", catalogAt="2026-12-06T14:00:00Z",
                      hasCatalog=True, options=[dict(id="new", version="new", detail="", source="")])
        self.host(dict(type="components", profileId="b", pages={"python": b}))
        stale = copy.deepcopy(b)
        stale.update(detection=detected(), detectedAt=STAMP, catalogAt=STAMP,
                     options=[dict(id="old", version="old", detail="", source="")])
        self.host(dict(type="components", profileId="b", pages={"python": stale}))
        self.assertIn("3.13.2", self.text("#pythonDetection"))
        self.assertEqual(self.text("#pythonRows").count("old"), 0)
        self.assertTrue(self.page.evaluate("sent.some(m=>m.command==='components.refresh' && m.payload.component==='python')"))

    def test_packages_and_protected_torch(self):
        self.ready()
        self.nav("packages")
        pip_row = self.page.locator("#packagesRows tr").filter(has_text="pip")
        self.assertEqual(pip_row.locator('button[data-command="components.package"]:enabled').count(), 0)
        self.ready("packages")
        self.page.locator("#componentPackageSearch").fill("numpy")
        self.assertIn("numpy", self.text("#packagesRows"))
        self.assertNotIn("torch", self.text("#packagesRows"))
        self.page.locator("#componentPackageName").fill("numpy==2.2.1")
        self.page.locator('[data-command="components.package"][data-action="install"]').click()
        self.assertEqual(self.page.evaluate("sent.at(-1)"), dict(command="components.package", payload=dict(action="install", package="numpy==2.2.1")))
        self.host(dict(type="status", running=False, taskBusy=False, launchState="Stopped"))
        self.page.locator('#packagesRows [data-action="update"]').click()
        self.assertEqual(self.page.evaluate("sent.at(-1)"), dict(command="components.package", payload=dict(action="update", package="numpy")))
        self.host(dict(type="status", running=False, taskBusy=False, launchState="Stopped"))
        self.page.locator('#packagesRows [data-action="uninstall"]').click()
        self.assertEqual(self.page.evaluate("sent.at(-1)"), dict(command="components.package", payload=dict(action="uninstall", package="numpy")))
        self.host(dict(type="status", running=False, taskBusy=False, launchState="Stopped"))
        self.page.locator("#componentPackageName").fill("torch==2.6.0")
        self.page.locator('[data-command="components.package"][data-action="install"]').click()
        self.assertTrue(self.page.locator("#page-torch").is_visible())
        self.assertNotEqual(self.page.evaluate("sent.at(-1).command"), "components.package")

    def test_controls_busy_running_missing_detection_and_rollback(self):
        pages = self.ready()
        install = self.page.locator('#page-python [data-command="components.install"]')
        self.assertTrue(install.is_enabled())
        for status in [dict(taskBusy=True), dict(running=True), dict(launchState="Starting")]:
            self.host({"type": "status", "running": False, "taskBusy": False, "launchState": "Stopped", **status})
            self.assertTrue(install.is_disabled())
        self.host(dict(type="status", running=False, taskBusy=False, launchState="Stopped"))
        pages["python"].update(detection=None, detectedAt=None, key="changed-path")
        self.host(dict(type="components", profileId="a", pages=pages))
        self.assertTrue(install.is_disabled())
        self.ready()
        self.page.locator('#page-python [data-command="components.rollback"]').click()
        self.assertEqual(self.page.evaluate("sent.at(-1)"), dict(command="components.rollback", payload={}))

    def test_themes_responsive_torch_details_and_progress_regression(self):
        self.ready("torch")
        text = self.text("#page-torch")
        for value in ("2.6.0+cu124", "0.21.0+cu124", "12.4", "12.6", "570.0", "Toolkit", "驱动"):
            self.assertIn(value, text)
        for theme in ("gold", "aurora", "nebula"):
            self.page.evaluate("theme=>launcherUi.setTheme(theme)", theme)
            for width, height in ((1280, 900), (800, 600), (480, 720)):
                self.page.set_viewport_size(dict(width=width, height=height))
                self.assertTrue(self.page.locator("#versionTabs").is_visible())
                self.assertTrue(self.page.evaluate("document.documentElement.scrollWidth <= innerWidth"))
        self.host(dict(type="progress", operation="pluginUpdate", detail="Fixture", percent=None, title="插件测试"))
        self.assertIn("插件测试", self.text("#dependencyName"))
        self.assertTrue(self.page.locator("#dependencyFill").evaluate("e=>e.classList.contains('indeterminate')"))
        self.host(dict(type="progressDone", operation="pluginUpdate"))
        self.assertFalse(self.page.locator("#dependencyProgress").is_visible())

    def attention_state(self, **changes):
        value = dict(profileId="a", pythonPath="D:/isolated/a/Scripts/python.exe", loading=False,
                     available=False, version="", tritonVersion="", error=None, message="需要准备组件")
        value.update(changes)
        return value

    def attention_message(self, value, **envelope):
        self.host({"type": "attention", "profileId": value["profileId"],
                   "pythonPath": value["pythonPath"], "state": value, **envelope})

    def test_sage_default_auto_check_throttle_and_manual_retry(self):
        self.assertIn("未检测", self.page.locator('#page-advanced [data-attention-status]').inner_text())
        self.host(snapshot())
        count = lambda: self.page.evaluate("()=>sent.filter(m=>m.command==='attention.check').length")
        self.assertEqual(count(), 1)
        self.nav("advanced"); self.nav("packages"); self.nav("advanced")
        self.assertEqual(count(), 1)
        self.attention_message(self.attention_state(error="check failure fixture"))
        self.nav("packages")
        self.assertEqual(count(), 1)
        self.page.locator('#page-packages [data-command="attention.check"]').click()
        self.assertEqual(self.page.evaluate("()=>sent.at(-1)"), dict(command="attention.check", payload={}))
        self.assertEqual(count(), 2)
        self.attention_message(self.attention_state())
        self.page.evaluate("()=>{window.sageTestTime=Date.now()+2000;Date.now=()=>window.sageTestTime;}")
        self.nav("advanced")
        self.assertEqual(count(), 3)

    def test_sage_profile_path_isolation_snapshot_and_message(self):
        value = self.attention_state(available=True, version="2.2.0", tritonVersion="3.3.0", message="组件已就绪")
        self.host(snapshot(attention=value));self.nav("advanced")
        status = '#page-advanced [data-attention-status]'
        self.assertIn("2.2.0", self.text(status));self.assertIn("3.3.0", self.text(status))
        self.attention_message({**value, "version": "WRONG"}, profileId="b")
        self.assertNotIn("WRONG", self.text(status))
        self.attention_message({**value, "pythonPath": "D:/other/python.exe", "version": "WRONG"})
        self.assertNotIn("WRONG", self.text(status))
        self.attention_message({**value, "version": "2.3.0", "pythonPath": "d:\\ISOLATED\\a\\Scripts\\python.exe"})
        self.assertIn("2.3.0", self.text(status))
        self.host(snapshot("b", attention=value))
        self.assertNotIn("2.3.0", self.text(status));self.assertNotIn("2.2.0", self.text(status))
        changed = snapshot("b")
        changed["state"]["environment"]["pythonPath"] = "D:/isolated/b2/python.exe"
        self.host(changed)
        self.attention_message(self.attention_state(profileId="b", pythonPath="D:/isolated/b/Scripts/python.exe", version="OLD-PATH"))
        self.assertNotIn("OLD-PATH", self.text(status))

    def test_sage_loading_error_install_and_busy_guards(self):
        self.host(snapshot(taskBusy=True));self.nav("advanced")
        check = self.page.locator('#page-advanced [data-command="attention.check"]')
        install = self.page.locator('#page-advanced [data-command="attention.install"]')
        self.assertTrue(check.is_disabled());self.assertTrue(install.is_disabled())
        self.assertFalse(self.page.evaluate("()=>sent.some(m=>m.command==='attention.check')"))
        self.host(dict(type="status", running=True, taskBusy=False, launchState="Running"))
        self.assertTrue(self.page.evaluate("()=>sent.some(m=>m.command==='attention.check')"))
        self.attention_message(self.attention_state(error="missing sage fixture", message="请安装 / 修复"))
        self.assertIn("missing sage fixture", self.text('#page-advanced [data-attention-status]'))
        self.assertTrue(check.is_enabled());self.assertTrue(install.is_disabled())
        self.host(dict(type="status", running=False, taskBusy=False, launchState="Stopped"))
        self.assertTrue(install.is_enabled());install.click()
        self.assertEqual(self.page.evaluate("()=>sent.at(-1)"), dict(command="attention.install", payload={}))
        self.attention_message(self.attention_state(loading=True, message="正在安装"))
        self.assertTrue(check.is_disabled());self.assertTrue(install.is_disabled())
        self.attention_message(self.attention_state(available=True, version="2.2.0", tritonVersion="3.3.0", message="安装完成"))
        self.assertIn("安装完成", self.text('#page-advanced [data-attention-status]'))
        self.assertTrue(install.is_enabled())

    def test_sage_timeout_retry_and_state_without_inner_identity(self):
        self.page.clock.install()
        self.host(snapshot());self.nav("advanced")
        value = self.attention_state(loading=True)
        self.attention_message(value)
        self.page.clock.fast_forward(30001)
        self.assertIn("检测超时", self.text('#page-advanced [data-attention-status]'))
        check = self.page.locator('#page-advanced [data-command="attention.check"]')
        self.assertTrue(check.is_enabled());check.click()
        self.assertEqual(self.page.evaluate("()=>sent.at(-1)"), dict(command="attention.check", payload={}))
        # The envelope can own the identity; the state still cannot override it.
        self.host(dict(type="attention", profileId="a", pythonPath=value["pythonPath"],
                       state=dict(loading=False, available=True, version="2.4.0", tritonVersion="3.4.0")))
        self.assertIn("2.4.0", self.text('#page-advanced [data-attention-status]'))
        self.assertNotIn("检测超时", self.text('#page-advanced [data-attention-status]'))
        self.attention_message(self.attention_state(profileId="b", version="WRONG-INNER"), profileId="a")
        self.assertNotIn("WRONG-INNER", self.text('#page-advanced [data-attention-status]'))

    def test_sage_notice_layout_keyboard_and_themes(self):
        self.host(snapshot(attention=self.attention_state()))
        self.nav("advanced")
        text = self.text("#page-advanced")
        for value in ("GPU", "自动准备", "woct0rdho", "triton-windows", "不是官方上游", "独立组件目录", "不替换 PyTorch"):
            self.assertIn(value, text)
        for theme in ("gold", "aurora", "nebula"):
            self.page.evaluate("theme=>launcherUi.setTheme(theme)", theme)
            for width, height in ((1280,900),(800,600),(480,720)):
                self.page.set_viewport_size(dict(width=width,height=height))
                for route in ("advanced", "packages"):
                    self.nav(route)
                    self.assertTrue(self.page.evaluate("()=>document.documentElement.scrollWidth<=innerWidth"))
                    self.assertTrue(self.page.locator(f'#page-{route} [data-attention-status]').is_visible())
        self.attention_message(self.attention_state())
        self.nav("advanced")
        self.page.locator('#page-advanced [data-command="attention.check"]').focus()
        self.page.keyboard.press("Enter")
        self.assertEqual(self.page.evaluate("()=>sent.at(-1).command"), "attention.check")
        self.nav("packages")
        self.assertEqual(self.page.locator("#versionTabs button").count(),6)
        self.assertEqual(self.text("#tabs .active"), "版本管理")


if __name__ == "__main__":
    unittest.main(verbosity=2)
