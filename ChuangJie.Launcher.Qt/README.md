# 创界 Qt Quick 启动器宿主

Windows x64 Qt Quick 宿主使用 ChuangJie.Launcher 模块加载 QML，经 LauncherAdapter 连接 Native ABI v1。正式运行时使用原配置格式、真实 ComfyUI 会话和 WebView2 原版画布。QML 覆盖启动台、控制台、环境与组件、插件、模型和 LoRA、素材和输出、智能体和 AI、工作画布以及设置等页面。Gold（黑曜鎏金）、Aurora（极光冰境）和 Nebula（绮紫星轨）共用主题状态。读取旧配置中的 Light（云水青瓷）时按 Gold 显示，主动选择主题时保存新值。逐条接入状态见[宿主命令接入](命令接入.md)。

## 构建环境

工程使用 C++23、Qt 6.12.1 MSVC x64、CMake 和 Ninja。Qt 套件需包含 Qt Quick、Quick Controls、Quick Dialogs、Qt Multimedia 和 Qt Image Formats。以下路径可按本机安装位置调整。

```powershell
$qtRoot = 'D:\software\ai\orca\gongzuoqu\gongju\kaifagongju\Qt-Workbench\qt\6.12.1\msvc2022_64'
$cmake = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$vcVars = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
$source = Join-Path (Get-Location) 'ChuangJie.Launcher.Qt'
$debugBuild = Join-Path (Get-Location) '.runtime\qt-host\build-debug'
$releaseBuild = Join-Path (Get-Location) '.runtime\qt-host\release\build'
$standalone = Join-Path (Get-Location) '.runtime\qt-host\release\standalone'
$webView2 = Join-Path (Get-Location) '.runtime\packages\Microsoft.Web.WebView2.1.0.4443.33'
```

构建文件均位于 Git 忽略的 `.runtime/qt-host/`。先从 NuGet 安装 Microsoft.Web.WebView2 1.0.4443.33 包，再把 `$webView2` 设为解压后的包根目录。可用 NuGet CLI 获取包。

```powershell
$nugetPackages = Join-Path (Get-Location) '.runtime\packages'
& nuget.exe install Microsoft.Web.WebView2 -Version 1.0.4443.33 -OutputDirectory $nugetPackages
```

配置 CMake 时通过 `-DWEBVIEW2_SDK_ROOT="$webView2"` 传入该目录。SDK 需要包含 `build/native/include/WebView2.h` 和 `build/native/x64/WebView2LoaderStatic.lib`。配置值可来自同名环境变量，也可通过 CMake cache 参数提供。运行画布还需要系统已安装 Microsoft Edge WebView2 Runtime。

## Debug 与 CTest

配置并构建启用 Qt Test smoke 的 Debug 版本。

```powershell
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" -S "' + $source + '" -B "' + $debugBuild + '" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_MAKE_PROGRAM="' + $ninja + '" -DCMAKE_PREFIX_PATH="' + $qtRoot + '" -DWEBVIEW2_SDK_ROOT="' + $webView2 + '" -DBUILD_TESTING=ON')
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" --build "' + $debugBuild + '" --config Debug --parallel')
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" -E chdir "' + $debugBuild + '" ctest --output-on-failure')
```

CTest 以 offscreen 平台和 Basic 控件样式运行，并给测试进程设置 Qt `bin` 目录的 `PATH`。QtTest 详细结果写到 `.runtime/qt-host/build-debug/bin/smoke-output.txt`。覆盖项包括控件鼠标点击、启动失败及重试、启动/停止/取消、状态快照、进度与日志、进度终止事件匹配、导航、环境标识、命令白名单、旧环境拒绝、本地文件接受与远端 URL 拒绝，以及活动任务和失败态下关闭收束。启用测试时还会通过本地 Python fixture 验证真实 Native 启停、运行时切换主题、尾部日志和会话释放。

默认入口使用 Native ABI v1。`--mock` 显式选择模拟后端，`--demo-failure` 让模拟后端第一次启动失败，`--smoke` 运行 CTest 对应的交互 smoke。

