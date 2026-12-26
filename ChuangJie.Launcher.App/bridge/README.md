# LoRA 本地桥接协议（protocol 1）

## 启动器 WebView2 在线 AI 命令

本节描述 React 页面与启动器宿主之间的在线 AI 命令，不属于下方 LoRA Python 本地桥接协议。页面通过 `window.chrome.webview.postMessage({command,payload})` 发送；宿主只接受 `https://launcher.local` 可信源和已登记命令白名单。请求和响应字段使用 camelCase。

- `ai.configs.get`：`{requestId}` → `{type:"aiConfigs",requestId,ok,configs,defaultId}`。
- `ai.configs.save`：`{requestId,configs,defaultId}` → `aiConfigs`。每个配置包含 `id,name,apiBase,model,timeout,maxTokens,temperature,systemPrompt,enabled`。`apiKey` 可选，省略或 `null` 保留同 ID 已有密钥，空字符串表示清除。响应回传 `systemPrompt` 和 `apiKeySet`。
- `ai.models.list`：`{requestId,config:{id,apiBase,apiKey?,timeout}}` → `{type:"aiModels",requestId,ok,models:[string],error,elapsedMs}`。宿主通过配置地址请求兼容 OpenAI 的 `/models`；留空的新密钥沿用同 ID 已保存密钥，但已修改服务地址时必须填写该服务的密钥。
- `ai.config.test`：`{requestId,config:{...}}` → `{type:"aiTestResult",requestId,ok,message,elapsedMs}`。测试使用草稿地址、模型和参数；未提交新密钥时复用同 ID 已保存密钥。
- `ai.chat`：`{requestId,configId,templatePrompt?,messages:[{role:"user"|"assistant",content}]}` → `{type:"aiChatResult",requestId,ok,content,completionTokens,tokensEstimated,elapsedMs,error}`。`templatePrompt` 可选，单独承载当前所选提示词模板。

`systemPrompt` 最多 2,000 个字符。模板提示词最多 20,000 个字符，空白模板按未选择处理。模型配置提示词作为首条 `system` 消息发送，所选模板作为下一条 `system` 消息发送，两者都排在 user/assistant 对话历史之前。只接受 `user` 和 `assistant` 对话消息，系统提示词不能混入历史。模型设置页留空会关闭该配置的提示词注入。

例如：

```json
{"command":"ai.chat","payload":{"requestId":"...","configId":"...","templatePrompt":"按所选模板组织内容。","messages":[{"role":"user","content":"你好"}]}}
```

配置持久化在启动器用户配置 `settings.json` 的 `ai` 节点（`configs`、`defaultId`），使用现有 `ConfigStore` 原子写入并保留 `.bak`。配置最多 50 个；超时限制 1–600 秒，最大令牌数 1–1,000,000，温度 0–2。`defaultId` 必须指向已启用配置；保存时若默认配置不可用，自动选择第一个启用配置。

`ai.chat` 只使用已启用配置：`configId` 非空时按该 ID 查找，否则使用默认配置，再回退到第一个启用配置。请求由宿主发出，页面 CSP 的 `connect-src 'none'` 禁止前端直连模型接口。地址必须是 http/https 绝对地址，未显式以 `/chat/completions` 结尾时自动补 `/v1/chat/completions`；已有 `/v1` 时补 `/chat/completions`。对话支持 1–100 条消息、单条最多 20,000 字符、总上下文最多 200,000 字符，最后一条必须是用户消息；智能体按轮次发送完整 user/assistant 历史。

宿主不记录 API 密钥；模型列表和对话的错误消息会把密钥和 `Bearer` 头替换为 `[已隐藏]`。请求超时按各操作的独立状态返回，HTTP 失败返回包含状态码的脱敏错误。模型列表只接纳非空唯一 ID，最多 500 个；无可用项或响应格式不正确会提示重试。输出 Tokens 优先读取接口 `usage.completion_tokens`；缺失时由宿主估算并返回 `tokensEstimated:true`，页面显示“（估算）”。密钥掩码、旧配置兼容、地址规范化、模型列表、usage/估算、脱敏和超时由 `ChuangJie.Launcher.Tests/AiTests.cs` 覆盖，命令白名单由 `UiMessageContractTests.cs` 覆盖。`ai.configs.save` 和 `ai.chat` 的消息上限为 256 KiB，其余 AI 命令沿用 16 KiB。

