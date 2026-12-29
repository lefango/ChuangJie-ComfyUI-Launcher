# LauncherCanvasHost

Windows prototype for hosting the original ComfyUI canvas in a Qt Quick window. Qt Quick provides the small test shell and embeds a native WebView2 child window with WindowContainer. The WebView2 top-level document navigates directly to the supplied loopback address. It does not proxy or rewrite the document, so the browser resolves its original origin, relative resources, HTTP API and WebSocket endpoints from the ComfyUI page.

The active address accepts http://localhost or http://127.0.0.1 with any port and path, without authority credentials. Navigation stays on the exact scheme, host and effective port. Main-frame or sub-frame HTTP(S) navigation outside that origin is canceled and emitted as externalNavigationRequested, which the QML shell opens with the system browser. Other schemes are canceled. New-window requests are always handled by the host. HTTP(S) targets without credentials are emitted to the system browser, while other schemes are blocked.

WebView2 PermissionRequested events are recorded in the optional event log. Only LoopbackNetwork from the active exact HTTP origin can be allowed. Other permission kinds and origins are denied, and loopback permission is not saved in the profile. Stop or address change immediately increments the controller generation, stops navigation, hides the native child window and closes the controller. Late environment/controller callbacks and stale navigation events are discarded.

With no --profile-dir, CanvasHost creates a QTemporaryDir and removes it when the host object is destroyed. A supplied --profile-dir is preserved for inspection and must be unique to the test process. The prototype does not add host objects, injected scripts, application bridge messaging or production launcher integration.

## Reusable QML surface

The embedding interface is the C++ CanvasHost QObject plus a Qt Quick WindowContainer. Give the QML engine a CanvasHost instance as the canvasHost context property, then place WindowContainer with window: canvasHost.webWindow in the canvas area. The host exposes running, address and message properties, setRunning(bool), setAddress(string), and externalNavigationRequested(url). It owns the native window, profile lifecycle and WebView2 controller. The bundled Main.qml is only a small example shell around that interface.

## Build

The prototype uses Qt 6.12.1 MSVC x64 and the Microsoft WebView2 SDK NuGet package version 1.0.4443.33. Fetch and verify the SDK package into the ignored .runtime directory:

```powershell
pwsh -File prototypes/launcher-canvas/tools/bootstrap-webview2-sdk.ps1
```

Configure and build from a Visual Studio x64 developer environment:

```powershell
$qtRoot = 'D:\software\ai\orca\gongzuoqu\gongju\kaifagongju\Qt-Workbench\qt\6.12.1\msvc2022_64'
$build = Join-Path (Get-Location) '.runtime\launcher-canvas\build-final'
cmake -S prototypes/launcher-canvas -B $build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=$qtRoot
cmake --build $build --config Debug
ctest --test-dir $build --output-on-failure
```

If the SDK was extracted elsewhere, set WEBVIEW2_SDK_ROOT to its package root before configuring.

## CLI

```text
LauncherCanvasHost.exe [--running] [--url http://127.0.0.1:8188/] [--profile-dir <directory>] [--event-log <file>] [--capture-only] [--smoke]
```

--running creates the WebView2 controller and navigates. Without it, the shell starts stopped. --url is validated before the QML shell is created. --profile-dir isolates WebView2 data and keeps it on disk for inspection. Without that argument the host owns a temporary profile and removes it on destruction. --event-log appends tab-separated events for navigation, permission requests and running state. --capture-only records intercepted external HTTP(S) navigation without launching a system browser, for fixture runs. --smoke runs deterministic URL/origin policy checks and verifies QML root creation without opening WebView2.

## Run the WebView2 fixture

Start the loopback fixture, then launch the host from another PowerShell window:

~~~powershell
python -X utf8 prototypes/launcher-canvas/fixture/fixture.py --host 127.0.0.1 --port 18188
~~~

~~~powershell
$qtRoot = 'D:/software/ai/orca/gongzuoqu/gongju/kaifagongju/Qt-Workbench/qt/6.12.1/msvc2022_64'
$build = Join-Path (Get-Location) '.runtime/launcher-canvas/build-final'
$env:PATH = (Join-Path $qtRoot 'bin') + ';' + $env:PATH
& (Join-Path $build 'bin/LauncherCanvasHost.exe') --running --url http://127.0.0.1:18188/ --capture-only --event-log (Join-Path $build 'fixture-events.tsv')
~~~

--capture-only keeps external navigation and popup checks inside the host event log without opening a system browser. Remove that option when manually checking the shell's external-browser handoff.

