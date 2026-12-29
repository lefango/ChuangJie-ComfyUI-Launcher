# 创界启动器原生后端

此目录提供 Windows x64 Qt 6 Core、Network / C++23 原生后端。共享库通过 ABI v1 提供配置文件操作、短命令执行，以及 ComfyUI 长进程会话的启动、就绪检查、日志读取、停止和释放。WPF/WebView2 负责界面，托管 Core 会按 Native 能力选择原生实现，并在能力缺失时保留 C# fallback。

## 接口

include/chuangjie_launcher_native.h 定义 ABI v1。请求和响应使用 UTF-8 JSON。响应缓冲区通过原生 cj_launcher_free 释放，调用方不能跨 ABI 使用 Qt 类型或 C++ 对象。

当前操作如下。

- config.read 读取绝对路径配置文件，支持移除 UTF-8 BOM。
- config.save 通过临时文件原子替换配置并保留 .bak，写入失败时保留现有配置。
- capabilities 报告当前 ABI 支持的操作。
- process.prepare 规范化 pip 安装参数和子进程 Python 环境变量。
- process.run、process.read 和 process.cancel 执行短命令、读取增量双路输出并支持取消。
- launch.start、launch.status、launch.logs、launch.stop 和 launch.release 管理 ComfyUI 长进程会话及其所属进程树。

字段、状态和兼容行为详见 [文档/p1-process-interface.md](../文档/p1-process-interface.md)。

## 构建和验证

标准 MSVC x64 工具由 工具/构建原生后端.ps1 调用，CMake 的 C++23 配置在 MSVC 上使用当前编译器的最新标准模式。完整启动器成品构建由 工具/构建成品.ps1 先发布托管程序，再调用原生后端脚本，把 DLL 和所需运行时部署到同一应用目录。两个脚本都通过 QtRoot、ToolsRoot、VcVarsPath 和 CrtRoot 参数接收本机工具路径，原生脚本还支持 CMakePath 参数或 CHUANGJIE_CMAKE_PATH 环境变量选择 CMake 可执行文件，并支持 CHUANGJIE_QT_ROOT、CHUANGJIE_QT_TOOLS_ROOT、CHUANGJIE_VC_VARS64 和 CHUANGJIE_VC_CRT_ROOT 环境变量。

CMake 工程可独立构建。配置阶段需要 Qt 6.12.1 的 MSVC x64 Qt Core 和 Qt Network、CMake、Ninja 及 MSVC x64 构建环境。启用 `BUILD_TESTING` 时，配置和构建测试还需要 .NET 10 SDK。CTest 会构建 `tests/process_fixture` 并运行 Native 测试。短命令 fixture 覆盖 argv、工作目录、环境变量、双路输出、退出码和超时。长进程 fixture 覆盖启动、HTTP 就绪、日志读取、停止进程树、就绪超时和异常退出。生产部署脚本关闭 CTest，不需要 .NET SDK。操作字段与托管兼容行为详见 [进程接口契约](../文档/p1-process-interface.md)。

运行时载荷应带有 Qt6Core.dll、Qt6Network.dll、tls/qschannelbackend.dll、msvcp140.dll、msvcp140_1.dll、vcruntime140.dll、vcruntime140_1.dll 和本目录的 Qt-LICENSE.txt。Qt TLS backend 插件放在应用目录下的 `tls` 子目录中，Visual C++ 运行时 DLL 随应用部署，安装程序不执行 VC++ Redistributable 安装程序，也不进行机器级运行库安装。