宿主将旧版 `localAi.*` 和 `ai.chat.local` 作为未授权命令拒绝。常规配置保存仍保留已有 `LocalAi` 节点的 JSON 值。

## LoRA Python 桥接

使用所选环境的 Python 执行 `bridge/lora_bridge.py`，stdin 写入一个 UTF-8 JSON 后关闭。stdout 最后一行为 `{ok:true,result:...}` 或 `{ok:false,error,code}`；诊断输出写 stderr。每次进程处理一个请求，禁止自动重试写入。请求上限 12 MiB。

```json
{"comfyPath":"D:/ComfyUI","userId":"default","host":"127.0.0.1","port":8188,"operation":"describe","body":{},"query":{},"extraArguments":[]}
```

可选 `userDirectory`、`extraModelPaths`（一个路径或路径数组）。`extraArguments` 必须是实际启动配置的完整额外参数数组，尤其是 `--base-directory`、`--models-directory`、`--output-directory`、用户目录和额外模型配置；不要遗漏影响目录的参数。重复的单值路径参数拒绝。相对配置路径按 ComfyUI 工作目录解释。使用所选 ComfyUI 的轻量 CLI 解析器、实际 `folder_paths.py` 和 `utils/extra_config.py`，不执行 ComfyUI 或插件的顶级初始化，不加载 torch 或模型运行时。ComfyUI CLI 要求已存在的用户/模型目录时沿用该限制，describe 不创建目录。

仅定位启用的 `custom_nodes/ComfyUI-ChuangJie-Integrated-Console/lora` 或 `custom_nodes/ComfyUI-ChuangJie/modules/unified/lora`；多个不同提供者、禁用的提供者、根目录嵌套等均拒绝。服务实现直接加载该安装目录的 Service、Store、Catalog、Filesystem，不使用开发源码替换已安装服务。旧 0.2.40 安装可只读；缺少新共享安全能力时禁止写入。

`describe` 返回平面 identity：`protocol,comfyPath,userDirectory,userId,libraryPath,roots,servicePath,environmentLockPath,capabilities`。五个身份字段为规范绝对路径/用户ID，`libraryPath` 是资料库根目录，数据库仍为该目录的 `library.sqlite3`；roots 保持实际注册顺序并包括当前 ComfyUI 添加的 output/loras。describe 不初始化数据库、不创建锁、不恢复事务、不写 pyc。capabilities 是对象，包含 `crossProcessLock,offlineProofRequired,stableCategoryIdRequired,requestReceipts`；当前不提供 requestId 回执。

启动器所有非 describe 的本地请求必须携带上次核实的 `expectedIdentity`，由 C# 传输层保留原对象写入 stdin 请求。bridge 比对 `comfyPath,userDirectory,userId,libraryPath,roots`；实际写入或 library 恢复事务还须在取得环境锁后重新解析配置并再次比对，在构造可写 Store 之前拒绝变动。直接旧协议调用可省略该字段以保持既有工具兼容，启动器不能省略。身份不符返回 `ENVIRONMENT_MISMATCH`，断开连接并要求重新连接。

在线 `GET /cj-unified-loader-test/v1/loras/identity` 返回同样的平面对象，另有每次服务实例随机生成的 `instanceId`。仅回环客户端或 TCP remote 地址等于本机实际 socket 地址的本机网卡连接可访问，不信任代理头；有 Origin 时必须同源。响应禁止缓存。

启动器在线变更必须携带 `X-CJ-LoRA-Identity: <base64(UTF8(JSON(identity)))>`，使用本次 GET 得到的完整对象。API 在打开可写 Store 前及实际 dispatch 前严格匹配 `comfyPath,userDirectory,userId,libraryPath,roots,instanceId`；不匹配/格式无效返回 409，不写入。应用层头上限 16 KiB，HTTP 服务自己的头限制可能更小，超限也会拒绝。原生前端不带此头时保留原权限和协议。只比较先前 GET 的五字段不足以授权后续写入。

操作与现有 HTTP Service 保持一致：

- `library`：query 支持 scope/category/q/offset/limit/refresh，默认 LoRA；只读资料和现有权重扫描。
- `lora,category,preset,delete,delete-empty-category,delete-lora-file,relink,organize-preview,organize`：body 交给同源服务，包含现有 revision 校验和同一文件日志事务。organize-preview 可能恢复日志，视为需要停机证明的操作。
- `previews,preset-read,apply,sync`：沿用同源只读操作。
- `covers`：body `{data:"base64图片"}`，result `{cover:"哈希.png"}`，图片上限 8 MiB。
- `cover`：body `{key:"哈希.png"}`，result `{data:"base64图片",mime:"image/png"}`，只接受服务生成的哈希键。