The QML shell must explicitly connect its running control to canvasHost.setRunning(bool), its address control to canvasHost.setAddress(string), and externalNavigationRequested(url) to the chosen external-navigation handler. The C++ host exposes these controls and signal but does not supply application-specific controls or decide how the final launcher opens external links.

The built application needs the matching Qt 6.12.1 runtime DLLs, Qt Quick QML modules and platform plugins, and the MSVC runtime. WebView2 needs the installed Evergreen Runtime. The host links the SDK's static WebView2 loader, so the loader DLL does not need to be shipped. The SDK package is a build-time dependency.

The fixture evidence and its limits are recorded in [验收记录.md](验收记录.md).

## Engine comparison

| Area | Qt WebEngine in Qt Quick | Direct WebView2 in this prototype |
| --- | --- | --- |
| Windows engine | Qt's Chromium-based WebEngine runtime, with QtWebEngineProcess and Qt WebEngine QML plugin files. It adds a browser runtime to the Qt deployment and requires review of the Qt WebEngine and bundled third-party license notices. | Microsoft Edge WebView2 Runtime plus the WebView2 SDK headers and loader library at build time. This prototype uses SDK 1.0.4443.33 and the installed runtime. |
| QML integration | WebEngineView is a Qt Quick item. The Qt API exposes navigation requests, new-window requests, profiles and permission requests. | The host exposes a QWindow through CanvasHost.webWindow. QML embeds it using WindowContainer. The host handles WebView2 COM events for top-level and frame navigation, new windows and permissions. |
| Native window behavior | Content participates as a Qt Quick item in the scene graph. | WindowContainer embeds a native child HWND. Qt documents native stacking and clipping constraints for this integration, so overlays, transforms and focus transitions need UI-level checks. |
| Origin and traffic | Directly navigating the top-level WebEngineView to the loopback URL should preserve that HTTP origin. Relative fetch() and WebSocket URLs are resolved by the page. Navigation handlers do not filter ordinary subresource or API requests. | Directly navigating the top-level WebView2 document preserves the original loopback origin. Relative HTTP API and WebSocket requests remain page traffic and are not treated as navigation events by the host. |
| Permission policy | The optional Qt check denies every permissionRequested event. A production policy would need explicit decisions for the permission types the app uses. | The host allows only LoopbackNetwork requests from the active exact HTTP origin. Other permission kinds and origins are denied, and the allowance is not persisted. |

Qt WebView is a separate QML abstraction whose Windows backend uses WebView2. It is not a third browser engine between these two choices. The Qt WebView API offers a smaller cross-platform surface than direct WebView2, so it should be checked against the required navigation and permission controls before adoption.

The base Qt 6.12.1 kit at D:/software/ai/orca/gongzuoqu/gongju/kaifagongju/Qt-Workbench/qt/6.12.1/msvc2022_64 did not include Qt WebEngine. An isolated runtime QML extension is present under .runtime/launcher-canvas-qtwebengine-only/6.12.1/msvc2022_64. Inspection found Qt6WebEngineCore.dll, Qt6WebEngineQuick.dll, QtWebEngineProcess.exe and qml/QtWebEngine/qtwebenginequickplugin.dll. The extension is not installed into the base Qt kit and was not added to the launcher build.

The optional engine-check target was built with the base Qt 6.12.1 kit. Its QML source imports QtWebEngine, uses an off-the-record profile and directs navigation to the same loopback fixture as the WebView2 host. The runtime probe did not produce a reliable WebEngineView load or console log, and its fixture requests could not be attributed to that process in the shared test session. This is build evidence only. It does not establish Qt WebEngine origin, HTTP, WebSocket, navigation or permission behavior.

## Optional Qt WebEngine comparison run

The local comparison extension was staged in the ignored .runtime directory. Build the small optional probe in a Visual Studio x64 developer environment:

~~~powershell
$qtRoot = 'D:/software/ai/orca/gongzuoqu/gongju/kaifagongju/Qt-Workbench/qt/6.12.1/msvc2022_64'
$build = Join-Path (Get-Location) '.runtime/launcher-canvas/engine-check-build'
cmake -S prototypes/launcher-canvas/engine-check -B $build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DQt6_DIR=(Join-Path $qtRoot 'lib/cmake/Qt6')
cmake --build $build --config Debug
~~~

Start one fixture in a PowerShell window:

~~~powershell
python -X utf8 prototypes/launcher-canvas/fixture/fixture.py --host 127.0.0.1 --port 18188
~~~

Run the comparison in another PowerShell window with the isolated QML extension paths:

