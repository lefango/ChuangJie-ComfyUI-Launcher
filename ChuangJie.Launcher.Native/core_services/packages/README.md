# Native 软件包与组件服务

链接 `cj_core_packages` 并包含 `cj/core/packages.hpp`。调用 `cj::packages::invoke(operation, request, progress, cancelled, log)`。接口同步返回 JSON。成功以 `ok` 标识，失败提供 `code`、`message` 和 `retryable`。进度携带 `operationId`、`stage`、`message` 及可用的字节计数。耗时任务由调用方在后台执行，取消谓词需要支持从执行线程读取。运行中的 pip 和 Python 进程由 Native 进程树取消机制终止。

| 操作 | 请求和结果 |
| --- | --- |
| `packages.tools.stage` | 按可信摘要下载或读取 Python NuGet / MinGit ZIP，隔离解压并验证私有工具版本。 |
| `packages.list`、`packages.freeze`、`packages.check` | 读取包清单、完整版本快照和 pip 依赖状态。 |
| `packages.install`、`packages.uninstall`、`packages.installRequirements` | 显式修改指定解释器。用于已隔离的环境和由调用方控制的依赖安装。 |
| `packages.dependencies.audit`、`packages.dependencies.stamp` | 输入 `pythonPath` 和 `comfyPath`，返回缺失项或依赖审计标记。 |
| `packages.components.health`、`packages.components.cache.*` | 运行 pip 和 PyTorch 健康检查，按组件身份保存或加载目录缓存。 |
| `packages.routes` | 返回 pip 路由选择及候选源。 |
| `packages.environment.create` | 输入已有仓库的 `target`、`seedPython`、可选 `comfyPath` 和 `venvPath`。安装 requirements 后返回解释器和所有权令牌。 |
| `packages.environment.rollback` | 输入创建结果中的 `ownership`。尝试移除仍匹配清单和摘要的文件，返回 `removed`、`preserved`。 |
| `packages.candidate.prepare`、`packages.candidate.get`、`packages.candidate.release` | 准备独立组件候选，查询本进程签发的令牌，或释放令牌。 |
| `packages.attention.detect`、`packages.attention.install` | 检测 SageAttention / Triton 并安装通过摘要验证的 CUDA overlay。 |

## 环境安装与组件切换

`packages.probe` 返回基础解释器、PyTorch 三包版本和可用 GPU。传入 `probeSystemTools: true` 可检查 Git、NVIDIA 驱动和 CUDA Toolkit，`gitPath` 可指定私有 Git。可选工具缺失或无法探测时返回 `warnings`。

`packages.tools.stage` 需要 `tool`（`python` 或 `git`）、`version`、已存在的 `toolRoot`、用于解压的 `seedPython`、`sha256` 或 `sha512`，以及 `url` 或本地 `archivePath`。SHA-512 接受十六进制和 NuGet 的 Base64 格式。在线地址须匹配官方发布，下载支持 `network.proxyAddress`。成功返回 `path`、`version`、`sha256` 及 `candidatePath`。将工具路径交给组件候选操作以更新环境配置。目录查询、可信摘要获取和目录缓存刷新由宿主调用现有托管目录服务。

`packages.environment.create` 接受 `torch` 对象。其 `packages` 包含两两不同的 `torch==版本`、`torchvision==版本`、`torchaudio==版本`，`indexUrl` 指定 HTTPS wheel 源，`expectedCuda` 可指定 CUDA 运行时版本，`requireCuda` 可要求存在可用 GPU。服务先装固定组合，再带约束安装 ComfyUI 依赖，最后核对版本和执行 `pip check`。当前安装令牌和回滚清单随 Native 进程存活。中断后仍保留现场，配置层只在工作流成功后注册环境。

组件变更使用 `packages.candidate.prepare`。请求携带当前 `profile`、现有 `candidateRoot`、可选 `seedPython`，以及 `change`。

- `replicate` 复现原依赖。`seedPython` 可选择已准备的 Python 版本。
- `install`、`update`、`uninstall` 使用 `change.packages`。`requirements` 使用 `change.requirementsPath`。
- `python` 使用 `seedPython` 和 `change.expectedVersion`，复现依赖并核对目标解释器版本。
- `kernelRequirements` 使用源解释器创建轻量 venv，复用已有包并补齐 `change.requirementsPath`。候选继续依赖源环境的 site-packages。
- `torch` 使用 `change.packages`、`change.indexUrl` 与可选的 `change.expectedCuda`、`change.requireCuda`，验证三个固定版本、实际 CUDA 运行时和 GPU 运算。
- `git` 使用 `change.gitPath` 和可选 `change.expectedVersion`，验证已安装的 Git。

`noIndex: true` 可与 `wheelDirectory` 配合用于本地 wheel 仓库。`auditComfy: true` 要求候选同时满足当前 ComfyUI 依赖。venv 在最终路径创建，复现后核对 freeze 清单。普通包变更保护 PyTorch 三包。

成功返回 `candidateToken`、`originalProfile` 和 `preparedProfile`。组合层持有启动和组件变更互斥后，按令牌读取候选并调用 `cj::environment::commitComponentProfile`，配置原子写入并记录 `PreviousComponents`。`environment.component.rollback` 恢复上一套工具路径。候选失败时可从 `candidatePath` 找到隔离目录。释放令牌后仍可使用已经提交的目录。

## SageAttention overlay

`packages.attention.install` 接受 `pythonPath`、可选 `workingDirectory`、已存在的 `overlayRoot` 及 `network`。向 `compatibility` 提供 wheel 对应的 `pythonTag`、`torchVersion`、`cudaRuntime`、`platform` 和 `caps`。向 `wheels` 提供 SageAttention 和 Triton 各一个 wheel 的 `name`、`sha256`、`sources`。目录服务负责选择 wheel 及取得可信摘要。

服务先比对实际 Python、PyTorch 和全部 CUDA 设备，再下载并校验 wheel。pip 将 wheel 安装到独立 overlay。安装成功要求两个模块确实从该 overlay 导入，并通过所有设备的 SageAttention CUDA 运算和 SDPA 精度测试。调用方可将成功结果的 `overlayPath` 传给启动服务，启动器管理的目录为 `tools/attention`。普通检测的 `available` 表示模块能导入，`gpuTested` 标识经过 GPU 验收的结果。
