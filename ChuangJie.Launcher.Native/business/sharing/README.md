# 素材分享业务模块

本目录提供素材分享的 C++23 静态库 `cj::business::sharing`，用于替换
`ChuangJie.Launcher.Core/MaterialShares.cs` 与
`ChuangJie.Launcher.App/ShareServer.cs`、`ShareRelayAccess.cs`、
`ShareTunnel.cs` 中的分享业务。模块依赖 Qt 6.12.1 的 `Core` 和 `Network`，不创建
QML 顶层，也不修改现有 C ABI、公共调度或旧 C# 实现。

## 构建与接入

### 独立工程

```powershell
cmake -S ChuangJie.Launcher.Native/business/sharing `
  -B .runtime/business-sharing `
  -G Ninja `
  -DCMAKE_PREFIX_PATH=<Qt-6.12.1-msvc2022_64> `
  -DCMAKE_BUILD_TYPE=Release `
  -DBUILD_TESTING=ON
cmake --build .runtime/business-sharing --config Release
ctest --test-dir .runtime/business-sharing -C Release --output-on-failure
```

独立工程会自动执行 `include(CTest)`。MSVC 构建使用 `/utf-8 /W4`，并私有链接
`bcrypt` 和 `crypt32`，分别用于 Windows PBKDF2 和 DPAPI。

### 作为子目录接入

```cmake
find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)
set(CJ_BUSINESS_STANDALONE ON)
include(CTest)
add_subdirectory(ChuangJie.Launcher.Native/business/sharing sharing)
target_link_libraries(<宿主目标> PRIVATE cj::business::sharing)
```

宿主需要在启用 `CTest` 后设置 `CJ_BUSINESS_STANDALONE ON`，模块会把
`ChuangJie.Business.Sharing.Tests` 注册到总工程。未设置该变量时，子目录接入只构建
静态库，避免非独立工程的测试被无意加入。模块的公共头目录为
`ChuangJie.Launcher.Native/business/sharing/include`。

## Native 接口

### 操作服务

`ShareService` 是宿主使用的 QObject 生命周期入口。创建前需要已有
`QCoreApplication` 或派生应用对象，`start()` 和 `stop()` 应在同一线程调用。
典型配置如下。

```cpp
cj::sharing::ShareServiceOptions options;
options.dataDirectory = dataDir;          // shares.json 所在目录
options.libraryRoot = imageLibraryDir;    // materials/image_library
options.logDirectory = auditLogDir;       // 按日写入的 JSONL
options.staticDirectory = guestWebDir;    // 现有 share/index.html 等
options.primaryOrigin = publicOrigin;
options.publicRelays = relayOrigins;

