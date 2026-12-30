# 创界 ComfyUI 启动器

面向 Windows x64 的 ComfyUI 桌面启动器。它把 ComfyUI 环境、插件、模型、工作画布和运行日志集中在一个 WPF/WebView2 应用中，并通过独立环境配置减少不同 ComfyUI 实例之间的依赖冲突。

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

Windows x64 完整安装程序发布在[旧仓库 Releases](https://github.com/lefango/ChuangJie-ComfyUI-Launcher/releases)。启动器 0.8.8、0.9.0、0.9.1 和 0.9.2 使用该仓库的正式 Release 更新通道。0.8.9 使用了新仓库更新通道，需从旧仓库手动下载并覆盖安装 0.9.2 一次。升级时选择原安装目录，启动器配置和 ComfyUI 用户数据会保留。详见[0.9.2 发布说明](文档/发布记录/0.9.2/发布说明.md)。

## 从本仓库构建

### 前端

需要 Node.js 和 npm。在仓库根目录执行：

```powershell
npm ci --prefix .\frontend
npm run build --prefix .\frontend
```

前端使用 React、TypeScript 和 Vite。构建产物位于 `frontend/dist/`。

### 启动器项目

需要 .NET 10 SDK。项目会在构建时自动构建并装配前端：

```powershell
dotnet build .\ChuangJie.Launcher.App\ChuangJie.Launcher.App.csproj -c Release
```

如果已经有可用的 `frontend/dist/`，可以跳过前端构建：

```powershell
dotnet build .\ChuangJie.Launcher.App\ChuangJie.Launcher.App.csproj -c Release -p:LauncherBuildFrontend=false
```

### Windows x64 安装包

完整安装包由 `工具/构建成品.ps1` 生成。它会发布 self-contained 的 `win-x64` 应用，构建 Qt 原生后端，装配 WebView2 和内置资源，生成安装内容清单与 SHA-256，并调用 Inno Setup 6 生成安装器。

需要准备 .NET 10 SDK、Node.js/npm、Qt 6.12.1 MSVC x64、CMake、Ninja、Visual Studio x64 构建环境、Visual C++ x64 运行库文件和 Inno Setup 6。`ToolsRoot` 下需要能找到 `CMake_64\bin\cmake.exe` 和 `Ninja\ninja.exe`。下面的 Visual Studio、Qt 和运行库路径只是示例，请替换为本机实际路径。

```powershell
pwsh -NoProfile -File .\工具\构建成品.ps1 `
  -IsccPath "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" `
  -QtRoot "D:\Qt\6.12.1\msvc2022_64" `
  -ToolsRoot "D:\Qt" `
  -VcVarsPath "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" `
  -CrtRoot "C:\path\to\MSVC\x64\Microsoft.VC143.CRT"
```

也可以单独使用 `工具/构建原生后端.ps1` 构建 Qt/C++ 后端。完整安装包的临时构建目录位于 `.runtime/`，构建脚本会在流程完成后清理成功的临时目录。

## 主要目录

- `ChuangJie.Launcher.App/`：Windows WPF 宿主、WebView2 桥接、启动与更新流程
- `ChuangJie.Launcher.Core/`：环境、进程、插件、模型、素材、更新和配置服务
- `ChuangJie.Launcher.Native/`：Qt 6 / C++23 原生后端
- `frontend/`：React 前端和画布页面
- `bundles/`：随启动器分发的 ComfyUI 节点包
- `工具/`：构建、装配、安装和验收脚本

许可证与第三方依赖说明见 [frontend/THIRD_PARTY_NOTICES.txt](frontend/THIRD_PARTY_NOTICES.txt) 和 [Qt-LICENSE.txt](ChuangJie.Launcher.Native/Qt-LICENSE.txt)。
