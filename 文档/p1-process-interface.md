# P1 进程 Native 接口与托管接线

## 范围

本记录描述 ABI v1 增加短命令执行和长命令会话后的当前源码契约。ABI 版本、三个导出符号和 UTF-8 JSON envelope 均沿用 P0 记录。实现依据为 `ChuangJie.Launcher.Native/src/process_runner.cpp`、`launch_service.cpp`、`launcher_native.cpp`，以及 `ChuangJie.Launcher.Core/NativeLauncherBackend.cs`、`ProcessRunner.cs`、`LaunchService.cs`。源码记录不代表某一构建产物或运行环境已通过验证，实际验证另行记录。

## 操作发现与兼容

`capabilities` 返回当前 DLL 支持的操作名。ABI v1 旧 DLL 没有 `capabilities` 时，托管适配器按既有集合 `config.read`、`config.save`、`process.prepare` 处理。短命令执行只有在 `process.prepare`、`process.run`、`process.read`、`process.cancel` 全部可用时采用 Native 路径，否则使用现有 C# Process 实现。ComfyUI 长进程只有在 `launch.start`、`launch.status`、`launch.logs`、`launch.stop`、`launch.release` 全部可用时采用 Native 会话，否则保留 C# Process 与 HTTP 就绪检查路径。

DLL 缺失、加载失败、ABI 版本不匹配或对应操作能力不完整时使用托管路径。Native 操作调用失败会向上传播，不会因调用错误自动重试托管路径。短命令与长进程都使用 `process.prepare` 的参数、环境处理约定。Native 的 `process.run` 和 `launch.start` 自身也调用 prepare，因此直接调用这些操作时，pip 参数与环境默认值仍会应用。

## 短命令

### `process.run`

请求接受以下字段：

| 字段 | 类型 | 约定 |
| --- | --- | --- |
| `op` | string | 固定为 `process.run`。 |
| `operationId` | 非空 string | 同一时刻不能重复注册。 |
| `executable` | 非空 string | 直接传给 QProcess。 |
| `arguments` | string array | 每项是独立 argv，不经 shell 拼接。 |
| `workingDirectory` | string，可省略 | 必须是绝对路径。 |
| `environment` | object，可省略 | string 设置或覆盖环境变量，null 删除变量。 |
| `timeoutMs` | 非负整数，可省略 | 缺省或 0 表示不设置 Native 超时。 |

响应成功时包含 `ok`、`operationId`、`exitCode`、`standardOutput`、`standardError`、`timedOut` 和 `cancelled`。stdout 与 stderr 分开保留，输出使用 UTF-8 解码。Windows 进程由 Native Job Object 管理。超时或取消会终止该次调用创建的进程树，并分别反映在 `timedOut` 与 `cancelled`。无关进程不属于该 Job。

托管 `ProcessRunner` 在 Native run 尚未完成时以字符偏移轮询 `process.read`，增量触发已有输出回调；完成后从最终 run 响应补齐尾部输出。offset 以 UTF-16 code unit 计数，与 Qt `QString` 和 C# `string` 的长度单位一致。pip 命令继续使用现有原始进度解析。托管取消通过 `process.cancel` 请求 Native 结束，完成后向调用方抛 `OperationCanceledException`。Native timed out 返回 `CommandResult.TimedOut=true`，并保留 Native exit code 与双路输出。

### `process.read` 与 `process.cancel`

`process.read` 接受 `operationId` 以及可选的 `standardOutputOffset`、`standardErrorOffset`。响应包含从各自偏移开始的 stdout/stderr 字符串和新的两个 offset。offset 按 UTF-16 code unit 计算。请求的 offset 超出当前缓冲长度时返回 `invalid_offset`。操作不在注册表时返回 `operation_not_found`。

`process.cancel` 接受非空 `operationId`，成功响应包含 `cancelRequested`。操作已经退出或没有注册时该值为 false。Native run 的 operation 注册仅在该次同步调用仍运行时有效。

### 能力注册

