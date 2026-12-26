# 创界启动器原生后端

此目录提供 Windows x64 Qt Core / C++23 后端基础层。当前共享库通过 C ABI 提供配置文件读取、配置原子保存和子进程参数/环境准备。WPF/WebView2 仍负责界面、进程启动和取消、输出日志及 ComfyUI 生命周期。

## 接口

include/chuangjie_launcher_native.h 定义 ABI v1。请求和响应使用 UTF-8 JSON。响应缓冲区通过原生 cj_launcher_free 释放，调用方不能跨 ABI 使用 Qt 类型或 C++ 对象。

当前操作如下。

- config.read 读取绝对路径配置文件，支持移除 UTF-8 BOM。
- config.save 通过临时文件原子替换配置并保留 .bak，写入失败时保留现有配置。
- process.prepare 规范化 pip 安装参数和子进程 Python 环境变量。它不启动或终止进程。

## 构建和验证

标准 MSVC x64 工具由 工具/构建原生后端.ps1 调用，CMake 的 C++23 配置在 MSVC 上使用当前编译器的最新标准模式。完整启动器成品构建由 工具/构建成品.ps1 先发布托管程序，再调用原生后端脚本，把 DLL 和所需运行时部署到同一应用目录。两个脚本都通过 QtRoot、ToolsRoot、VcVarsPath 和 CrtRoot 参数接收本机工具路径，原生脚本还支持 CMakePath 参数或 CHUANGJIE_CMAKE_PATH 环境变量选择 CMake 可执行文件，并支持 CHUANGJIE_QT_ROOT、CHUANGJIE_QT_TOOLS_ROOT、CHUANGJIE_VC_VARS64 和 CHUANGJIE_VC_CRT_ROOT 环境变量。

CMake 工程可独立构建。配置阶段需要 Qt 6.12.1 的 MSVC x64 Qt Core、CMake、Ninja 和 MSVC x64 构建环境。启用 CTest 后的本机测试覆盖 C ABI、Unicode 路径、配置备份和进程准备结果。

运行时载荷应带有 Qt6Core.dll、msvcp140.dll、msvcp140_1.dll、vcruntime140.dll、vcruntime140_1.dll 和本目录的 Qt-LICENSE.txt。Visual C++ 运行时 DLL 随应用部署，安装程序不执行 VC++ Redistributable 安装程序，也不进行机器级运行库安装。
