# 创界启动器 React 前端

修改 UI 前按上级 `AGENTS.md` 与用户确认是否先预览。可交互的独立评审副本位于 [启动器完整交互网页预览](../../文档/界面编辑/2026-12-12-启动器完整交互网页预览/README.md)。

启动台、页面导航、状态反馈、子菜单与内嵌画布均遵守黑曜鎏金、极光冰境、绮紫星轨、云水青瓷四套主题。黑曜鎏金是初次安装默认主题。主题标识与显示名由 src/bridge/contracts.ts 的 Theme、themeNames 和 normalizeTheme 维护，浏览器和原生窗口颜色分别由 src/studio.css 与 ChuangJie.Launcher.App/MainWindow.cs 的 SetTheme 同步。新页面按相同 CSS 变量绘制表面、文字、边框、强调色和选中反馈，继续支持减少动态效果。升级或新增页面时保持完整主题矩阵和首帧、设置持久化及旧石墨/墨蓝配置兼容验收。部署、页面和动效沿用当前正式 React、TypeScript、Vite、Tailwind CSS、shadcn/ui 与 Motion for React。图标由 Lucide 和本地创界品牌资源组成。

## 构建和验证

在本目录运行以下命令。

~~~powershell
npm run typecheck
npm test
npm run build
npm run preview
~~~

预览地址为 http://127.0.0.1:4173/ 。普通浏览器可以查看页面，真实配置和操作通过启动器 WebView2 消息桥执行。在源码根构建 `ChuangJie.Launcher.App` 会自动构建并装配前端。已有 dist 可使用 `-p:LauncherBuildFrontend=false` 跳过前端构建，装配仍执行逐文件 SHA-256 校验。

生产入口为 `src/main.tsx` 和 `src/App.tsx`。`bridge/client.ts` 保留宿主 `{command,payload}` 协议和单消息订阅，`state/launcher.ts` 合并权威快照、隔离环境和编辑草稿。`window.launcherUi` 提供宿主兼容入口，`window.launcherLora` 提供资料库兼容入口。

## 页面与动效

「工作画布」第一项是 Tela 视频，第二项是 ComfyUI 原版画布。从启动台启动 ComfyUI 并选择画布作为启动目的地时，会直接显示原版画布。

在 Tela 的「版本管理」中检查官方发布，选择 Windows x64 版本和 CUDA 变体后安装。启动器校验发布包的大小和 SHA-256，将版本安装到自身的 `tools/tela/versions`。「启用所选版本」可切换已经安装的版本。

