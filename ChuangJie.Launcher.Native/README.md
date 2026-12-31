# 创界启动器原生后端

Windows x64 原生后端采用 C++23 和 Qt 6。Qt Quick 宿主通过共享 DLL 调用配置、进程、网络、环境、组件、插件和业务服务，旧宿主继续使用 ABI v1。调用方通过 `capabilities` 读取运行时支持的操作。[核心服务](core_services/INTEGRATION.md) · [业务服务](business/README.md) · [Qt 命令](../ChuangJie.Launcher.Qt/命令接入.md)

## 接口

include/chuangjie_launcher_native.h 定义 ABI v1。请求和响应使用 UTF-8 JSON。响应缓冲区通过原生 cj_launcher_free 释放，调用方不能跨 ABI 使用 Qt 类型或 C++ 对象。

基础操作包括下列接口。

- config.read 读取绝对路径配置文件，支持移除 UTF-8 BOM。
- config.save 通过临时文件原子替换配置并保留 .bak，写入失败时保留现有配置。
- capabilities 报告当前 ABI 支持的操作。
- process.prepare 规范化 pip 安装参数和子进程 Python 环境变量。
- process.run、process.read 和 process.cancel 执行短命令、读取增量双路输出并支持取消。
- launch.start、launch.status、launch.logs、launch.stop 和 launch.release 管理 ComfyUI 长进程会话及其所属进程树。

字段、状态和兼容行为详见 [文档/p1-process-interface.md](../文档/p1-process-interface.md)。

## 构建和验证

正式构建从 Qt 桌面工程同时生成 EXE 和 Native DLL。`工具/构建成品.ps1` 接收 Release 构建目录，装配 Qt 和 VC++ 运行时、WebView2、扩展宿主与分享密码工具。[构建参数](../README.md#从本仓库构建)

CMake 工程可独立构建。配置阶段需要 Qt 6.12.1 的 MSVC x64 Qt Core 和 Qt Network、CMake、Ninja 及 MSVC x64 构建环境。启用 `BUILD_TESTING` 时，配置和构建测试还需要 .NET 10 SDK。CTest 会构建 `tests/process_fixture` 并运行 Native 测试。短命令 fixture 覆盖 argv、工作目录、环境变量、双路输出、退出码和超时。长进程 fixture 覆盖启动、HTTP 就绪、日志读取、停止进程树、就绪超时和异常退出。构建完整安装包时，.NET 10 SDK 用于发布两个自包含的兼容工具。操作字段与托管兼容行为详见 [进程接口契约](../文档/p1-process-interface.md)。

运行时载荷应带有 Qt6Core.dll、Qt6Network.dll、tls/qschannelbackend.dll、msvcp140.dll、msvcp140_1.dll、vcruntime140.dll、vcruntime140_1.dll 和本目录的 Qt-LICENSE.txt。Qt TLS backend 插件放在应用目录下的 `tls` 子目录中，Visual C++ 运行时 DLL 随应用部署，安装程序不执行 VC++ Redistributable 安装程序，也不进行机器级运行库安装。