不提供任意命令、任意文件读取或打开系统文件夹操作。创建 category/preset 必须提供稳定的客户端 `body.id` 和 revision，同一次提交失败后再次保存仍使用同一 ID；已有 revision 防止重复覆盖。启动器 LoRA/分类表单不持久化或恢复本机草稿，不提供复核步骤。提交失败或响应丢失显示错误；用户再次点击保存时自动读取当前记录、更新版本并保留本次明确修改的字段，然后提交。不会自动重试写入。取消未保存的新分类后再次创建使用新 ID。当前没有离线排队。

本地请求支持顶层可选 `expectedIdentity`（先前 describe 返回的完整对象）。为兼容旧的直接集成调用，省略或 null 时沿用旧协议；提供时严格比较 `comfyPath,userDirectory,userId,libraryPath,roots`，不匹配返回 `ENVIRONMENT_MISMATCH`，不打开可写资料库。C# 启动器对所有非 describe 本地调用必传此字段。可写分支在取得环境锁后重新解析配置并再次核验，覆盖 WRITES 和 library 的待恢复事务；核验发生在停机检查及可写 Store/日志恢复前。

离线写入必须附加：

```json
{"offlineProof":{"parentPid":1234,"state":"stopped","launchesBlocked":true}}
```

父进程须持有自己的同环境操作闸门，确认 Stopped/Failed，排除正在启动/关闭/更新，并在本次调用期间阻止任何新的启动。parentPid 为实际调用方 PID。Windows venv redirector 允许最多四层 Python 中间进程，逐层核对可执行文件和包含本绝对 bridge 脚本路径的命令行；不能核对时拒绝。HTTP 失败不能作为证明。

环境锁为 `<comfyPath>/.chuangjie-lora-environment.lock` 第 0 字节独占 OS 字节锁。父进程在 Process.Start 前获取，进程创建成功、PID 已可见后释放；若启动失败也必须释放。插件在 API 注册阶段等待同锁并持有到进程退出；离线桥接持锁完成系统进程/端口检查和整个事务。父进程不要在运行期持有此锁，否则插件注册无法完成。锁文件永久保留，不删除或替换。Windows 可使用 FileStream（FileShare.ReadWrite）Lock(0,1)/Unlock(0,1)，与 Python msvcrt 字节锁互通。

桥接另检查同环境的 Python main.py 主进程（包含启动阶段和其他端口），并通过 IPv4/IPv6 独占 bind 检查监听端口。本机网卡 host 先通过绑定验证归属；无法查询的 Python、无法归属工作目录的 bare main.py / python -m main、非本机接口等都拒绝离线写入。父声明、进程扫描、环境互斥缺一不可。

资料库 `<libraryPath>/.library.lock` 是可重入跨进程锁，与 SQLite BEGIN IMMEDIATE 配合，覆盖 recover、文件事务、提交后的日志完成和封面上传。进程退出或被杀后 OS 释放锁，原日志保留。若 library 发现 applying migration，它必须取得环境锁并核实 offlineProof 才能通过同源可写 Service.library 恢复；没有有效证明返回 `RECOVERY_REQUIRED`，请停机后携带证明刷新，或等待在线 ComfyUI 队列空闲后通过在线刷新恢复。describe 永远不恢复。

主要错误 code：`CONFLICT,NOT_FOUND,INVALID,INVALID_ARGUMENTS,ENVIRONMENT_MISMATCH,AMBIGUOUS_SERVICE,SERVICE_MISSING,SERVICE_UPGRADE_REQUIRED,OFFLINE_UNPROVEN,SERVER_RUNNING,RECOVERY_REQUIRED,BUSY,STORAGE_ERROR,BRIDGE_ERROR`。代码使用大写，客户端可不区分大小写。

隔离测试：`<有 aiohttp/Pillow/PyYAML 的 Python> -B -m unittest discover -s bridge/tests -p 'test_*.py'`。实际 ComfyUI 路径实现测试可用 `COMFY_SOURCE_ROOT` 指定只读核心源码；venv redirector 专项在已有启动器隔离 venv 存在时执行。所有模型、资料和服务副本创建于本次临时目录，不操作日常数据。完整真实宿主验收另由项目集成测试负责。