```powershell
$debugExe = Join-Path $debugBuild 'bin\ChuangJie.Launcher.Qt.exe'
$previousPath = $env:Path
try {
    $env:Path = (Join-Path $qtRoot 'bin') + [IO.Path]::PathSeparator + $env:Path
    & $debugExe --data-root (Join-Path (Get-Location) '.runtime/qt-host/native-data')
    & $debugExe --mock --data-root (Join-Path (Get-Location) '.runtime/qt-host/mock-data')
    & $debugExe --demo-failure --data-root (Join-Path (Get-Location) '.runtime/qt-host/failure-data')
} finally {
    $env:Path = $previousPath
}
```

`--data-root` 指向启动器数据目录，Qt 宿主从其中读取和保存 `settings.json`，并将 WebView2 用户数据放入 `webview2\`。开发和测试时为每个场景选取 `.runtime` 下独立的数据根目录，并为真实后端提供隔离的环境路径。未传该参数时，正式宿主使用可执行文件同目录的 `data`，烟雾测试使用临时隔离目录。Qt 启动器读取 `ActiveProfileId` 对应的 `Profiles` 项，使用该项的 `PythonPath`、`ComfyPath` 和 `Launch` 设置。

主题存入 settings.json 的 Theme。窗口几何、智能体工作区和草稿保存到数据根目录下的 state/qml-local-state.json。智能体页面可显式选择旧版 localStorage 导出的 JSON。运行状态、实时日志和错误显示在启动台与控制台。界面按会话游标增量读取 Native 日志，并将会话输出追加到数据根目录的 logs/yyyy-MM-dd.log。控制台可以清空屏幕显示，也可以通过系统对话框保存当前缓冲区。画布只在服务 readiness 检查成功后连接到该会话地址，WebView2 profile 位于数据目录下的 webview2。关闭窗口会停止并释放 Native session。

## Release 与独立部署

Release 正式运行目标关闭 smoke 代码后构建，并使用 `windeployqt` 收集 Qt Quick 运行依赖。

```powershell
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" -S "' + $source + '" -B "' + $releaseBuild + '" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MAKE_PROGRAM="' + $ninja + '" -DCMAKE_PREFIX_PATH="' + $qtRoot + '" -DWEBVIEW2_SDK_ROOT="' + $webView2 + '" -DBUILD_TESTING=OFF')
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" --build "' + $releaseBuild + '" --config Release --parallel')
$releaseExe = Join-Path $releaseBuild 'bin\ChuangJie.Launcher.Qt.exe'
New-Item -ItemType Directory -Force -Path $standalone | Out-Null
Copy-Item $releaseExe (Join-Path $standalone 'ChuangJie.Launcher.Qt.exe') -Force
Copy-Item (Join-Path $releaseBuild 'bin\ChuangJie.Launcher.Native.dll') $standalone -Force
$windeployqt = Join-Path $qtRoot 'bin\windeployqt.exe'
& $windeployqt --release --no-translations --qmldir (Join-Path $source 'qml') --dir $standalone (Join-Path $standalone 'ChuangJie.Launcher.Qt.exe')
```

部署时确认 imageformats/qwebp.dll 来自与应用匹配的 Qt 6.12.1 x64 套件，三套内置场景图使用 WebP。Qt Multimedia 用于 Tela 和输出视频预览，部署目录应包含 windeployqt 收集的多媒体依赖。

Release executable 路径为 `.runtime/qt-host/release/build/bin/ChuangJie.Launcher.Qt.exe`。独立部署路径为 `.runtime/qt-host/release/standalone/ChuangJie.Launcher.Qt.exe`。Native DLL 与 EXE 同目录。运行独立部署版本时可使用干净的系统 `PATH`，不需要把 Qt 安装目录加入全局环境。

## 后端接口

`LauncherAdapter` 通过引用持有 `LauncherBackend`。`main.cpp` 先构造后端，再构造 adapter，最后构造 QML engine，确保依赖对象的析构顺序安全。后端方法在 GUI 线程接收 `requestSnapshot()`、`execute(command, payload)`、`submitFiles(command, payload, localPaths)` 与 `requestShutdown()`。异步工作完成后通过 `eventReceived(event)` 回传状态或结果，所有关闭工作完成后发出 `shutdownComplete()`。正式入口默认构造 NativeLauncherBackend，Mock 与正式后端通过同一接口向 QML 派发状态。

模拟后端覆盖启停、启动失败与重试、取消、环境切换、会话内设置、设备样例和日志清空。模型和 Tela 文件入口返回文件校验反馈。具体覆盖范围见[宿主命令接入](命令接入.md)。

Native ABI v1 由同一 CMake 构建生成 `ChuangJie.Launcher.Native.dll`，与 Qt 可执行文件输出到同一个 `bin` 目录。Qt 后端通过 `cj_launcher_abi_version`、`cj_launcher_invoke` 和 `cj_launcher_free` 读取 ABI 版本并调用配置读写与 launch session 的 start、status、stop、release 接口。启动参数以 `-u main.py --disable-auto-launch` 开头，再附加监听地址、端口和配置的启动选项。服务 readiness 成功后，画布加载该 session 返回的 ComfyUI 地址。状态、进度和增量日志由 session status 响应更新，界面展示在启动台和运行日志页。关闭宿主会停止并释放 session。

模型和 Tela 的文件拖放入口把本地 URL 列表交给 `submitFiles`，adapter 再限制命令、环境、文件类型和数量后传递本地路径。素材图片和分类封面由 Qt 读取本地文件，校验格式和旧版的 64 MiB 上限，保留原始字节并转换为 `materials.request` 所需的 Data URL。素材页逐张打开拖入的图片，保存失败时保留待同步的修改。普通 `{command,payload}` JSON 消息不接受额外脚本字段，也不能代替文件对象通道。

## 迁移验收范围

旧版 20 条路由均有 Qt 页面入口。组件、版本、插件、模型、素材、AI 与 Tela 的真实业务结果依赖共享 Native ABI 接入。当前独立 Qt 构建可验证页面导航、草稿、文件选择和边界校验、服务失败反馈，以及真实配置、会话与原版画布。模型封面可选择和预览，上传及卡片缩略图依赖资料服务。

Qt 6.12.1、MSVC x64 与 Ninja 的 Release 构建、模块级 qmllint 和 CTest 在隔离目录中通过。截图采集覆盖三个主题、20 条路由、1280×800 和 1040×680 两种逻辑尺寸，以及 200% DPI 和 Qt 150% 缩放。WPF 对照仍可见侧栏图标、部分字号与间距、设置表单和业务数据状态的差异。

真实会话验收使用隔离 Python fixture 验证启停、末尾日志、取消、异常后重试和退出，以及 WebView2 同源 HTTP POST 与 WebSocket。正式宿主已验证运行时改主题、保存失败恢复、重启读取主题、日期日志和系统日志保存。环境管理使用两个隔离目录验证了环境切换、路径编辑、重启恢复、移除配置，以及系统目录对话框的取消和导入。无限画布已验证初次绘制、拖动、缩放和重置。ComfyUI 自身的依赖安装、GPU 和实际工作流需要在集成后使用独立 ComfyUI 环境验收。

## Qt 参考

- [Qt Quick Window close handling](https://doc.qt.io/qt-6/qml-qtquick-window.html)
- [Qt Quick Test](https://doc.qt.io/qt-6/qtquicktest-index.html)
- [QByteArray](https://doc.qt.io/qt-6/qbytearray.html)
- [QJsonDocument](https://doc.qt.io/qt-6/qjsondocument.html)
- [Qt open-source licensing obligations](https://www.qt.io/licensing/open-source-lgpl-obligations)

此目录没有复用第三方项目代码。发布时应按实际链接的 Qt 组件与部署方式核对仓库中的 Qt 许可文件和适用义务。