`capabilities` 响应的 `operations` 按以下顺序包含基础操作：`config.read`、`config.save`、`process.prepare`、`process.run`、`process.read`、`process.cancel`、`launch.start`、`launch.status`、`launch.logs`、`launch.stop`、`launch.release`。CMake 配置时若 `src/config_schema.cpp` 与 `src/config_schema.hpp` 同时存在，Native 会启用配置 schema 扩展，并在基础操作之后追加 `config.schema.load`、`config.schema.save`；任一文件缺失时不注册这两个操作。

`config.schema.load` 请求签名为 `{"op":"config.schema.load","path":"绝对配置文件路径"}`。`config.schema.save` 请求签名为 `{"op":"config.schema.save","path":"绝对配置文件路径","settings":{}}`。两者分别返回规范化后的配置内容或保存结果。schema 扩展未编入时，这两个操作返回 `invalid_operation`。旧版 ABI v1 若不支持 `capabilities`，托管适配器按原有注册表回退到 `config.read`、`config.save` 和 `process.prepare`。

## ComfyUI 长进程会话

### `launch.start`

请求包含 `executable`、`arguments`、可选绝对 `workingDirectory`、可选 `environment`、IPv4 或 IPv6 `host`、范围 1–65535 的 `port`，以及可选正整数 `readyTimeoutMs`。就绪超时缺省为 180000 毫秒。Native 会建立会话并启动 worker，等待 worker 报告子进程已启动后返回状态。HTTP 就绪检查由 Native worker 在后台执行。

启动成功的状态响应包含 `ok`、`sessionId`、`state`、`pid`、`address`、`exitCode`、`errorCode`、`errorMessage`。初态通常为 `starting`。Native 检查 `/system_stats` 的 2xx JSON 响应中存在 `system` 字段，并验证响应监听端口仍由该 Native 会话的 Job 内进程持有，才转为 `running`。监听地址为 `0.0.0.0` 或 `::` 时，返回地址使用对应的 loopback 地址。

启动阶段常见错误码包括 `invalid_arguments`、`invalid_path`、`invalid_address`、`address_in_use`、`invalid_environment`、`process_setup_failed`、`process_start_failed` 和 `platform_unsupported`。端口已监听时托管层将 `address_in_use` 映射为现有中文端口占用提示。Windows 外的当前 Native 长进程实现返回 `platform_unsupported`，托管层只有在操作能力完整时选择该路径。

### `launch.status`

请求只需 `sessionId`，响应字段与 `launch.start` 状态响应一致。`state` 取 `starting`、`running`、`stopping`、`stopped` 或 `failed`。`pid`、`exitCode`、`errorCode`、`errorMessage` 在不可用时为 null。启动后立即退出和启动超时保留终态与错误码，退出码只在 Native 获得正常退出码时提供。

### `launch.logs`

请求包含 `sessionId`，可选的非负 `cursor` 和 1–1000 的 `limit`。缺省游标为 0，缺省 limit 为 200。响应包含新的 `cursor`、`entries` 与 `truncated`。每个 entry 包含单调递增的 `cursor`、`stream`（`stdout` 或 `stderr`）与 `text`。Native 最多保留 4000 行，单行最多 16 Ki 字符。旧行已被覆盖时 `truncated` 为 true。

托管 `LaunchService.Log` 暂时只公开文本，因此会按 Native 游标顺序转发 entry 的文本，不增加流名前缀。启动失败、进程终止和停止后会继续读取日志页，直至一页不足 200 条，以保留末尾诊断输出。托管诊断尾部最多保留 64 Ki 字符。

### `launch.stop` 与 `launch.release`

`launch.stop` 接受 `sessionId`，将会话置为 stopping 并同步请求 worker 停止，只终止该会话所属 Job 中的进程树，等待 worker 结束后返回终态状态。已经终止的会话可再次 stop。停止期间无法确认整个进程树结束时，状态为 failed 并提供 `process_tree_termination_failed`。

`launch.release` 接受 `sessionId`，只允许 stopped 或 failed 终态。运行中会话返回 `session_running`。托管层在启动失败清理或 `StopAsync` 完成停止后释放 Native 会话。正常运行中的会话继续由 Native 注册表持有，直至退出并由托管层停止、释放或再次启动时清理。

## Qt 宿主调用示例

