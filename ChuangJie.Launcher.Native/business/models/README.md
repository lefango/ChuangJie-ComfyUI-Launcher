# 创界 ComfyUI 启动器业务模块：Python Bridge 与模型/LoRA 管理

本目录提供 C++23 静态库 `cj_business_models`（CMake 别名 `cj::business::models`），
用于从 C++ 宿主调用既有 Python 桥接脚本，并管理多环境、共享模型库和 LoRA 资料。
它保留 `ChuangJie.Launcher.App/bridge/lora_bridge.py` 与
`ChuangJie.Launcher.App/bridge/model_bridge.py` 的进程内 stdin/stdout JSON envelope、
identity、environment lease、离线证明和 HTTP 路由语义。

## 组件

- `include/cj/business/models/bridge.hpp`：`BridgeEnvironment`、`BridgeRequest`、
  `BridgeResponse`、`BridgeClient`、`ProcessPort`、`HttpPort`、`EnvironmentPort`、
  `DefaultProcessPort`、`DefaultHttpPort`、`LocalEnvironment`。
- `include/cj/business/models/service.hpp`：`ModelsService`、`EnvironmentOperationGate`、
  `ServiceResult`、`ServiceEvent`、`ServiceOptions`。
- `include/cj/business/models/files.hpp`：共享 `mods` 目录与 YAML 配置、
  `ModelFileMover` 批量导入/移动。
- `include/cj/business/models/models.hpp`：聚合头文件。

## 构建与测试

### 独立构建

```powershell
cmake -S ChuangJie.Launcher.Native/business/models -B .runtime/business-models -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_PREFIX_PATH="D:/software/ai/orca/gongzuoqu/gongju/kaifagongju/Qt-Workbench/qt/6.12.1/msvc2022_64" `
  -DBUILD_TESTING=ON
cmake --build .runtime/business-models --config Release --parallel
$env:PATH = "D:/software/ai/orca/gongzuoqu/gongju/kaifagongju/Qt-Workbench/qt/6.12.1/msvc2022_64/bin;$env:PATH"
ctest --test-dir .runtime/business-models --output-on-failure
```

### `add_subdirectory` 接入

```cmake
add_subdirectory(
    "${CMAKE_SOURCE_DIR}/ChuangJie.Launcher.Native/business/models"
    models
)
target_link_libraries(your_target PRIVATE cj::business::models)
```

`cj_business_models` 是 `STATIC` 库，公开链接 `Qt6::Core` 与 `Qt6::Network`；
Windows 下私有链接 `Iphlpapi`。独立模块工程和业务聚合工程均注册
`ChuangJie.Business.Models.Tests`，宿主子目录默认仅提供库目标。

## C++ 调用示例

每个环境创建独立的 `BridgeEnvironment`。`pythonPath` 必须指向所选环境的 Python，
`bridgePath` 指向已安装的 `lora_bridge.py` 或 `model_bridge.py`，`comfyPath` 必须是绝对路径。
`extraArguments` 应传入实际启动配置的完整参数，尤其是影响目录解析的参数。

```cpp
#include "cj/business/models/models.hpp"

using namespace cj::business::models;

DefaultProcessPort process;
DefaultHttpPort http;
LocalEnvironment environment([] {
    // 必须绑定启动器的真实状态与操作闸门：Stopped/Failed、
    // 未在启动/停止/更新、且已阻止新的启动。无法证明时返回 false。
    return launcherCanProveEnvironmentStopped();
});

BridgeEnvironment profile;
profile.id = QStringLiteral("profile-id");
profile.comfyPath = QStringLiteral("D:/ComfyUI");
profile.pythonPath = QStringLiteral("D:/ComfyUI/venv/Scripts/python.exe");
profile.bridgePath = QStringLiteral("D:/Launcher/app/bridge/model_bridge.py");
profile.host = QStringLiteral("127.0.0.1");
profile.port = 8188;

ModelsService service(process, http, environment);
ServiceOptions options;
options.eventSink = [](const ServiceEvent& event) {
    // Started / Finished / Failed，含 environmentId、scope、operation、mode、code。
};
ModelsService configured(process, http, environment, options);

const ServiceResult described = configured.describe(profile, LibraryScope::Model);
if (!described.ok)
    return;

const ServiceResult saved = configured.saveCategory(
    profile,
    LibraryScope::Model,
    QJsonObject{{QStringLiteral("id"), QStringLiteral("stable-id")},
        {QStringLiteral("name"), QStringLiteral("分类")},
        {QStringLiteral("scope"), QStringLiteral("model")},
        {QStringLiteral("revision"), 0}},
    described.identity);