~~~powershell
$qtRoot = 'D:/software/ai/orca/gongzuoqu/gongju/kaifagongju/Qt-Workbench/qt/6.12.1/msvc2022_64'
$webEngineRoot = Join-Path (Get-Location) '.runtime/launcher-canvas-qtwebengine-only/6.12.1/msvc2022_64'
$build = Join-Path (Get-Location) '.runtime/launcher-canvas/engine-check-build'
$env:PATH = (Join-Path $webEngineRoot 'bin') + ';' + (Join-Path $qtRoot 'bin') + ';' + $env:PATH
$env:QML_IMPORT_PATH = (Join-Path $webEngineRoot 'qml') + ';' + (Join-Path $qtRoot 'qml')
$env:QML2_IMPORT_PATH = $env:QML_IMPORT_PATH
$env:QT_PLUGIN_PATH = (Join-Path $webEngineRoot 'plugins') + ';' + (Join-Path $qtRoot 'plugins')
$env:QTWEBENGINEPROCESS_PATH = Join-Path $webEngineRoot 'bin/QtWebEngineProcess.exe'
& (Join-Path $build 'LauncherCanvasQtWebEngineCheck.exe') --url http://127.0.0.1:18188/ --duration-ms 12000
~~~

The probe prints QTWEBENGINE load, page-console messages for the resolved origin and fixture calls, navigation decisions, permission denials and popup requests when those events actually occur. A zero exit code only means the configured timer elapsed. Count the run as a browser check only when the output includes the load and page-level evidence and the fixture log shows matching HTTP or WebSocket requests. The probe exercises same-origin child navigation, a cross-port navigation, an external popup request, API calls and a denied geolocation request. It does not exercise an iframe or the --frame-deny response variant.

## Origin and frame behavior

Both hosts navigate the web view directly to the supplied loopback address as a top-level document. This keeps the document origin equal to the scheme, host and port in the URL. Relative static resources, HTTP API requests and WebSocket connections then resolve against that origin. The navigation handlers govern document navigation, including frame navigation where the API exposes it, and do not filter ordinary fetch() or WebSocket traffic.

frame-ancestors and X-Frame-Options govern embedding in a frame. They do not prevent a page from being loaded as the top-level document. In the build-check WebView2 run, the --frame-deny fixture loaded as a top-level page with HTTP 200. The response preserved both CSP and X-Frame-Options, and the document retained the original loopback origin. An iframe-versus-top-level comparison remains untested.

## Verification limits

The latest build-final CTest run passed the host-reported policy test. The recorded WebView2 fixture runtime events came from the earlier .runtime/launcher-canvas/build-check executable and remain runtime evidence for that binary. They include the page origin, same-origin navigation, relative HTTP APIs, POST origin headers and WebSocket handshake. A capture-only run recorded cancellation of cross-port and HTTPS top-level navigation and interception of an external popup request. It did not launch the system browser for those checks. The runtime permission test observed geolocation denial. Exact-origin LoopbackNetwork allowance and mismatched-origin denial are currently covered by the host policy test, not by a browser permission prompt.

The Qt WebEngine probe built successfully but did not produce attributable page-load evidence in the shared session. Its browser checks remain unverified. Neither engine has a completed iframe embedding comparison or an interactive focus, resize, DPI scaling, clipping and overlay comparison. The available evidence supports the direct WebView2 prototype as the current integration path, while leaving these items open for the UI and runtime acceptance pass.

## Official references

- [Qt WebEngine overview](https://doc.qt.io/qt-6/qtwebengine-overview.html), [Qt WebEngine Quick](https://doc.qt.io/qt-6/qtwebengine-quick.html), [WebEngineView QML type](https://doc.qt.io/qt-6/qml-qtwebengine-webengineview.html) and [WebEngineProfile QML type](https://doc.qt.io/qt-6/qml-qtwebengine-webengineprofile.html) describe the Qt Quick integration, navigation and permission APIs.
- [Qt WebEngine licensing](https://doc.qt.io/qt-6/qtwebengine-licensing.html) lists the module licensing and third-party notices relevant to deployment.
- [Qt WindowContainer QML type](https://doc.qt.io/qt-6/qml-qtquick-windowcontainer.html) documents embedding a native window in Qt Quick and the native stacking limitations.
- [Qt WebView overview](https://doc.qt.io/qt-6/qtwebview-index.html) and [Qt WebView Windows implementation](https://github.com/qt/qtwebview/tree/dev/src/plugins/windows) cover the separate cross-platform API and its WebView2 backend.
- [WebView2 documentation](https://learn.microsoft.com/en-us/microsoft-edge/webview2/) and [runtime distribution guidance](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/distribution) cover the SDK/runtime model. The [navigation events guide](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/navigation-events) and [PermissionRequested API](https://learn.microsoft.com/en-us/microsoft-edge/webview2/reference/win32/icorewebview2#add_permissionrequested) describe the host events used here.
