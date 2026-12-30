# C++23 启动器业务服务

业务库可独立构建，也可以由 Native 宿主通过 `add_subdirectory(business)` 引入。公开头位于各模块的 `include/cj/business` 下。集成时链接需要的 `cj::business::*` 目标，保留 P0 Native C ABI v1 的结构布局、缓冲区所有权和错误语义。现有 JSON 请求由宿主适配，以下 C++ 类是适配层的调用入口。

## 构建

在 MSVC x64 开发环境中运行，`$qt` 指向 Qt 6.12.1 的 msvc2022_64 目录。Windows 下默认构建扩展宿主和分享密码兼容程序，需要 .NET 10 SDK。运行两者需要 .NET 10，分享密码兼容程序还需要 ASP.NET Core 10。独立验收的输出和临时文件放在工作树的 `.runtime`。

```powershell
cmake -S ChuangJie.Launcher.Native/business -B .runtime/business-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$qt" -DBUILD_TESTING=ON
cmake --build .runtime/business-release --config Release
ctest --test-dir .runtime/business-release -C Release --output-on-failure --no-tests=error
```

可用 `-DCJ_BRIDGE_FIXTURE_SOURCE=<路径>` 指向独立节点源码的 lora 服务目录。设置后，生产脚本集成测试将服务源码复制到临时 ComfyUI 夹具，通过 C++ 客户端执行原版 `lora_bridge.py` 和 `model_bridge.py`。将 `TEMP` 和 `TMP` 指向工作树内已有的隔离临时目录。

| CMake 目标 | 入口 | 数据与适配 |
| --- | --- | --- |
| `cj::business::models` | `cj::business::models::ModelsService`、`BridgeClient`、`ModelFileMover` | Python Bridge stdin/stdout、在线 LoRA、共享 mods 与资料身份。见 [模型接口](models/README.md) |
| `cj::business::media` | `cj::media::MediaLibrary`、`OutputMedia` | `materials/image_library/.library.json`、原索引和事务目录、`materials/output_images`、`materials/output_media` |
| `cj::business::ai` | `cj::ai::AiService`、`AiAgentStore` | 原启动器配置的 `Ai` 和 `LocalAi`，新增 `data/ai/agents-workspace.json` 和 `data/ai/prompt-templates.json` |
| `cj::business::tela` | `cj::tela::TelaService`、`TelaUpdateService`、`LocalTelaServer` | 受管版本与作业历史、`mods` 下模型与编码器、`materials/output_media` 和 `materials/media_library` |
| `cj::business::sharing` | `cj::sharing::ShareService`、`ShareTunnel`、`ShareRelayAccess` | `data/shares`、访客资源、HTTP 与中继。见 [分享接口](sharing/README.md) |
| `cj::business::extensions` | `cj::business::extensions::ExtensionManager` | `extensions/*.dll`、托管兼容宿主、命令／启动参数／生命周期。见 [扩展接口](extensions/README.md) |

## 旧宿主消息映射

以 [P0 外部契约](../../文档/P0-外部契约.md) 和旧宿主为消息准入、大小限制与事件形状的来源。返回事件保留用户请求的 `requestId`。服务错误通过结果中的 `code` 和 `error` 或 `message` 映射，宿主按既有事件结构发送。长任务在工作线程运行，向窗口线程排队发送事件。Qt 的 QObject 服务在其归属线程调用，并在窗口销毁前等待活动操作收束。

| 宿主请求与参数 | 调用 | 回传 |
| --- | --- | --- |
| `lora.request` 传 `environmentId`/scope/operation/body/query/expectedIdentity/confirmed | `ModelsService::execute` | `lora.result` 或 `model.result`，含 `mode`/identity/result/code/error。写入结果不确定时提示刷新核对 |
| `models.move` 传 `environmentId`/scope/category/expectedIdentity，并由可信拖放通道提供文件列表 | `ModelsService::moveDroppedFiles` | `models.moved` 保留 `environmentId`/scope/category。`FileMoveBatch` 带逐文件结果，取消后可报告已完成项 |
| `materials.request` 传 `operation/body/revision` | `MediaLibrary::request`，支持 `library`、`category.save`、`category.delete`、`material.save`、`material.delete`、`import`，以及搜索、收藏 | `materials.result` 带 `library/rootPath`。`conflict` 时保留编辑内容并重新读取版本 |
| `output.request` 传 `operation=list` 或 `library` | `OutputMedia::list` | `output.result` 带 `images`/rootPath。预览使用受限标识解析、MIME 和 `readRange` |
| `ai.configs.get`、`ai.configs.save`、`ai.models.list`、`ai.config.test`、`ai.chat` | `AiService::readConfigs/saveConfigs/listModels/testConfig/chat` | `aiConfigs`、`aiModels`、`aiTestResult`、`aiChatResult`。保存使用 `configs/defaultId`，模型／测试使用 `config`，对话使用 `configId/messages/templatePrompt` |
| `tela.status`、`tela.models`、`tela.assets`、`tela.importAsset` | `TelaService::status/listModels/listAssets/importAssets` | `tela.status`、`tela.models.result`、`tela.assets.result`，导入后刷新素材列表 |
| `tela.render`、`tela.cancel`、`tela.favoriteOutput` | `TelaService::render/cancelJob/favoriteOutput` | `tela.job`、`tela.preview`、`tela.output`。将当前 job ID 与取消源关联 |
| `tela.checkUpdates`、`tela.installVersion` | `TelaUpdateService`，版本和变体按旧消息传入 | `tela.update` 和进度事件。切换可执行文件前停止本地服务 |
| `shares.request` 传 `requestId`/action/body | `ShareService::dispatch` | `shares.result`，带 `shares`/defaults/networkError。通过 `routes` 回调接入已连通的主站和中继 |
| `extensions.refresh`/open/execute | 读取 `catalogJson`、宿主打开扩展目录、调用 `executeCommandAsync` | 快照 `extensions`，命令完成与日志映射到宿主事件 |

