# 核心服务接入

## 构建

使用 MSVC x64 开发环境、Ninja 和 Qt 6.12.1。在仓库根目录运行以下命令，将 `<qt>` 替换为 Qt 的 `msvc2022_64` 安装目录。

```powershell
chcp 65001
cmake -S ChuangJie.Launcher.Native/core_services -B .runtime/core-services/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=<qt> -DBUILD_TESTING=ON
cmake --build .runtime/core-services/release --parallel 4
ctest --test-dir .runtime/core-services/release --output-on-failure --parallel 3
```

测试使用本地 Git、可创建 venv 的 Python、隔离目录、loopback HTTP 和本地 wheel。使用独立目录配置共享 Native DLL 的 ABI 测试。
设置 `CJ_PACKAGES_TEST_MINGIT_ARCHIVE` 为官方 `MinGit-2.39.2-64-bit.zip` 的完整路径可额外验证真实解包和版本。ZIP 由测试按固定 SHA-256 复核。

## 调用接口

| 功能 | CMake 目标和入口 |
| --- | --- |
| 环境检测、配置、快照、组件提交和回滚 | `cj_core_environment`，`cj/core/environment.hpp`。组件提交走 `CompositionService::invoke` |
| 首装和 Python、Git 引导 | `cj_core_bootstrap`，`cj/core/bootstrap.hpp`，`bootstrap.environment.create`、`bootstrap.tools.*` |
| 启动计划、就绪、日志和进程树 | `cj_core_launch`，`cj/core/launch.hpp`，`cj::launch_control::invoke` |
| Git、内核、插件、插件缓存 | `cj_core_repositories`，`cj/core/repositories.hpp`，`git.*`、`kernel.*`、`plugins.*` |
| venv、pip、组件候选、SageAttention | `cj_core_packages`，`cj/core/packages.hpp`，[软件包接口](packages/README.md) |
| 下载、测速和镜像 | `cj_core_network`，`src/network_transport.hpp`，`cj::network::DownloadService`、`MirrorRouter`、`DownloadMirrors` |
| 组合层 | `cj_core_composition`，`cj/core/repositories_composition.hpp`，`CompositionService::operations` 和 `invoke` |

接口同步处理 `QJsonObject`，用 `ok` 标记结果，失败返回 `code` 和 `message`。耗时操作放入后台任务。组合层的 `CompositionOptions` 以及引导和启动接口接收进度、日志或取消回调。宿主把进度推入线程安全的队列，由主线程更新界面。取消回调可从工作线程调用，应读取任务的原子标记。回调不抛异常。启动后用 `sessionId` 查询、等待就绪、停止和释放，用日志 `cursor` 继续读取。

环境检测、导入、编辑、切换和快照使用现有配置字段。涉及配置读写时传入 `SettingsPath`，指定环境时加 `ProfileId`。直接调用 `environment.create` 时由宿主提供执行器，可用 `bootstrap.environment.create` 调用内置首装执行器。

`bootstrap.environment.create` 接收空的绝对 `TargetRoot`。可以传 `SettingsPath`、`LauncherRoot`、`ProfileId`、`Name`、`Network`、`SeedPython` 和 `GitPath`。默认使用固定 ComfyUI 提交、Python 3.13.11、MinGit 2.39.2.windows.1、CUDA 13.0 PyTorch 和内核自己的 `requirements.txt`。安装布局使用 `comfyui-0.46.0`、`tools/envs/comfyui-0.46.0-py3.13.11-cu130`、`tools/downloads`、`tools/temp` 和 `data/logs`。提供 `SettingsPath` 时，依赖和本地 HTTP 健康检查均通过后才写入配置。失败结果包含 `rollback`，拥有令牌的候选 venv 可以回滚，保留内核、工具及其他文件。中断留下的非空目标需要人工核验，首装会拒绝重复写入非空目录。

指定 `sageAttention` 可将选好的 wheel 描述传给 `packages.attention.install`。覆盖目录经 CUDA 验证及 HTTP 健康检查后，返回的 profile 记录 `Launch.Attention` 和绑定到当前 `PythonPath` 的 `SageAttention`。启动时继续传同一个 `LauncherRoot`。切换 Python 后，由宿主重新检测并传入新的覆盖目录。首装的 `enforceFirstInstall: false` 仅供受控夹具使用，允许自定义提交、依赖和布局。

`kernel.switch` 附带 `dependencyRepair` 可启用独立依赖修复。提供 `settingsPath`、已存在的 `candidateRoot` 和完整活动 `profile`。离线使用 `noIndex: true` 和 `wheelDirectory`。切换后审计目标依赖，候选 venv 复用源环境的包并约束 PyTorch 组合。候选继续依赖源环境的 site-packages。配置提交前复核目标 HEAD 和取消状态，配置写入失败时回滚 Git。成功结果的 `componentRepair` 包含新配置和候选路径。插件安装返回 `requirementsPath`，宿主可用该路径发起 `packages.candidate.prepare` 的 `requirements` 操作，通过 `environment.component.commit` 激活。

## 共享入口

1. 在 `ChuangJie.Launcher.Native/CMakeLists.txt` 加入 `core_services`，让共享 DLL 链接 `cj_core_platform`、`cj_core_composition` 和 `cj_core_bootstrap`。由 `cj_core_platform` 统一编译 `config_schema.cpp`、`process_runner.cpp`、`launch_service.cpp` 和 `network_transport.cpp`，从共享 DLL 的源列表移除这四个编译单元。
2. 在 `ChuangJie.Launcher.Native/src/launcher_native.cpp` 接入 `CompositionService` 和 `cj::bootstrap::invoke`，将组合层与引导层 `operations()` 加入 `capabilities`。首装走 `bootstrap.environment.create`。若宿主通过普通 `environment.create` 调用首装，请在启动时注册执行器。已有低阶 `launch.start/status/logs/stop/release` 请求可继续通过同一个进程会话表处理。
3. 沿用 `include/chuangjie_launcher_native.h` 的 ABI v1 导出、UTF-8 JSON 和现有内存释放规则。在公共调度层关联操作 ID，桥接进度、日志和取消。业务服务和 QML 使用同一调度层。
4. 宿主持有每个环境的启动和变更互斥，串行处理内核切换、组件提交、回滚与启动。C# 与 Native 过渡期间，由宿主统一协调配置写入。Native 原子替换和锁保护 Native 调用。
5. 组件版本目录及 SageAttention/Triton wheel 选择沿用现有可信托管目录。宿主把选定的版本、URL 和摘要交给 Native。SageAttention 仅在实际运行时和逐卡 CUDA 检查通过后启用。
