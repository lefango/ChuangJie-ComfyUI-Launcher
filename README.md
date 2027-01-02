# 创界 ComfyUI 启动器

面向 Windows x64 的 ComfyUI 桌面启动器，使用 C++23 和 Qt Quick/QML。它把 ComfyUI 环境、插件、模型、工作画布和运行日志集中在一个应用中，通过独立环境配置减少不同 ComfyUI 实例之间的依赖冲突。ComfyUI 原版画布由 WebView2 加载。

## 功能

- **安装与多实例隔离**  
  支持 Windows x64 安装、覆盖升级和配置保留。可以导入已有的 ComfyUI、绘世整合包或 portable 环境，也可以从仓库创建新的独立环境。每个环境分别记录 ComfyUI 路径、Python、Git、端口和启动参数。默认情况下，启动器自己的配置、缓存、日志、扩展和素材保存在安装目录内，模型可通过共享 `mods` 目录供已登记环境使用。

- **服务启动与运行日志**  
  在启动台一键启动或停止 ComfyUI，管理监听地址、端口、CPU/CUDA、显存模式、精度、预览方式和额外参数。状态栏显示启动状态，控制台页面持续显示进程输出，支持取消任务、终止 ComfyUI 和保存日志。默认日志位于 `data/logs`。

- **插件、包与提示词模板**  
  插件管理支持从 Git 仓库安装插件，刷新列表，启用或禁用，更新和切换版本。环境页面可安装 ComfyUI `requirements.txt`、Python 软件包和 PyTorch/CUDA 依赖。智能体页面支持创建、编辑、保存和删除本机提示词模板，并在对话中选用。

- **模型与素材管理**  
  模型管理覆盖 LoRA、`diffusion_models` 基础模型、`text_encoders` 文本编码器和 VAE，并支持分类浏览与打开对应目录。素材管理支持图片库、媒体导入、输出媒体查看和收藏。启动器维护共享模型路径，让多个已登记环境读取同一套模型目录。

- **工作流与画布设计器**  
  工作画布提供 Tela 视频、ComfyUI 原版画布和无限画布三个入口。ComfyUI 原版画布嵌入当前运行环境，可直接继续编辑和运行工作流。无限画布支持拖动、缩放和视图重置，Tela 页面用于视频任务与输出查看。

- **设置与更新**  
  设置页面提供主题、启动目的地、浏览器、网络镜像、代理、启动参数和补丁管理。版本管理覆盖 ComfyUI 内核、Python、CUDA、Git 及其软件包，支持刷新、安装、切换和环境恢复。启动器可以检查 GitHub 新版本，下载并校验安装包后安装更新，升级时保留配置和 ComfyUI 用户数据。

- **ComfyUI-ChuangJie 节点包**  
  启动器可以在选定的 ComfyUI 环境中安装和管理公开的 `ComfyUI-ChuangJie` 节点包。节点包提供创界 LoRA 管理器、分辨率选择、保存图像和加载素材图像节点，并附带简体中文界面词库。启动器安装包内置的 `ComfyUI-ChuangJie-Material-Image` 是独立的素材图像节点包，用于从启动器图片库读取素材。

## 发布与升级

Windows x64 完整安装程序、便携版、源码和 SHA-256 校验信息可从项目 Releases 获取。覆盖安装时选择原安装目录。0.8.9 使用另一个仓库的更新通道，从该版本升级时请手动运行安装程序。详情见 [Releases](https://github.com/lefango/ChuangJie-ComfyUI-Launcher/releases) 和 [0.9.4 发布说明](文档/发布记录/0.9.4/发布说明.md)。

## 从本仓库构建

### Qt 桌面宿主

正式宿主使用 Visual Studio x64 C++ 构建工具、CMake、Ninja、Qt 6.12.1 MSVC x64 和 Microsoft.Web.WebView2 1.0.4443.33 SDK。Qt 套件需包含 Quick Controls、Quick Dialogs 和 Multimedia。配置 CMake 时将 `CMAKE_PREFIX_PATH` 指向 Qt 套件，将 `WEBVIEW2_SDK_ROOT` 指向 NuGet 包解压目录。完整构建命令见 [Qt 宿主开发文档](ChuangJie.Launcher.Qt/README.md#构建环境)。

发布配置使用 `CMAKE_BUILD_TYPE=Release` 和 `BUILD_TESTING=OFF`。同一构建输出桌面 EXE 和 Native DLL。

### Windows x64 安装包

使用 PowerShell 7 运行 `工具/构建成品.ps1`。脚本接收 Qt Release 构建目录，装配 Qt 和 WebView2 运行依赖，使用 .NET 10 SDK 发布自包含的扩展宿主和分享密码工具，并调用 Inno Setup 6。成品默认写入仓库上一级的 `成品/0.9.4/`。

参数中的路径按本机构建环境填写。Qt 套件不含 WebP 插件时，通过 `-WebPPlugin` 提供匹配 Qt 版本和架构的 `qwebp.dll`。

```powershell
pwsh -NoProfile -File .\工具\构建成品.ps1 `
  -QtBuildDir ".runtime/qt-host/release/build" `
  -IsccPath "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" `
  -QtRoot "D:\Qt\6.12.1\msvc2022_64" `
  -WebView2SdkRoot "D:\packages\Microsoft.Web.WebView2.1.0.4443.33" `
  -WebView2Bootstrapper "D:\packages\MicrosoftEdgeWebView2Setup.exe" `
  -WebView2Runtime "D:\packages\MicrosoftEdgeWebView2RuntimeInstallerX64.exe" `
  -Cloudflared "D:\packages\cloudflared-2026.12.0.exe" `
  -LegacyPayload "D:\packages\0.9.2" `
  -CrtRoot "C:\path\to\MSVC\x64\Microsoft.VC145.CRT"
```

安装版与便携版使用相同的目录布局，启动入口为 `app/创界ComfyUI启动器.exe`。配置、模型、素材和扩展分别放在安装根目录下的 `data`、`mods`、`materials` 和 `extensions`。

## 主要目录

- `ChuangJie.Launcher.Qt/`：Qt Quick/QML 桌面宿主及 Native ABI 客户端
- `ChuangJie.Launcher.Native/`：C++23 核心与业务服务、原生 ABI
- `ChuangJie.Launcher.App/` 和 `ChuangJie.Launcher.Core/`：旧版宿主、兼容性组件和验收代码
- `frontend/`：旧版 React 前端和共享素材
- `bundles/`：随启动器分发的 ComfyUI 节点包
- `工具/`：构建、装配、安装和验收脚本

许可证与第三方依赖说明见 [frontend/THIRD_PARTY_NOTICES.txt](frontend/THIRD_PARTY_NOTICES.txt) 和 [Qt-LICENSE.txt](ChuangJie.Launcher.Native/Qt-LICENSE.txt)。

## GitHub

桌面应用源码与构建说明位于 [ComfyUI-Launcher 分支](https://github.com/lefango/ChuangJie-ComfyUI-Launcher/tree/ComfyUI-Launcher)。问题反馈请前往 [GitHub Issues](https://github.com/lefango/ChuangJie-ComfyUI-Launcher/issues)，并附上启动器版本、复现步骤和相关日志。