### 环境、文件与预览

- 核心分支向模型服务提供选定 profile 的 Python、ComfyUI 根路径和实际启动参数。通过 `ProcessPort`、`HttpPort`、`EnvironmentPort` 接入现有服务；停机证明要求阻止新的启动，切换 profile 时拒绝旧请求。宿主继续处理写入确认和请求去重。
- 模型与 Tela 文件列表来自可校验的本地拖放对象。图片预览通过 `MediaLibrary::preview` 或受控路径解析，输出视频使用 `OutputMedia::readRange`。若使用旧 `materials.launcher.local` 与 `outputs.launcher.local` 资源地址，以 ID 或相对路径映射到各自的允许根目录。
- Tela 渲染按旧消息解析 `model`、`mode`、`referenceAssetIds`、`firstFrameId`、`lastFrameId`、`audioMode`、时长、分辨率和步数。适配层从 `MediaLibrary::readRaw` 合并旧图片素材，使用 `resolveLibraryPath` 解析纯图片 ID；`TelaService::resolveAsset` 处理 `media:` 与 `output:` ID。传入核心的进程、下载适配器和已有 FFmpeg 工具，保留 `TelaProcessPort`、`TelaDownloadPort`、`TelaHttpPort` 的取消处理。启动时调用 `recoverInterruptedJobs`，关闭时取消任务并释放本地服务。
- 分享服务与素材库共用实际数据根。优先传入 `ShareLibraryPort`，令 `load/resolvePath` 复用素材索引和文件边界。安装原有 `ChuangJie.Launcher.App/share` 访客页面、`cloudflared.json` 和 `share-protector` 兼容程序。下载器负责按清单准备隧道二进制，分享模块验证本地缓存并接管启动、解析和停止。

### 配置与智能体数据

AI 配置沿用现有 JSON 格式与密钥保留规则。`apiKey` 省略或为 null 时保留，空字符串清除；发送给页面的是 `apiKeySet`。核心写入同一配置文件时须使用 `AiSettingsStore::settingsLockPath()` 对应的 QLockFile，将读取、编辑和原子提交纳入同一锁范围。配置更新后刷新宿主内存中的配置快照。

QML 使用 `AiAgentStore` 的会话读取、保存、追加、删除及模板方法。旧宿主在可信 launcher.local 环境读出 `chuangjie.agents.workspace.v1` 和 `chuangjie.agents.prompt-templates.v1` 的原始字符串，以 `{workspace,templates}` 传入 `importLocalStorage`。导入会保留相同 ID 的现有资料，并返回导入与跳过计数。Qt 以宿主事件循环串行管理工作区写入，导出由 `exportLocalStorage` 完成。

## 集成分支接入文件

- `ChuangJie.Launcher.Native/CMakeLists.txt` 装配业务目标及随程序分发的托管兼容程序和原始资源。
- `ChuangJie.Launcher.Native/src/launcher_native.cpp` 添加 capability 和业务 JSON dispatch，接入进程、网络、配置及任务生命周期，沿用 ABI v1 请求应答和事件接口。
- `ChuangJie.Launcher.Qt/NativeLauncherBackend.cpp`、`LauncherProtocol.cpp` 和 `LauncherAdapter.cpp` 关联业务请求、状态、事件、可信拖放和工作区导入。
- 安装装配继续保留用户数据目录、原 Python Bridge、内置节点、访客网页及扩展 DLL。原有 C# 扩展接口继续由托管宿主承载，跨进程只传输 JSON。
