# P0 Native、配置与启动契约

## 范围与证据

本文记录隔离 worktree `feature/cpp23-p0` 在基线 `e13e1e4eec64fab1f95b033ed2248be69605ae8b` 的现有实现。源码和测试源码证据与本次命令实跑证据分开记录。实际测试命令、执行环境和结果见 [P0-基线验证.md](P0-基线验证.md)。

| 证据 | 当前基线文件 |
| --- | --- |
| ABI 声明 | [chuangjie_launcher_native.h](../ChuangJie.Launcher.Native/include/chuangjie_launcher_native.h#L6-L29) |
| Native dispatch、config 与 process 操作 | [launcher_native.cpp](../ChuangJie.Launcher.Native/src/launcher_native.cpp#L19-L343) |
| C++23、Native target、CTest | [CMakeLists.txt](../ChuangJie.Launcher.Native/CMakeLists.txt#L1-L75) |
| C# Native 适配 | [NativeLauncherBackend.cs](../ChuangJie.Launcher.Core/NativeLauncherBackend.cs#L7-L159) |
| 配置服务与模型 | [ConfigStore.cs](../ChuangJie.Launcher.Core/ConfigStore.cs#L5-L73)、[Models.cs](../ChuangJie.Launcher.Core/Models.cs#L6-L87) |
| 进程准备和启动生命周期 | [ProcessRunner.cs](../ChuangJie.Launcher.Core/ProcessRunner.cs#L6-L99)、[LaunchService.cs](../ChuangJie.Launcher.Core/LaunchService.cs#L14-L178) |
| Native 测试源码 | [native_tests.cpp](../ChuangJie.Launcher.Native/tests/native_tests.cpp#L26-L193) |
| C# 集成测试源码 | [NativeBackendIntegrationTests.cs](../ChuangJie.Launcher.Tests/NativeBackendIntegrationTests.cs#L5-L92) |

项目 README 是构建和目录结构入口。当前基线没有项目内 AGENTS.md。

## ABI v1

Windows 导出宏为 `__declspec(dllexport)`，导入宏为 `__declspec(dllimport)`，调用约定为 `__cdecl`。导出符号如下。

| 符号 | 签名 | 约定 |
| --- | --- | --- |
| `cj_launcher_abi_version` | `uint32_t cj_launcher_abi_version()` | 返回 ABI 版本 1。 |
| `cj_launcher_invoke` | `void* cj_launcher_invoke(const char* request, size_t* response_size)` | 读取 NUL 结尾 UTF-8 JSON，返回 Native 分配的 JSON 响应。 |
| `cj_launcher_free` | `void cj_launcher_free(void* pointer)` | 对返回指针调用 `free`。 |

请求必须是 JSON object，`op` 必须是 string。输入按 C 字符串读取，首个 NUL 即结束。响应为紧凑 UTF-8 JSON object，末尾多一个 NUL。`response_size` 可空，非空时进入函数先置 0，成功时填写响应字节数且不包括 NUL。响应分配失败返回 null、长度 0。调用方必须用 Native free 释放响应，不应跨 ABI 传递 Qt/C++ 对象。C# 适配器传入长度指针，按长度复制后在 finally 调 free。

| 错误码 | 产生条件 |
| --- | --- |
| `invalid_request` | null 请求、JSON 解析失败或顶层非 object。 |
| `invalid_operation` | op 缺失/非 string，或 operation 未支持。 |
| `invalid_path` | path 类型错误或不是绝对路径。 |
| `invalid_content` | config.save content 非 string。 |
| `io_error` | 文件访问、父目录创建、目标类型或临时写入失败。 |
| `backup_failed` | 旧内容备份写入或提交失败。 |
| `commit_failed` | 新目标提交失败。 |
| `invalid_arguments` | arguments 非数组或成员非 string。 |
| `invalid_environment` | environment 类型错误、变量名空或值非 string/null。 |
| `internal_error` | dispatch 捕获的其他异常。 |

C# 将 `io_error` 映射为 IOException，其余 Native 错误映射为带 Code、NativeMessage 的 NativeLauncherException。无效响应结构抛 InvalidOperationException。Native 分配响应失败则 C# 收到 null 指针并抛 InvalidOperationException，没有可传递的 JSON 错误码。

适配器从应用目录加载 `ChuangJie.Launcher.Native.dll`，要求三个导出都存在且 ABI 等于 1。DLL 不存在或加载/版本检查失败时，ConfigStore、ProcessRunner 使用托管实现。Native 调用本身报错时不会切换 fallback。config.read adapter 将 exists 缺失或非 true 看作不存在。process.prepare adapter 要求 arguments 数组及 environment object，pipInstall 仅当响应值为 true 才算 true。

## config.read

path 必须是绝对 string。Native 不限制它必须在启动器数据目录内。不存在时返回 `{"ok":true,"exists":false,"content":null}`。存在时读取原始字节，只去除开头的 UTF-8 BOM `EF BB BF`，剩余字节经 `QString::fromUtf8` 转为 content。Native 不解析 JSON。打开或读取失败为 io_error。

虚构 fixture 请求如下。

```json
{"op":"config.read","path":"C:/fixture 中文/settings.json"}
```

## config.save

path 和 content 都必须为 string，path 必须绝对。先创建父目录，再以 UTF-8 将 content 写入禁用 direct-write fallback 的 QSaveFile。目标存在时确认其为文件，读原始字节并原子写入 `<path>.bak`，然后提交新目标。备份保留原字节，包括旧 BOM；新内容不加 BOM。目标不存在时不建备份。备份失败返回 backup_failed 且取消新写入。新目标提交失败返回 commit_failed，此时此前已成功提交的 .bak 可能已更新。父目录、目标类型、读取及临时写入错误返回 io_error。

C# fallback 写唯一名 .tmp，复制现有文件到 .bak，再用 `File.Move(..., true)` 替换。它与 Native 有相似目标，但底层替换及错误分类各自独立。ConfigStore 只有在 Native 不可用时选 fallback，Native 保存错误不会触发重试 fallback。

## settings.json schema 和旧字段

入口根据可执行文件目录计算 installation root，默认配置路径是 `<installation-root>/data/settings.json`，命令行 `--data-root <path>` 可覆盖 data root。依据为 [Program.cs](../ChuangJie.Launcher.App/Program.cs#L11-L35) 和 [LauncherPaths.cs](../ChuangJie.Launcher.Core/LauncherPaths.cs#L5-L31)。当前 `InstallationRootFromExecutable` 仅把名称为 `app`（忽略大小写）的可执行文件目录识别为安装根目录的子目录并返回其父目录。旧布局目录名 `程序` 没有专门分支，会被当作 installation root 本身。ConfigStore 调 Native 前执行 Path.GetFullPath。Native 自身不再约束路径根目录。

启动器入口仅在所选 data root 与 `<installation-root>/data` 完整路径相等时调用 `MigrateLegacyLayout`。因此默认 data root 会执行旧布局迁移，自定义 `--data-root` 不会迁移安装根下的旧目录。迁移将 `<root>/数据` 移到 `<root>/data`、`<root>/扩展` 移到 `<root>/extensions`，并将旧日志目录迁到 `logs`；素材库 `素材库` 整体移动到 `materials/image_library`。若旧目录和目标已同时存在会抛 IOException 并保留冲突两边。命令行 `--render-check <path>` 要求同时显式提供 `--data-root`，且绕过非 C 盘检查。render 模式仍会按 data root 与默认路径比较来决定是否执行布局迁移，所以显式值等于规范默认路径时仍会迁移，指向其它路径时跳过。非 render 启动会执行非 C 盘检查。宽高选项只控制离屏窗口尺寸，默认 1280×800，低于 1040×680 会拒绝，不决定数据路径。

JSON 使用缩进序列化和大小写不敏感属性匹配。未知字段由 System.Text.Json 默认忽略，保存时不会保留。schema 只接受 1，Profiles、Network 不可为 null。Ai 或 Ai.Configs 缺少/null 时补默认对象/空数组。文件缺失返回新 AppSettings。JSON 损坏、反序列化 null、schema 不支持、Profiles 或 Network 为 null 时抛 InvalidDataException，不覆盖原文件。

| AppSettings 字段 | 类型 | 默认值或约束 |
| --- | --- | --- |
| SchemaVersion | int | 1，Load 要求等于 1 |
| Profiles | EnvironmentProfile 数组 | 空数组，不能为 null |
| ActiveProfileId | string/null | null |
| Theme | string | LauncherTheme.Default |
| Complexity | string | 专业 |
| BrowserPath | string | 空 |
| AutoOpenBrowser | bool | true |
| LaunchDestination | string | canvas |
| AutoUpdatePlugins | bool | true |
| Network | NetworkSettings | new，不能为 null |
| Ai | AiSettings | new，Load 会补 null |
| LocalAi | JsonElement | 显式映射到 LegacyLocalAiConfig，没有转为 Ai.Configs 的迁移 |
| PreviousComponents | object map | 空字典 |
| DependencyAuditStamps | string map | 空字典 |

EnvironmentProfile 默认 Id 为新 Guid，Name 为 ComfyUI，RootPath/ComfyPath/PythonPath 为空，GitPath 为 git，Launch 为新 LaunchOptions。LaunchOptions 默认 Host 127.0.0.1、Port 8188、Device/VramMode/Attention/Precision 为 auto、PreviewMethod 为 none，五个布尔开关均 false，VaePrecision/UnetPrecision 为 auto，四个路径参数为空，ExtraArguments 为空数组。NetworkSettings 默认 Mirrors null、ProxyAddress 空、PipIndexUrl 为 https://pypi.org/simple、GitMirrorPrefix/HuggingFaceEndpoint 空。AiSettings 默认空 Configs、DefaultId null。AiProviderConfig 默认 Name 新配置、ApiBase/Model/ApiKey/SystemPrompt 空、Timeout 30、MaxTokens 2048、Temperature 0.7、Enabled true。

已有集成测试源码展示全大写 SCHEMAVERSION、PROFILES、profile NAME、NETWORK、AI 的大小写兼容，并写入带 BOM fixture。该测试在 NativeAvailable 为 true 时提前 return，因此测试源码断言只覆盖 fallback。LocalAi 是显式旧字段接收属性，源码没有自动迁移旧配置到新 AI provider 列表。未知字段没有扩展数据保留属性，保存会丢弃它们。

## process.prepare 与启动参数

arguments 必须为 string array。environment 可省略，给出时必须 object。成员名不得为空，值必须 string 或 null。变量名比较大小写不敏感。默认环境为 `PYTHONIOENCODING=utf-8`、`PYTHONUNBUFFERED=1`、`PYTHONDONTWRITEBYTECODE=1`。string 值覆盖/增加，null 删除同名条目。响应含处理后 arguments、仅含 string 的 environment 和 pipInstall。

只有前三个参数精确为 `-m pip install` 时 pipInstall 为 true。若参数任意位置没有精确的 `--progress-bar`，就在 index 3 插入 `--progress-bar raw`。已有 flag 时不再插入，即使它后面没有模式值也不补齐。

```json
{"op":"process.prepare","arguments":["-m","pip","install","package"],"environment":{"pythonioencoding":null,"PYTHONUNBUFFERED":"0","CUSTOM":"值"}}
```

该示例输出 arguments 为 `-m pip install --progress-bar raw package`，环境保留 PYTHONUNBUFFERED=0、PYTHONDONTWRITEBYTECODE=1、CUSTOM=值，并删除 PYTHONIOENCODING。Native 测试源码还覆盖已有 progress flag、非法环境和值缺省环境。

此命令不接收 executable 或 working directory，也不启动/取消进程。`CommandSpec` 含 FileName、Arguments、可选 WorkingDirectory、Environment。ProcessRunner 以 ProcessStartInfo.ArgumentList 逐项传参，UseShellExecute=false，重定向 stdout/stderr 并指定 UTF-8。无 Native 时 C# fallback 注入相同三项 Python 默认环境，并在迭代到参数 index 2 后插入 pip flag。

ComfyUI 参数由 LaunchService.BuildArguments 生成，默认序列为 `-u main.py --disable-auto-launch --listen <host> --port <port>`。Host 必须是有效 IPv4/IPv6，Port 范围 1–65535。四个路径字段与旗标一一对应：ExtraModelPaths → `--extra-model-paths-config <path>`，InputDirectory → `--input-directory <path>`，OutputDirectory → `--output-directory <path>`，TempDirectory → `--temp-directory <path>`。空白路径不输出旗标。MainWindow 在启动前将 OutputDirectory 设为 `<installation-root>/materials/output_images`，并从 ExtraArguments 移除独立的 `--output-directory` 及其下一项，以及所有以 `--output-directory=` 开头的项。因此主程序路径不会被用户 extra args 改写输出目录。直接调用 BuildArguments 时没有该预处理。

其他参数按配置追加设备、VRAM、attention、精度、preview、节点/CORS/CUDA/确定性开关，最后原样追加 `ExtraArguments`。BuildArguments 不校验或过滤 ExtraArguments，也不把字符串按 shell 规则拆词；调用方提供的 list 每一项就是一个 argv 项。设置界面将文本按换行拆分、去空项并 trim 每项。附加参数可能重复或覆盖前面生成的旗标，除 MainWindow 对 output-directory 的移除外，LaunchService 没有通用冲突检查。ProcessStartInfo 逐项接收参数，不经 shell 命令拼接。LaunchService 自己持有 Process，负责启动、HTTP 就绪、日志、状态、停止和进程树终止。Native process.prepare 只准备参数和环境。

## 测试证据边界

Native CTest 源码覆盖 ABI 版本、响应 NUL、中文路径、缺失文件、BOM read、save 与旧字节备份、目录目标保存失败、pip 参数、环境覆盖/删除、null request 和未知 op。CMake 注册一个 Native 测试可执行文件。C# 集成测试源码覆盖 fallback 兼容及 Native adapter/config roundtrip，但 Native 两组在 DLL 不可用时会直接 return，测试 harness 没有 skipped 计数。本次实际运行结果以 [P0-基线验证.md](P0-基线验证.md) 为准。源码存在断言不等于断言在本次环境实际执行；DLL 未加载导致的条件 return 也不等于 Native 集成测试通过。
