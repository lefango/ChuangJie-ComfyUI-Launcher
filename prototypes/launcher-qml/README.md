# LauncherQmlPrototype

这是 ComfyUI-Launcher P1-U01 的独立 Qt Quick 原型。它只使用内存中的 `MockLauncher` 状态，展示启动、停止、模拟故障后重试、导航、主题和运行日志。原型不读取用户配置，不解析生产桥接协议，不启动 ComfyUI，也不连接网络。

## 本机开发环境

本机验证使用 Qt 6.12.1 MSVC x64、Visual Studio 18 BuildTools 的 MSVC x64 环境、CMake 4.3.1-msvc1 和 Ninja 1.13.2。

Qt 安装目录为 `D:\software\ai\orca\gongzuoqu\gongju\kaifagongju\Qt-Workbench\qt\6.12.1\msvc2022_64`。本机未找到约定优先检查的 `D:\software\ai\codex\kaifagongju`。其他机器可替换 Qt、CMake、Ninja 和 `vcvars64.bat` 的目录，构建仍需匹配的 Qt 6.12.1 MSVC x64 与 MSVC x64 工具环境。

在 Windows x64 开发终端中，从 worktree 根目录执行以下命令。

```powershell
$qtRoot = 'D:\software\ai\orca\gongzuoqu\gongju\kaifagongju\Qt-Workbench\qt\6.12.1\msvc2022_64'
$cmake = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$vcVars = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
$build = (Join-Path (Get-Location) '.runtime\p1-u01\build')
$releaseBuild = (Join-Path (Get-Location) '.runtime\p1-u01\build-release')
$standalone = (Join-Path (Get-Location) '.runtime\p1-u01\standalone')

cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" -S "' + (Join-Path (Get-Location) 'prototypes\launcher-qml') + '" -B "' + $build + '" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_MAKE_PROGRAM="' + $ninja + '" -DCMAKE_PREFIX_PATH="' + $qtRoot + '" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON')
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" --build "' + $build + '" --config Debug --parallel')

cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" -S "' + (Join-Path (Get-Location) 'prototypes\launcher-qml') + '" -B "' + $releaseBuild + '" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MAKE_PROGRAM="' + $ninja + '" -DCMAKE_PREFIX_PATH="' + $qtRoot + '" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON')
cmd /c ('call "' + $vcVars + '" && "' + $cmake + '" --build "' + $releaseBuild + '" --config Release --parallel')

$standaloneExe = Join-Path $standalone 'LauncherQmlPrototype.exe'
New-Item -ItemType Directory -Force -Path $standalone | Out-Null
Copy-Item (Join-Path $releaseBuild 'bin\LauncherQmlPrototype.exe') $standaloneExe -Force
$windeployqt = Join-Path $qtRoot 'bin\windeployqt.exe'
& $windeployqt --release --no-translations --qmldir (Join-Path (Get-Location) 'prototypes\launcher-qml\qml') --dir $standalone $standaloneExe
```

`standalone` 目录包含 Release 程序及其 Qt Quick 运行依赖，可直接双击启动。目标系统需要安装适用于 MSVC x64 的 Visual C++ 2015–2022 Redistributable。正常启动保留窗口，正常停止按钮和启动中的停止按钮都只改变内存模拟状态。

```powershell
& (Join-Path $standalone 'LauncherQmlPrototype.exe')
```

复查路径如下。

- 点击“启动 ComfyUI”，观察“准备环境”“启动服务”“服务已就绪”三个阶段和日志追加。
- 在启动进行中点击“停止”，确认状态回到“已停止”，进度和日志记录停止动作。
- 点击“模拟故障启动”，再点击“再次启动”，确认错误提示保留原因且重试可以到达“服务已就绪”。
- 点击“运行日志”和“设置”导航，再在设置页切换主题，确认页面颜色和日志区域随状态更新。
- 使用 `--smoke` 在 offscreen 平台运行交互检查。程序注入 `MockLauncher`，核对 Qt Quick 窗口和 adapter 身份，并通过 QML 控件信号走过启动中停止、正常启动与停止、模拟故障后重试、页面导航和主题切换，完成后以零退出码结束。

```powershell
$previousQpaPlatform = $env:QT_QPA_PLATFORM
try {
    $env:QT_QPA_PLATFORM = 'offscreen'
    $smoke = Start-Process -FilePath $standaloneExe -ArgumentList '--smoke' -Wait -PassThru
    Write-Output "standalone_smoke_exit_code=$($smoke.ExitCode)"
} finally {
    $env:QT_QPA_PLATFORM = $previousQpaPlatform
}
```

