# 创界 Qt Quick 启动器宿主

这是一个独立的 Windows x64 Qt Quick 宿主，使用 `ChuangJie.Launcher` 模块加载 QML，并通过 C++ `LauncherAdapter` 连接后端。当前 `MockLauncherBackend` 仅在内存中模拟状态与事件，不读取或写入正式配置，也不启动 ComfyUI。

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
```

构建文件均位于 Git 忽略的 `.runtime/qt-host/`。

## Debug 与 CTest

配置并构建启用 Qt Test smoke 的 Debug 版本。

```powershell
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" -S "' + $source + '" -B "' + $debugBuild + '" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_MAKE_PROGRAM="' + $ninja + '" -DCMAKE_PREFIX_PATH="' + $qtRoot + '" -DBUILD_TESTING=ON')
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" --build "' + $debugBuild + '" --config Debug --parallel')
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" -E chdir "' + $debugBuild + '" ctest --output-on-failure')
```

CTest 以 offscreen 平台和 Basic 控件样式运行，并给测试进程设置 Qt `bin` 目录的 `PATH`。QtTest 详细结果写到 `.runtime/qt-host/build-debug/bin/smoke-output.txt`。覆盖项包括控件鼠标点击、启动失败及重试、启动/停止/取消、状态快照、进度与日志、进度终止事件匹配、导航、环境标识、命令白名单、旧环境拒绝、本地文件接受与远端 URL 拒绝，以及活动任务和失败态下关闭收束。

普通 Debug 窗口可以这样启动。`--demo-failure` 让第一次启动进入模拟失败，便于手动检查错误提示和重试。

```powershell
$debugExe = Join-Path $debugBuild 'bin\ChuangJie.Launcher.Qt.exe'
$previousPath = $env:Path
try {
    $env:Path = (Join-Path $qtRoot 'bin') + [IO.Path]::PathSeparator + $env:Path
    & $debugExe
    & $debugExe --demo-failure
} finally {
    $env:Path = $previousPath
}
```

## Release 与独立部署

Release 正式运行目标关闭 smoke 代码后构建，并使用 `windeployqt` 收集 Qt Quick 运行依赖。

```powershell
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" -S "' + $source + '" -B "' + $releaseBuild + '" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MAKE_PROGRAM="' + $ninja + '" -DCMAKE_PREFIX_PATH="' + $qtRoot + '" -DBUILD_TESTING=OFF')
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" --build "' + $releaseBuild + '" --config Release --parallel')
$releaseExe = Join-Path $releaseBuild 'bin\ChuangJie.Launcher.Qt.exe'
New-Item -ItemType Directory -Force -Path $standalone | Out-Null
Copy-Item $releaseExe (Join-Path $standalone 'ChuangJie.Launcher.Qt.exe') -Force
$windeployqt = Join-Path $qtRoot 'bin\windeployqt.exe'
& $windeployqt --release --no-translations --qmldir (Join-Path $source 'qml') --dir $standalone (Join-Path $standalone 'ChuangJie.Launcher.Qt.exe')
```

Release executable 路径为 `.runtime/qt-host/release/build/bin/ChuangJie.Launcher.Qt.exe`。独立部署路径为 `.runtime/qt-host/release/standalone/ChuangJie.Launcher.Qt.exe`。运行独立部署版本时可使用干净的系统 `PATH`，不需要把 Qt 安装目录加入全局环境。

## 后端接口

`LauncherAdapter` 通过引用持有 `LauncherBackend`。`main.cpp` 先构造后端，再构造 adapter，最后构造 QML engine，确保依赖对象的析构顺序安全。后端方法在 GUI 线程接收 `requestSnapshot()`、`execute(command, payload)`、`submitFiles(command, payload, localPaths)` 与 `requestShutdown()`。异步工作完成后通过 `eventReceived(event)` 回传状态或结果，所有关闭工作完成后发出 `shutdownComplete()`。真实后端可替换 `main.cpp` 中 `MockLauncherBackend` 的构造，适配器和 QML 保持通过该接口通信。

当前模拟后端实现 `launcher.start`、`launcher.stop`、`console.stop`、`progress.cancel`、`console.cancel`、`settings.setTheme`，以及 `models.move` 和 `tela.importAsset` 的文件校验反馈。其它登记在白名单中的命令由 adapter 明确反馈当前宿主未实现。

仓库当前已提交的 Native C ABI v1 提供 `config.read`、`config.save` 和 `process.prepare`。`process.prepare` 只规范化 pip 参数和子进程 Python 环境变量，不启动或终止进程。并行 worktree 中尚未提交的进程 runner 不属于已冻结接口，因此此宿主当前没有真实 ComfyUI 进程生命周期接入。

文件拖放入口把本地 URL 列表交给 `submitFiles`，adapter 再限制命令、环境、文件类型和数量后传递本地路径。普通 `{command,payload}` JSON 消息不接受额外脚本字段，也不能代替文件对象通道。

## Qt 参考

- [Qt Quick Window close handling](https://doc.qt.io/qt-6/qml-qtquick-window.html)
- [Qt Quick Test](https://doc.qt.io/qt-6/qtquicktest-index.html)
- [QByteArray](https://doc.qt.io/qt-6/qbytearray.html)
- [QJsonDocument](https://doc.qt.io/qt-6/qjsondocument.html)
- [Qt open-source licensing obligations](https://www.qt.io/licensing/open-source-lgpl-obligations)

此目录没有复用第三方项目代码。发布时应按实际链接的 Qt 组件与部署方式核对仓库中的 Qt 许可文件和适用义务。