```

直接使用传输层时：

```cpp
BridgeClient client(process, http, environment);
BridgeRequest request;
request.operation = QStringLiteral("describe");
request.query.insert(QStringLiteral("scope"), QStringLiteral("clip"));
const BridgeResponse response = client.invokeLocal(profile, request);
```

`BridgeClient::invokeLocal` 负责 stdin JSON、stdout 最后一行 envelope 解析、
stderr 诊断、请求/响应大小上限、读/写超时、取消、`expectedIdentity` 和 `offlineProof`。
`invokeHttp` 负责在线 LoRA 路由、身份头、封面与 409/5xx 映射。

## 接入现有 JSON 协议

宿主收到既有命令后按以下方式映射，无需改变页面消息：

| 既有命令/字段 | C++ 调用 |
| --- | --- |
| `lora.request`，`scope=lora`，`operation=describe/library/lora/category/covers/cover/...` | `ModelsService::execute` 或对应的 `describe`、`listLibrary`、`saveLoraMetadata`、`saveCategory`、`uploadCover`、`readCover` |
| `lora.request`，`scope=model/clip/vae`，`operation=describe/library/model/category/covers/cover/prepare-folder` | `ModelsService::execute`，或 `describe`、`listLibrary`、`saveModelMetadata`、`saveCategory`、`uploadCover`、`readCover`、`prepareFolder` |
| `models.move`，`environmentId/scope/category/expectedIdentity`，可信拖放文件列表 | `ModelsService::moveDroppedFiles` 串行准备分类、取得环境租约、复核身份和停机，逐项移动并返回结果 |
| 结果事件 `lora.result` / `model.result` | 由 `ServiceResult` 映射 `ok/result/error/code/mode/identity`；另监听 `ServiceEvent` 记录开始/完成/失败 |
| 文件移动完成事件 `models.moved` | `FileMoveBatch` 中 `moved` 与逐文件 `outcomes` |

宿主的 `requestId`、`confirmed`、环境切换校验、同一环境串行化以及“启动/停止/更新中拒绝写入”
仍由宿主入口负责。`ModelsService` 会再次复核 `environmentId` 所对应的 identity，
并维护 `EnvironmentOperationGate`。`LocalEnvironment::offlineAccess` 回调是唯一停机证明来源，
默认构造为空时返回 `false`，桥接会发送 `state=unknown, launchesBlocked=false`，
写入由 Python bridge 的离线证明校验拒绝。

## 操作与结果

LoRA 只读：`describe, library, previews, cover, preset-read, apply, sync`。
LoRA 写入：`prepare-folder, lora, category, covers, preset, delete, delete-empty-category,
delete-lora-file, relink, organize, organize-preview`。

模型（`model`/`clip`/`vae`）只读：`describe, library, cover`。
模型写入：`model, category, covers, prepare-folder`。
模型操作只走本地 bridge；`prepare-folder` 由宿主在 `models.move` 流程中调用，
不接受任意目标路径。

常见 `body/query` 形状：

- `describe`：`query.scope` 可指定模型库类型；不接受 body。返回平面 identity。
- `library`：`query` 支持 `scope/category/q/offset/limit/refresh`。结果包含
  `items/total/categories/offset/limit`，模型结果另有 `missingFolders`。
- `category`：`body` 包含稳定 `id`、`name`、`parent`、`cover`、`revision`；
  模型分类可带 `scope:model`。
- `lora` / `model`：`body` 包含文件、名称、分类、封面、备注和 `revision`。
- `covers`：`body.data` 为 base64 图片；`cover`：`body.key` 为 64 位小写十六进制
  加 `.png`。在线封面大小上限 2 MiB。
- `prepare-folder`：`body.category` 为分类 ID（可省略），返回 `{parts:[...]}`。

所有非 `describe` 的本地写入都会携带上一轮 describe 得到的完整 `expectedIdentity`。
模型写入缺少 identity 直接返回 `identity_mismatch`；LoRA 写入在默认配置下也要求 identity，
仅保留直接桥接工具调用 `prepare-folder` 的兼容能力。

## 模式、错误与事件

`ServiceMode`：

- `Offline`：本地 Python bridge 成功，或模型只读本地查询。
- `Online`：LoRA 环境端口在监听，且本地 identity 与在线 `/identity` 一致后走 HTTP。
- `Conflict`：在线 409 或 bridge 返回 `conflict`。
- `Error`：传输、身份、校验、停机保护或桥接业务失败。

`ServiceResult::code` 保留桥接错误码并转小写，例如
`identity_mismatch`、`server_running`、`busy`、`cancelled`、`timeout`、
`connection_error`、`http_500`、`conflict`、`invalid_operation`、`invalid_scope`。
`uncertainWrite` 在写入超时、进程异常退出、5xx 或写响应丢失时为 `true`；
调用方必须提示刷新并核对资料与文件，不能自动重试写入。

`ServiceEvent` 按操作发布 `Started`、`Finished` 或 `Failed`，字段为
`kind/environmentId/scope/operation/mode/code`。事件回调在调用线程同步执行，
宿主应避免在回调内阻塞或重入同一服务。

## 安全与兼容边界

- **运行中 ComfyUI**：模型写入在端口监听时返回 `server_running`，且不获取租约、
  不访问 HTTP；模型只读仍可浏览。LoRA 在端口监听时优先在线，在线 identity 不匹配
  或 HTTP 失败时直接报错，不回退离线写入。
- **多环境与串行化**：每个环境独立 `BridgeEnvironment` 与 identity。同一规范路径的写入与
  可能执行恢复的 `library` 使用 `EnvironmentOperationGate` 串行，Python 子进程持有跨进程锁。
  `moveDroppedFiles` 在子进程完成分类准备后取得跨进程锁，保障原生文件移动期间的环境独占。
  共享 `mods` 目录通过 `shared::ensure` 创建并生成
  `mods/chuangjie_extra_model_paths.yaml`，路径来自 `shared::extraModelPathArguments`。
- **环境租约**：`LocalEnvironment` 使用 `<comfyPath>/.chuangjie-lora-environment.lock`
  第 0 字节的 Windows `LockFileEx` 独占锁，文件保持 1 字节且不删除，可与 Python
  `msvcrt` 字节锁互通。锁文件初始化失败或查询失败会明确返回错误。
- **expectedIdentity/revision**：每次操作先本地 `describe`，模型操作还核对返回 scope；
  不匹配返回 `identity_mismatch`。`revision` 原样交给已安装共享服务，冲突返回 `conflict`，
  写入不做自动重试。
- **事务恢复与离线证明**：`offlineProof` 由 `EnvironmentPort` 的 `parentPid` 与
  `offlineAccess` 生成；bridge 在环境锁内重新解析路径并核验 identity/停机证明，
  才能恢复未完成 journal。`describe` 永不恢复或创建数据库。
- **文件导入**：`ModelFileMover` 限制每批 1–100 个文件，只接受绝对本地模型文件、
  已知扩展名和非重解析点；分类路径拒绝空段、`.`、`..`、分隔符和控制字符；
  目标存在同名文件时保留双方并返回冲突，源文件在失败时保留。
- **Windows 路径**：重解析点检测使用原生分隔符、长路径 `\\?\` 前缀，并区分
  `GetFileAttributesW` 查询失败与真实重解析点；查询失败按无法确认处理，不当作安全路径。

## 与 C# / Python 实现的差异

- 本模块是 C++ 业务客户端与模型文件辅助层，不替代已安装 ComfyUI 中的共享 Python
  Service/Store/Filesystem，也不执行 ComfyUI 或插件顶级初始化。
- 没有 C ABI 导出；宿主通过 C++ 接口接入。现有 `lora.request`/`models.move` JSON
  由宿主适配层映射，消息字段保持原协议。
- `ModelFileMover` 负责宿主侧分类目录解析后的批量移动；模型元数据移动与 revision
  事务仍由 `model_bridge.py` 及已安装共享服务完成。
- HTTP 使用 Qt Network 并禁用系统代理与自动重定向，超时由 `BridgeTimeouts::http`
  控制；本地子进程使用 Windows Job Object 终止整棵子进程树。
- 桥接脚本、JSON envelope、identity 字段和错误码保持基线；本地超时/取消对读操作
  可中止，写操作取消仅标记结果不确定，不自动重试。

## 验证范围

本次隔离验证实际执行：

- Release 构建与 `ChuangJie.Business.Models.Tests` CTest（1/1 通过）。
- 真实 Python 进程通过 `DefaultProcessPort` 启动临时 `fake_bridge.py`，验证 UTF-8 stdin
  roundtrip、读超时、写超时及未确认写入、子进程终止、取消和 `offlineProof` 传递。
- 真实 `QTcpServer` 经 `DefaultHttpPort` 验证 HTTP 请求、identity 头与响应解析。
- 真实 `QTcpServer` 验证 `LocalEnvironment::isListening` 的 IPv4/IPv6 loopback 与通配监听。
- 真实 `LocalEnvironment` 锁文件验证 1 字节初始化、竞争拒绝与释放后重新获取。
  真实 Python 子进程验证可自行获取同一个字节锁，模型拖放测试验证租约失败会保留源文件。
- 临时目录验证共享 `mods`、YAML、分类移动、同名冲突与路径穿越拒绝。
- 独立 consumer 工程以 `add_subdirectory` 引入本目录并链接 `cj::business::models`，
  构建和运行通过。

可设置 `CJ_BRIDGE_FIXTURE_SOURCE` 指向独立节点源码的 `lora` 服务目录，启用
`ChuangJie.Business.Models.ProductionBridge`。测试复用现有 Python 测试的隔离夹具，
让 C++ 客户端通过两份原版脚本验证停机证明、分类保存、旧 revision 冲突和资料列表。
本次两份原版 Python 测试另通过 35 项，跳过需要真实 ComfyUI 路径及 Windows venv
redirector 夹具的 2 项。
