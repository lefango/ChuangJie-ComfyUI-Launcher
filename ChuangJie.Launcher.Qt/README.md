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

只有启用测试的构建提供以下选项。`--mock` 显式选择模拟后端，`--demo-failure` 让模拟后端第一次启动失败，`--smoke` 运行 CTest 对应的交互 smoke。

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

`--data-root` 指向启动器数据目录，Qt 宿主从其中读取和保存 `settings.json`，并将 WebView2 用户数据放入 `webview2\`。开发和测试时为每个场景选取 `.runtime` 下独立的数据根目录，并为真实后端提供隔离的环境路径。正式安装时可执行文件位于 `app/`，默认数据目录位于安装根目录的 `data/`。宿主也识别旧版中文目录。显式指定数据目录时，宿主将其父目录作为模型、素材和扩展的根目录，验收时要隔离整个父目录。Qt 启动器读取 `ActiveProfileId` 对应的 `Profiles` 项，使用该项的 `PythonPath`、`ComfyPath` 和 `Launch` 设置。

主题存入 `settings.json` 的 `Theme`。窗口几何、活动会话、草稿和待重试的消息保存在 `state/qml-local-state.json`。智能体会话和模板由 Native 写入 `ai/agents-workspace.json` 和 `ai/prompt-templates.json`。首次访问智能体时读取旧 Qt 状态和旧版 WebView2 的两项 localStorage，按 ID 合并资料。也可选择旧版导出的 JSON 手动导入。运行状态、实时日志和错误显示在启动台与控制台。界面按会话游标增量读取 Native 日志，并将会话输出追加到数据根目录的 logs/yyyy-MM-dd.log。控制台可以清空屏幕显示，也可以通过系统对话框保存当前缓冲区。画布只在服务 readiness 检查成功后连接到该会话地址，WebView2 profile 位于数据目录下的 webview2。关闭窗口会停止并释放 Native session。

## Release 与独立部署

正式安装程序和便携包使用仓库的[成品装配脚本](../工具/构建成品.ps1)。下列命令用于检查 Qt 桌面宿主与 Native DLL，完整装配还需包括 Python 桥接脚本、内置节点、分享服务、扩展宿主、运行库与许可证。若中文 MSVC 的 `/showIncludes` 前缀识别异常，使用 `ninja -t deps` 检查主程序对象的依赖记录，并在修复工具链配置后执行干净重建。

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

Release 可执行文件路径为 `.runtime/qt-host/release/build/bin/ChuangJie.Launcher.Qt.exe`。独立部署路径为 `.runtime/qt-host/release/standalone/ChuangJie.Launcher.Qt.exe`。Native DLL 与 EXE 同目录。运行独立部署版本时可使用干净的系统 `PATH`，不需要把 Qt 安装目录加入全局环境。

## 后端接口

正式构建使用 `NativeLauncherBackend`。主程序依次创建后端、`LauncherAdapter` 和 QML 引擎。窗口与本地对话框由 GUI 线程处理。适配器检查命令、请求大小、参数、当前环境以及文件 URL，再将请求交给后端。具体调用和结果见[宿主命令接入](命令接入.md)。

桌面程序和 `ChuangJie.Launcher.Native.dll` 由同一 CMake 工程生成，两者放在同一目录。ABI v1 使用 UTF-8 JSON，入口包括 `cj_launcher_abi_version`、`cj_launcher_invoke`、`cj_launcher_poll_event`、`cj_launcher_free` 和 `cj_launcher_shutdown`。调用方复制结果后用 DLL 提供的释放函数归还缓冲区。耗时服务在工作线程运行，Qt 定时读取进度、日志与结果事件，通过请求标识和环境标识匹配页面。取消请求可在原任务运行期间提交。退出时停止接收新请求，取消任务、停止并释放会话，等待线程退出后卸载 DLL。

模型与 Tela 导入走 `submitFiles`。适配器只接收现有本地文件，按命令限制类型、数量和大小。模型写入前复核环境与资料库身份，写入结果不确定时需要刷新核对。图片资料库和分类封面沿用旧版的 64 MiB 上限，本地文件通过媒体桥转换成 Data URL。原版画布使用 WebView2 访问当前已就绪的 ComfyUI 会话，HTTP 与 WebSocket 共用会话地址。

启动器检查 GitHub 正式版本，API 限流时从发布页读取 `CHUANGJIE_UPDATE_V1`。仅当卸载注册表、实际启动目录和数据目录指向同一套安装时，才可执行覆盖更新。更新等待 ComfyUI 停止和后台任务结束，下载后核对文件大小及 SHA-256。便携版通过发布页获取更新。

## 迁移验收范围

使用隔离数据根、独立 ComfyUI 和正式部署目录。检查 20 个页面在 Gold、Aurora、Nebula 下的导航与首帧，旧 Light 的显示与首次读取前后配置哈希，以及修改主题后重启的持久化。单独运行模块级 `all_qmllint`、Qt CTest 和 Native CTest。

实际会话验收覆盖 GPU 探测、启动中取消、重新启动、就绪后加载原版画布、执行工作流、停止、退出释放及日志。业务验收需要核对文件、数据库和服务返回值，包括旧会话与模板、配置保存、模型与素材、组件和插件、扩展、分享与视频任务。使用带真实模型的服务验证 AI 和视频推理。安装与覆盖升级时核对保留目录、卸载行为和更新信息。

## Qt 参考

- [Qt Quick Window close handling](https://doc.qt.io/qt-6/qml-qtquick-window.html)
- [Qt Quick Test](https://doc.qt.io/qt-6/qtquicktest-index.html)
- [QByteArray](https://doc.qt.io/qt-6/qbytearray.html)
- [QJsonDocument](https://doc.qt.io/qt-6/qjsondocument.html)
- [Qt open-source licensing obligations](https://www.qt.io/licensing/open-source-lgpl-obligations)

此目录没有复用第三方项目代码。发布时应按实际链接的 Qt 组件与部署方式核对仓库中的 Qt 许可文件和适用义务。