Debug 配置与构建均通过，最终交互 smoke 返回码为 `0`。该检查覆盖启动中停止、正常启动到 100% 后停止、模拟故障 banner、故障重试、日志列表、导航及设置页主题切换。Debug 窗口在 Qt `bin` 加入进程 `PATH` 后可见，标题为“创界 · ComfyUI 启动器（QML 原型）”。

Release standalone 使用 `windeployqt --release --no-translations --qmldir` 部署，命令退出码为 `0`。在 `PATH` 只含 Windows 系统目录且没有 Qt 环境变量的进程中，standalone `--smoke` 返回码为 `0`。同一干净环境下普通窗口成功显示，标题为“创界 · ComfyUI 启动器（QML 原型）”，随后正常关闭并以退出码 `0` 结束。部署目录未包含 MSVC Redistributable DLL，因此其他 Windows 主机需要安装对应运行库。

## C++ 与 QML 边界

`main.cpp` 通过 `QQmlApplicationEngine::setInitialProperties` 注入由 C++ 拥有的 `MockLauncher`。`QML_ELEMENT` 与 `QML_UNCREATABLE` 在 `qt_add_qml_module` 登记的头文件中声明该类型，使 QML 能使用强类型属性与枚举，同时禁止 QML 自行构造 adapter。adapter 生命周期覆盖 QML engine。QML 根组件使用 `required property MockLauncher adapter` 接收这个实例。

正式 P0 尚需统一以下边界。当前原型只模拟相似的状态和动作，不对接或解析正式协议。

| 边界 | 当前正式宿主可观察到的内容 | P0 仍需明确的内容 |
| --- | --- | --- |
| status | `{type, message, running, launchState, taskBusy, comfyAddress}`。完整 `snapshot.state` 另含 `appVersion, launcherUpdate, theme, currentProfileId, profiles, environment, launch, settings, tela, versions, mirrors, plugins, packages, componentPages, attention, canRollbackComponents, diagnostics, logs, requiredPluginName, extensions`。 | 状态枚举和值域、字段可空性、事件与 snapshot 的权威关系、启动和停止阶段。 |
| progress | 基础事件包含 `{type, detail, percent, bytesPerSecond, remainingSeconds}`。其他发送方还会使用 `operation, title, cancellable`。结束事件为 `{type: "progressDone", operation?}`。 | 必填与可选字段、单位和值域、同一任务的标识、取消能力、完成/取消/失败的终止事件及进度复位。 |
| log | 单条事件为 `{type: "log", line}`，批量快照为 `{type: "logs", logs}`。 | 时间、级别、来源字段，追加顺序、上限、批量更新规则和清空行为。 |
| error | 现有 `ReportWebUiError` 通过 `{type: "toast", message}` 显示脱敏摘要，并写入诊断日志。当前没有统一的独立 error event。 | 结构化 code、所属命令与 requestId、可重试/可取消标记、脱敏规则和 UI 展示范围。 |
| command | 前端 envelope 为 `{command, payload}`。宿主有命令白名单，已确认启动、停止和进度取消名称为 `launcher.start`、`launcher.stop`、`progress.cancel`，部分命令校验 `profileId`。 | 完整命令表和各 payload schema、返回/事件关联规则、环境绑定、长度上限、取消与幂等语义。 |

这些观察来自源 worktree 的 `.planning/2026-12-27-launcher-cpp23-migration-plan/p0-external-contracts.md`、`frontend/src/bridge/contracts.ts:72-78`、`ChuangJie.Launcher.App/MainWindow.WebUi.cs:189-255,270-272`、`ChuangJie.Launcher.App/MainWindow.WebUiCommands.cs:12-43` 和 `ChuangJie.Launcher.Core/LauncherUiMessageParser.cs:5-35`。具体确认字段和待冻结事项以 P0 统一维护结果为准。P1-U02 的正式协议接入和 P1-U03 的 WebEngine/WebView2 画布保留后续实现。

本原型没有复制第三方实现代码。Qt 的开源与商业许可说明以项目 `ChuangJie.Launcher.Native/Qt-LICENSE.txt` 和 [Qt 开源许可说明](https://www.qt.io/licensing/open-source-lgpl-obligations) 为准，分发前仍需按实际使用的 Qt 组件核对许可义务。

Qt API 参考

- [qt_add_qml_module](https://doc.qt.io/qt-6/qt-add-qml-module.html)
- [QQmlApplicationEngine::setInitialProperties](https://doc.qt.io/qt-6/qqmlapplicationengine.html)
- [QML and C++ integration](https://doc.qt.io/qt-6/qtqml-cppintegration-definetypes.html)
- [Qt open-source licensing](https://www.qt.io/licensing/open-source-lgpl-obligations)