Tela 从共享 `mods` 读取模型。将视频模型放在 `mods/diffusion_models`，将相应的文本编码器与 VAE 放在 `mods/text_encoders` 和 `mods/vae`。这三处都支持一级分类子目录。目录根已有 Tela 默认编码器时沿用 Tela 的选择。其余情况下，启动器可识别每类唯一的兼容 H3 编码器或 VAE。启用二采时，将兼容的 H3 潜空间放大模型直接放在 `mods/latent_upscale_models` 下。二采步数设为 0 时使用单次采样。H3 输出分辨率的宽和高为 32 的倍数。 [Tela 模型布局和参数](https://github.com/sfumato-ai/tela/blob/main/docs/cli.md)

「选择素材」可读取创界图片库、导入本地图片/视频/音频，以及复用 Tela 已生成的视频。启动器将导入文件复制到 `materials/media_library`。有可用的 FFmpeg 和 ffprobe 时，保存时长、尺寸和预览封面。成片保存在 `materials/output_media`，可在「素材管理 → 输出媒体」播放。点击成片旁的「收藏到素材库」可保留一份独立副本，供后续任务选用。

环境管理包含 ComfyUI 内核、Python、CUDA 和 Git，插件管理有单独入口。CUDA 页按运行时版本显示兼容选项，安装时由宿主选定配套的 PyTorch 依赖。三个环境组件页统一提供版本列表、刷新和环境恢复操作，检测详情可在列表下方展开。

AI 设置直接打开在线 AI 配置，支持配置列表、启用和默认配置、获取服务模型并从下拉列表选择、连接测试、超时、最大令牌数、温度和提示词注入。模型列表通过宿主按服务的 OpenAI 兼容接口获取。更换服务地址时需填写新服务的密钥。配置通过宿主持久化到启动器的 `settings.json`。页面依据 `apiKeySet` 提示密钥已保存。旧路由 `ai-local`、`ai-local-catalog`、`ai-local-models`、`ai-local-vision` 和 `ai-local-settings` 均转到 `#/ai`。

智能体使用启用的在线模型进行多轮对话，支持切换模型、错误提示和 Tokens 统计。已有历史继续通过 `chuangjie.agents.workspace.v1` 读取。打开已有会话后可以使用所选在线模型接着聊，历史中的用户消息和模型回复会作为上下文发送。输入框下方提供素材入口，素材弹窗支持搜索、分类浏览、跨分类多选和对话草稿预览。提示词模板由用户自行创建、编辑、保存和删除，并保存在本机；选择后显示预设名称，发送时作为独立提示词注入，优先级低于 AI 设置中的系统提示词。

每个路由保持唯一常驻 DOM 和独立滚动区，页面过渡最多显示当前与退出两层，退出层 inert。Motion 负责页签、侧栏和弹窗连续过渡，系统减少动画偏好通过 matchMedia 实时订阅。LoRA 与分类填写后直接保存，不自动保存或恢复本机草稿，不要求人工复核；取消或关闭表单即放弃未提交修改。创建保存后立即显示分类，确认删除后立即移除卡片，编辑后的名称和封面也立即显示；后台队列继续处理文件，刷新按已确认数据叠加待提交修改，保留原有身份、epoch、revision 和稳定分类 ID 检查。旧版本草稿存储不再使用。协议详见 `../ChuangJie.Launcher.App/bridge/README.md`。

模型管理侧栏依次显示 LoRA、`diffusion_models`（基础模型）、`text_encoders`（CLIP 文本编码器）和 VAE。每页先显示「全部分类」，再显示未分类页签。侧栏底部通过 `folder.open` 打开相应共享子目录。宿主在启动器根目录维护 `mods` 和专属的 `chuangjie_extra_model_paths.yaml`，供所有登记的 ComfyUI 环境读取共享模型。

在线 AI 配置读取、保存、测试和对话命令定义在 `src/features/settings/ai-client.ts`。每条配置可填写默认系统提示词，宿主会随模型测试和每轮对话发送。宿主协议详见 `../ChuangJie.Launcher.App/bridge/README.md`。智能体会话历史保存在浏览器 localStorage，与宿主中的 AI 配置和 API 密钥相互独立。

即时显示专项使用 `python -B tests/verify_lora_immediate.py`，需先启动生产预览，默认连接 4187 端口。此脚本刻意扣留创建和删除的合成宿主回包，验证列表在回包之前已变化，以及刷新不会撤销待处理的界面结果。

## 验收工具

先启动生产预览，再运行无界面应用回归。

~~~powershell
python tests/verify_application.py
~~~

应用回归使用合成宿主覆盖在线 AI 配置、旧入口跳转和历史会话续聊。真实 WPF/WebView2 验收从源码根执行，使用新建隔离目录、透明非激活窗口和独立配置。

~~~powershell
pwsh -NoProfile -File 工具/验收React宿主.ps1
~~~

真实 LoRA 测试使用已有隔离 Python、ComfyUI 源码和本次创建的模型资料夹具。

~~~powershell
dotnet build 工具/tests/LoraHostProbe/LoraHostProbe.csproj -c Release -p:LauncherBuildFrontend=false
.\.runtime\host\.venv\Scripts\python.exe -B 工具/tests/test_lora_host_acceptance.py --run --phase offline
.\.runtime\host\.venv\Scripts\python.exe -B 工具/tests/test_lora_host_acceptance.py --run --phase online
~~~

智能体标准对话界面的设计与验收记录位于 `../../文档/界面设计/2026-12-08-智能体标准对话界面/验收记录.md`；上一轮在线 AI 验收记录仍位于 `../../文档/界面设计/2026-12-08-智能体页面与在线AI/验收记录.md`。真实宿主全页矩阵原始记录位于源码 `.runtime/react-host-*` 或当次文档证据目录。Windows 多 DPI 切换、GPU 出图和真实第三方模型服务仍需单独验收。

## 来源与许可

`shadcn-sources.json` 记录组件来源和定制，`THIRD_PARTY_NOTICES.txt` 汇总第三方许可。旧 `ChuangJie.Launcher.App/ui` 保留迁移参考，运行输出的 HTML/JS/CSS 来自 Vite dist。
