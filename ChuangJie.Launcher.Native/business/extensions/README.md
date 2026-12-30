# 启动器扩展兼容宿主

`cj::business::extensions` 提供 C++23 `ExtensionManager` 和 .NET 10 扩展宿主。原有
`ILauncherModule`、注册接口与 `SampleExtension` 继续由托管运行时承载。
扩展宿主引用原 `ChuangJie.Launcher.Core`，同一托管进程中的扩展可以按原接口共享服务对象。
Native 与托管宿主之间使用 UTF-8 JSON Lines 传输目录、参数、命令和事件。

在 CMake 业务聚合构建中链接 `cj::business::extensions`，发布装配把构建输出的完整
`sidecar` 目录安装到 `extension-host`。配置 `ExtensionHostOptions` 时，将
`executablePath` 指向该目录中的 `ChuangJie.Launcher.ExtensionHost.exe`，
并传入安装的 `extensionsRoot`、数据根目录及隔离的临时根目录。

| 宿主操作 | 接口 |
| --- | --- |
| 启动、刷新、关闭 | `start`、`restart`、`stop`，使用 `catalogJson` 取得快照数据 |
| 运行扩展命令 | `executeCommandAsync(commandId, profile)`，用请求 ID 关联 `requestFinished` |
| 构建启动命令 | `collectArguments(profile)`，按结果顺序追加参数并传播失败 |
| 启停 ComfyUI | 工作进程启动前调用 `BeforeLaunch`、就绪后调用 `AfterReady`、停止前调用 `BeforeStop` |
| 取消 | `cancelRequest(requestId)`，或向同步接口传入取消标志 |

目录包括 pages、commands、hooks、argumentProviders、services 和 failures。托管错误保留
`code/error`，事件通过 `eventReceived` 交给宿主。超时或取消后，管理器回收无法及时
退出的扩展进程，后续任务可启动新的宿主。扩展是用户安装的可执行代码，运行权限沿用当前用户。

现阶段保留旧 DLL 与接口。退役旧扩展需要单独决策。隔离验收构建并实载原 SampleExtension
及测试 DLL，覆盖命令、参数提供器、钩子、服务注册冲突、取消、超时和宿主恢复。