以下 JSON 展示用独立 argv 启动 ComfyUI。同步的 process.run、launch.start 和 launch.stop 可能持续较长时间，应从 worker thread 调用，避免阻塞 Qt UI 线程。UI 可以并行轮询 launch.status 和 launch.logs，日志 cursor 每次使用响应返回的新值。

~~~json
{
  "op": "launch.start",
  "executable": "D:/ComfyUI/python_embeded/python.exe",
  "arguments": ["-u", "main.py", "--disable-auto-launch", "--listen", "127.0.0.1", "--port", "8188"],
  "workingDirectory": "D:/ComfyUI",
  "environment": {},
  "host": "127.0.0.1",
  "port": 8188,
  "readyTimeoutMs": 180000
}
~~~

成功响应里的 sessionId 是该次启动的唯一停止凭据。将它保存到应用会话状态，用于后续状态与日志请求。launch.logs 示例从游标 0 取最多 200 条日志：

~~~json
{
  "op": "launch.status",
  "sessionId": "start-response-sessionId"
}
~~~

~~~json
{
  "op": "launch.logs",
  "sessionId": "start-response-sessionId",
  "cursor": 0,
  "limit": 200
}
~~~

使用 logs 响应中的 cursor 作为下一次请求游标。退出应用或卸载 Native DLL 前，使用同一个 sessionId 调用 launch.stop，并等待返回 stopped 或 failed 终态。然后继续读取日志页，直到某页少于 200 条，再调用 launch.release：

~~~json
{"op":"launch.stop","sessionId":"start-response-sessionId"}
{"op":"launch.logs","sessionId":"start-response-sessionId","cursor":0,"limit":200}
{"op":"launch.release","sessionId":"start-response-sessionId"}
~~~

如果日志响应正好包含 200 条，继续用该响应返回的 cursor 请求下一页。每页不足 200 条后即可 release。应用退出流程应先完成 stop、日志收尾和 release，再卸载 Native DLL。

直接调用 C ABI 时，响应长度不包含结尾 NUL。宿主读取恰好 responseSize 个字节，并且必须对每个非空响应恰好调用一次 cj_launcher_free：

~~~cpp
#include "chuangjie_launcher_native.h"

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>

std::string invokeJson(const char* request)
{
    std::size_t responseSize = 0;
    std::unique_ptr<void, decltype(&cj_launcher_free)> response(
        cj_launcher_invoke(request, &responseSize),
        &cj_launcher_free);
    if (!response)
        throw std::runtime_error("Native invocation returned no response");

    return {
        static_cast<const char*>(response.get()),
        responseSize
    };
}
~~~

Native 测试入口 ChuangJie.Launcher.Native/tests/native_tests.cpp 的 main 没有创建 QCoreApplication，并直接调用 launch.start、launch.status、launch.logs、launch.stop 和 launch.release。这证明当前源码测试路径未要求调用方预先构造 QCoreApplication。项目是否能在目标机器成功加载 Qt DLL 属于单独的构建与运行验证。

## 托管生命周期与保留行为

`LaunchService` 保留现有 `StartAsync`、`StopAsync`、`BuildArguments`、`StatusChanged` 与 `Log` 公共形状。启动前仍执行 Python/main.py 检查、参数构造、NetworkEnvironment 和镜像环境生成、managed-root 环境拼装、SageAttention 状态读取和 LoRA 环境 lease。Native 路径在短时持有 LoRA lease 时启动子进程，释放 lease 后由 Native session 管理生命周期，避免 lease 阻止后续文件操作。

Native 启动就绪超时在托管 API 中仍抛 `OperationCanceledException`，状态提示沿用“启动已取消或超时”。运行后 observer 独立于 `StartAsync` 调用方 token，由 `StopAsync` 的服务 lifetime 取消。Native 会话日志、进程状态和 PID 通过 ABI 轮询。C# fallback 仍按原路径直接创建 `Process`，并用 `Kill(entireProcessTree: true)` 停止自己启动的进程树。

测试短时就绪超时可在测试程序集通过内部 `LaunchService(IProcessRunner, int readyTimeoutMs)` 构造重载注入毫秒数。生产默认值为 180000 毫秒。该内部参数不改变公共构造函数或外部服务调用签名。
