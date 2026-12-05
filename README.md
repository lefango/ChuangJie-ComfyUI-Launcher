# 创界 ComfyUI 启动器

本仓库仅发布 Windows x64 安装成品和用户说明，不提供项目源码。

## 下载安装

请到 Releases 下载最新版本的 EXE 安装程序及 SHA256.txt。运行安装程序，按中文向导选择目录即可，无需解压或另装 .NET。

当前版本：0.1.2。

新装默认文件夹为 ChuangJie-ComfyUI-Launcher。安装目录使用 app、data、extensions、data/logs 等英文名称；界面和快捷方式保留中文。

- app：使用说明及卸载组件。
- data：配置；data/logs：日志。
- extensions：用户自行安装的启动器扩展。

升级时选择原安装目录。旧版中文数据目录会在首次运行时安全改名，目录冲突时保留原文件并提示。原来自选安装根目录不会擅自搬迁。卸载保留数据、用户扩展及外部 ComfyUI 环境。

安装包不包含 Python、Git、ComfyUI、模型、私人配置、示例扩展或开发资料。用户需要自行选择已有 ComfyUI 环境，或按使用说明建立独立环境。

安装器尚未配置发布者代码签名，Windows 可能提示未知发布者。可通过 SHA256.txt 核对下载完整性。公网完整新装及 GPU 大模型生成尚未完整验收。

详细说明见 INSTALL.md；安装目录 app 内也有使用说明。
