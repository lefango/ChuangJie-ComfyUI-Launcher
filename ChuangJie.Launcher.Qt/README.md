# 创界 Qt Quick 启动器宿主

这是一个 Windows x64 Qt Quick 宿主，使用 ChuangJie.Launcher 模块加载 QML，并通过 C++ LauncherAdapter 连接 Native ABI v1 后端。正常运行默认读取 settings.json、启动和管理真实 ComfyUI 进程，状态与日志来自 Native launch session。MockLauncherBackend 保留给 --mock、--smoke 和 --demo-failure。ComfyUI 运行且目标设为 canvas 时，工作台内嵌 WebView2 原版画布。

## 构建环境

工程使用 Qt 6.12.1 MSVC x64、CMake、Ninja 和 MSVC x64。以下工具路径来自本机已有 Qt 原型，可按安装位置调整。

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

CTest 以 offscreen 平台和 Basic 控件样式运行，并给测试进程设置 Qt `bin` 目录的 `PATH`。QtTest 详细结果写到 `.runtime/qt-host/build-debug/bin/smoke-output.txt`。覆盖项包括控件鼠标点击、启动失败及重试、启动/停止/取消、状态快照、进度与日志、进度终止事件匹配、导航、环境标识、命令白名单、旧环境拒绝、本地文件接受与远端 URL 拒绝，以及活动任务和失败态下关闭收束。

默认入口使用 Native ABI v1。`--mock` 显式选择模拟后端，`--demo-failure` 让模拟后端第一次启动失败，`--smoke` 运行 CTest 对应的交互 smoke。

```powershell
$debugExe = Join-Path $debugBuild 'bin\ChuangJie.Launcher.Qt.exe'
$previousPath = $env:Path
try {
    $env:Path = (Join-Path $qtRoot 'bin') + [IO.Path]::PathSeparator + $env:Path
    & $debugExe --data-root 'D:/path/to/launcher-data'
    & $debugExe --mock
    & $debugExe --demo-failure
} finally {
    $env:Path = $previousPath
}
```

`--data-root` 指向启动器数据目录，Qt 宿主从其中读取和保存 `settings.json`，并将 WebView2 用户数据放入 `webview2\`。为复用 WPF 启动器当前配置，应把参数设为同一安装的数据目录。未传参数时 Qt 使用自身 `QStandardPaths::AppLocalDataLocation`，不会自动寻找 WPF 安装数据。Qt 启动器读取 `ActiveProfileId` 对应的 `Profiles` 项，使用该项的 `PythonPath`、`ComfyPath` 和 `Launch` 设置。

运行状态、实时日志和错误显示在启动台与运行日志页。Native session 日志随会话保存在内存中，界面按游标增量读取。画布只在服务 readiness 检查成功后连接到该会话地址，WebView2 profile 位于数据目录下的 webview2。关闭窗口会停止并释放 Native session。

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

Release executable 路径为 `.runtime/qt-host/release/build/bin/ChuangJie.Launcher.Qt.exe`。独立部署路径为 `.runtime/qt-host/release/standalone/ChuangJie.Launcher.Qt.exe`。Native DLL 与 EXE 同目录。运行独立部署版本时可使用干净的系统 `PATH`，不需要把 Qt 安装目录加入全局环境。

## 后端接口

`LauncherAdapter` 通过引用持有 `LauncherBackend`。`main.cpp` 先构造后端，再构造 adapter，最后构造 QML engine，确保依赖对象的析构顺序安全。后端方法在 GUI 线程接收 `requestSnapshot()`、`execute(command, payload)`、`submitFiles(command, payload, localPaths)` 与 `requestShutdown()`。异步工作完成后通过 `eventReceived(event)` 回传状态或结果，所有关闭工作完成后发出 `shutdownComplete()`。真实后端可替换 `main.cpp` 中 `MockLauncherBackend` 的构造，适配器和 QML 保持通过该接口通信。

当前模拟后端实现 `launcher.start`、`launcher.stop`、`console.stop`、`progress.cancel`、`console.cancel`、`settings.setTheme`，以及 `models.move` 和 `tela.importAsset` 的文件校验反馈。其它登记在白名单中的命令由 adapter 明确反馈当前宿主未实现。

Native ABI v1 由同一 CMake 构建生成 `ChuangJie.Launcher.Native.dll`，与 Qt 可执行文件输出到同一个 `bin` 目录。Qt 后端通过 `ChuangJieLauncherNative_GetApi` 加载 ABI，调用配置读写与 launch session 的 start、status、stop、release 接口。启动参数以 `-u main.py --disable-auto-launch` 开头，再附加监听地址、端口和配置的启动选项。服务 readiness 成功后，画布加载该 session 返回的 ComfyUI 地址。状态、进度和增量日志由 session status 响应更新，界面展示在启动台和运行日志页。关闭宿主会停止并释放 session。

文件拖放入口把本地 URL 列表交给 `submitFiles`，adapter 再限制命令、环境、文件类型和数量后传递本地路径。普通 `{command,payload}` JSON 消息不接受额外脚本字段，也不能代替文件对象通道。

## Qt 参考

- [Qt Quick Window close handling](https://doc.qt.io/qt-6/qml-qtquick-window.html)
- [Qt Quick Test](https://doc.qt.io/qt-6/qtquicktest-index.html)
- [QByteArray](https://doc.qt.io/qt-6/qbytearray.html)
- [QJsonDocument](https://doc.qt.io/qt-6/qjsondocument.html)
- [Qt open-source licensing obligations](https://www.qt.io/licensing/open-source-lgpl-obligations)

此目录没有复用第三方项目代码。发布时应按实际链接的 Qt 组件与部署方式核对仓库中的 Qt 许可文件和适用义务。