cj::sharing::ShareService service(std::move(options));
if (!service.start().ok()) {
    // service.lastError()
}
```

`ShareServiceOptions` 还支持替换以下边界。

| 字段 | 用途 |
| --- | --- |
| `library` | 以自定义回调替代文件系统素材库读取和路径解析 |
| `preview` | 替代默认 FFmpeg WebP 预览转换器 |
| `protector` | 为保存的复用密码提供宿主加密适配，缺省使用与旧版兼容的保护器 |
| `passwordHelperPath` | 指定可信的托管兼容程序，默认从应用目录的 `share-protector` 调用 |
| `routes` | 每次请求读取当前已连接的主站和中继地址，并同步更新操作区显示的链接 |
| `clock` 或 `fixedTime` | 注入时钟，主要用于持久化和过期测试 |
| `startHttp` | 设为 `false` 时只保留操作和存储职责 |

`dispatch(requestId, action, body)` 支持的操作与仓库中的分享操作一致。

| action | `body` 关键字段 | 行为 |
| --- | --- | --- |
| `list`、`retry` | 无 | 返回当前状态，由宿主负责隧道重试 |
| `create` | `selection`、`duration`、`unit`、`note`、`password`、`reusePassword` | 创建并持久化分享 |
| `edit` | `token`、`selection` | 更新有效分享的选择范围 |
| `cancel` | `token` | 标记取消，访客路由立即返回 404 |
| `delete` | `token` | 从存储移除分享 |
| `restore` | `token` | 清除取消标记，使未过期分享重新可访问 |

`selection` 使用 `{all, categories, materials}`，其中分类和素材字段是以 ID 为键的布尔
映射。`duration` 必须为正整数，`unit` 仅接受 `minutes` 和 `hours`。

每次操作返回 `ShareResultEvent` 并发出 `resultReady` 信号。

| 字段 | 含义 |
| --- | --- |
| `requestId` | 请求标识，长度上限 160 |
| `ok` | 操作是否成功 |
| `payload` | `shares.result` JSON 状态对象 |
| `errorCode` | `invalid_request`、`invalid_selection`、`not_found` 等错误码 |
| `error` | 面向宿主的错误文本 |

成功状态的 `payload` 包含 `shares`、`defaults` 和 `networkError`。每条分享包含
`token`、`expiresAt`、`note`、`selection`、`cancelled`、`hasPassword` 和 `url`。
失败状态只包含 `type`、`requestId`、`ok=false` 和 `error`。存储或监听错误通过
`errorReported` 信号发送，并同步记录到 `lastError()`。

`ShareResultEvent` 当前是 C++ 信号参数。QML 承载层可以在宿主侧转成
`QVariantMap` 或注册元类型后再跨队列传递，本模块不引入 `QtQuick` 依赖。QML 与
Native 的绑定由集成层按现有调度方式完成。

### 访客连接与隧道适配

`ShareHttpServer` 可在不经过 `ShareService` 时单独使用，`ShareHttpServerOptions`
提供 `routes` 回调以便宿主按当前运行状态读取主地址和中继地址。

`ShareTunnel` 通过 `TunnelProcessFactory` 承载隧道进程，默认实现使用 `QProcess`
调用 `cloudflared tunnel --no-autoupdate --url <origin>`，从输出解析
`*.trycloudflare.com` 地址。`locate()` 只确认发行清单中的缓存文件或相邻
`dependencies/cloudflared.exe` 存在并通过 SHA-256 校验。当前模块不实现真实下载，
宿主必须预先提供可信文件。`ShareTunnel` 的动作是阻塞调用，应由宿主在后台工作线程
或任务中调用，并与 `ShareService` 的启停流程协调。

## 访客 HTTP 协议

本地监听只绑定 `127.0.0.1`。访客页面直接复用既有
`ChuangJie.Launcher.App/share` 前端，路由与旧 ASP.NET 服务保持下表兼容。

| 路由 | 方法 | 说明 |
| --- | --- | --- |
| `/s/{token}/` | `GET`、`HEAD` | 访客页面，记录 `visit` 日志 |
| `/s/{token}/share.css`、`share.js` | `GET`、`HEAD` | 静态资源，仅有效分享可访问 |
| `/s/{token}/catalog` | `GET`、`HEAD` | 选择快照、过期时间、备注和解锁状态 |
| `/s/{token}/preview?id=&folder=` | `GET`、`HEAD` | 640 像素 WebP 预览 |
| `/s/{token}/unlock` | `POST` | 校验密码并设置 `cj-share` Cookie |
| `/s/{token}/download?id=` | `GET`、`HEAD` | 单素材下载，支持 Range 和 ETag |
| `/s/{token}/archive` | `POST` | 准备一次 ZIP 下载 |
| `/s/{token}/archive/{ticket}` | `GET` | 立即生成并消耗一次性 ZIP 票据 |
| `/s/{token}/archive-file/{ticket}` | `GET`、`HEAD`、`DELETE` | 并行 ZIP 轮询、断线续传和释放 |

`unlock` 和 `archive` 要求 JSON 内容类型以及 `X-Share-Request: 1`，否则返回 415。
密码使用 PBKDF2-HMAC-SHA256 派生，迭代 600000 次，盐和结果按旧存储格式保存。
解锁 Cookie 使用 HMAC-SHA256，属性为 `Secure`、`HttpOnly`、`SameSite=Lax`，路径
限定到 `/s/{token}/`，过期时间与分享一致。错误密码返回 401 并记录
`password_failed`，日志不包含密码或明文令牌。

已取消、已删除或已过期的分享对所有访客路由返回 404。选择变化后，旧并行 ZIP 票据
返回 409，防止下载与当前授权范围不一致。单次 ZIP 票据用后失效，并行 ZIP 默认
访问闲置 10 分钟后清理，`DELETE` 成功返回 204。

### 断线恢复与缓存语义

单文件与并行 ZIP 都返回稳定 `ETag`、`Accept-Ranges: bytes` 和 206
`Content-Range`。后续分片可以携带 `Range: bytes=N-M` 和匹配的 `If-Match`，响应
头包含 `ETag` 和 `Content-Range`。过期 ETag 返回 412，非法范围返回 416。若请求
同时携带 `If-Range`，匹配时继续返回范围，不匹配时退回完整 200 响应。

访客前端会在下载中断后保留已知下载描述，重新获取控制信息并使用 Range 请求续传。
本地测试覆盖首段 Range、错误 ETag、单次 ZIP 和并行 ZIP 轮询。后续分片、ZIP
Range 续传和浏览器最终落盘行为由宿主或后续端到端测试验证。

## 持久化与访问保护

`ShareStore` 使用与旧程序兼容的 `shares.json`，读取时兼容大小写字段差异，写入时
先写临时文件再原子提交。存储包含有效分享、默认表单值和受保护的上次密码。
Windows 生产使用 `ChuangJie.Launcher.ShareProtector.exe` 调用原 ASP.NET Core Data Protection。
兼容程序使用原应用名 `ChuangJie Launcher Shares`、用途 `LastDownloadPassword.v1` 和现有的
`data/shares/keys` 当前用户 DPAPI 密钥环，读取时禁用自动生成密钥。密码通过私有标准输入输出传输。
构建时启用 `CJ_SHARING_BUILD_COMPAT` 并装配生成的 `share-protector` 目录，运行环境需要
.NET 10 和 ASP.NET Core 10。缺少兼容程序时，新密码以当前用户 DPAPI 格式 `dpapi:v1:<Base64>`
保存，并且已保存的旧版负载在兼容程序恢复后可继续使用。

路径解析只接受素材库根目录下的普通文件。读取前阻止绝对路径、`..`、控制字符、
符号链接和 Windows 重解析点。访客响应统一带有禁止缓存、`nosniff`、禁止嵌入、严格
引用策略和内容安全策略头。

资源限制如下。

| 项目 | 限制 |
| --- | --- |
| HTTP 连接 | 128 |
| 请求头 | 64 KiB |
| 请求体 | 1 MiB |
| 解锁请求体 | 4 KiB |
| 并行 ZIP 槽位 | 4 |
| 单次中继范围 | 小于 8 MiB |
| 预览源文件 | 128 MiB |
| 预览输出 | 8 MiB |
| Zip 条目 | 采用无压缩存储并写入 CRC32 |

## 中继路径

`ShareRelayAccess` 只允许主站处理 `GET`、`HEAD`、`POST`、`DELETE`，并保持与旧
Web 页面相同的主站流程。主站 `HEAD` 下载成功时返回 `X-Share-Relays` 和
`X-Share-Relay-Grant`。中继主机只允许 `GET /s/{token}/download` 和
`GET /s/{token}/archive-file/{ticket}`，并强制校验以下条件。

- `Host` 必须属于配置的中继列表，其他未知主机返回 403。
- `Origin` 必须等于主站 authority，否则返回 403。
- 请求必须携带匹配路径、查询、ETag、过期时间和主站 authority 的
  HMAC-SHA256 grant，并限制在 15 分钟内有效。
- 请求必须携带单段 Range 和 `If-Match`，不接受 `If-Range`，方法必须是 `GET`。
- 预检只放行 `GET`，CORS 响应包含精确的
  `Access-Control-Allow-Origin`、`Vary: Origin`、`Access-Control-Expose-Headers`、
  `ETag` 和 `Content-Range`。

缺少授权、grant 与资源不匹配、范围超限或 `If-Range` 的请求返回 401。

## 兼容性与验证边界

自动化测试使用 `QTemporaryDir` 和 `127.0.0.1` 随机端口，覆盖创建、编辑、停止、
删除、恢复、持久化、过期、密码、Cookie、Range、ETag、单次和并行 ZIP、断线范围
恢复、审计日志、中继授权与 CORS、重解析路径限制和假隧道适配器。

以下边界没有在本次自动化测试中真实接通。

- 没有调用真实 Cloudflare 公开隧道或公众中继，也没有使用真实凭证。
- `ShareTunnel` 的默认 `QProcess` 适配以假进程工厂验证，真实 `cloudflared`
  缓存校验和启动由集成环境验证。
- 没有实现 `cloudflared` 在线下载，也没有验证第三方 CDN 或公网防火墙行为。
- Windows 使用隔离的真实 ASP.NET Data Protection 密钥环验证旧格式保护与读取、
  丢失密钥环时的失败和复用密码。独立 DPAPI 测试验证原生格式与隔离熵。
- 没有修改 Native 顶层 CMake、C ABI、Qt/QML 界面、旧 C#、Python、公开访客页面
  或发布文件。
- 默认预览转换器要求宿主环境可找到 `ffmpeg` 与 `libwebp`，集成层可以改为现有
  ImageMagick 转换器。
- 共享模块测试使用单进程短连接请求，未做公网压测或跨进程故障注入。

运行测试时应保持隔离数据目录并禁止配置真实公网中继和隧道发行地址。
