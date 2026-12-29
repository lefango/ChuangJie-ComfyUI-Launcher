# P1 网络服务与传输结果

## 交付范围

Native 网络模块位于 `ChuangJie.Launcher.Native/src/network_transport.hpp` 与 `network_transport.cpp`。它提供 Qt Network 下载、镜像候选和探测、pip/Git 路由计划及传输故障分类。独立 HTTP fixture 与 21 项测试位于 `tests/network_transport_fixture/` 和 `tests/network_transport_tests.cpp`。

测试目标由独立 fixture CMake 工程构建。生产接入归 process-abi 分支，涉及共享 Native CMake、dispatcher、公共适配器和 `NetworkEnvironment`。宿主适配器负责把路由计划转换为 pip/Git 参数，并负责进程启动、输出收集和取消。Git clone 的临时目录及提交也由宿主进程路径负责。

## 接口与行为

- `DownloadService::download(sources, destination, expectedSha256, proxy, policy, progress, cancelled)` 接收 HTTP/HTTPS 候选源及可选的 由 64 个十六进制字符组成的 SHA-256 摘要。请求使用 identity 内容编码和 `NoLessSafeRedirectPolicy`，最多 10 次重定向。使用强 ETag 或 Last-Modified 发送 Range/If-Range。响应实际 URL 改变、收到完整响应或切换候选源时会从头写入。下载完成并通过所配置的校验后，`QSaveFile` 原子提交目标文件。提交时下载暂存与提交临时文件短暂并存。下载期间旧目标保持可读，失败或取消后保留原内容。
- `DownloadPolicy` 默认每源最多 3 次、全局最多 12 次，响应头及正文空闲超时为 120 秒，重试延时从 2 秒递增且封顶 30 秒，连续 TLS 握手失败上限为 5 次。托管实现的持续重试和最低速率切源策略未迁入这一接口。
- `MirrorRouter::parseProxy` 接受 HTTP 与 SOCKS5 代理 URI，支持 loopback 和 URI 凭据。HTTPS 代理 scheme 不受支持。凭据保存在 `QNetworkProxy` 对象中，错误文本不回显输入。空地址映射为 Qt 默认代理。
- `MirrorRouter::isValidCustomMirror` 接受无用户信息、查询和片段的非回环 HTTPS URL。`catalog(channel)` 返回候选。`probe(channel, source, probeEndpoint, proxy, timeout, cancelled)` 使用显式渠道选择探测资源，例如 PyPI 索引或 Git 发布资产。单个探测请求有超时、5 次重定向上限、响应体上限及取消检查。pip/PyTorch 探测还检查 wheel 链接主机和样本签名。生产调用将 `probeEndpoint` 留空。fixture 使用本机 HTTP 地址注入响应，`ProbeResult` 中仍返回正式候选。调用方将探测结果传给 `rank`，以便按显式选择或响应耗时排序并提供官方来源。
- `DownloadMirrors::candidates` 仅对配置启用且提供预期 SHA-256 的 Python 官方文件和 GitHub release 生成镜像候选，其他 URL 直接保留原地址。官方源保持回退项。
- `NetworkCommandRunner::plan(executable, arguments, pypi, git, torch)` 识别 `-m pip install` 和 Git 网络命令，返回候选路由和重试策略。`--no-index` 和用户显式配置的非 PyTorch index 保持有效。计划阶段使用配置和默认回退，探测、具体 wheel 兼容性判断、参数改写和进程执行由调用方负责。`isTransportFailure` 对已有命令诊断文本进行分类。
- 下载、探测和重试等待同步运行，在调用线程使用 Qt event loop。宿主须初始化 `QCoreApplication` 并在可处理 Qt 事件的线程调用。进度和取消回调在调用线程执行，跨线程设置取消状态时应使用线程安全的状态。生产 ABI 仍需映射工作线程、进度和取消句柄。

## 验证

使用 Qt 6.12.1 MSVC x64 kit、MSVC 14.51.36231、CMake 3.30.5 和 Ninja 构建 Release。可在 MSVC x64 开发者命令行从工作树根目录运行以下命令。

```text
cmake -S ChuangJie.Launcher.Native/tests/network_transport_fixture -B .runtime/network-transport-test-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="<Qt 6.12.1 msvc2022_64 路径>"
cmake --build .runtime/network-transport-test-build
ctest --test-dir .runtime/network-transport-test-build --output-on-failure -V
ctest --test-dir .runtime/network-transport-test-build --output-on-failure --repeat until-fail:20
```

CTest 1/1 通过，测试程序 21/21 通过，耗时 0.92 秒。连续复跑 20 轮全部通过，总耗时 16.89 秒。HTTP 代理用例验证本机监听器收到绝对形式请求目标和预期的 Host。其余用例覆盖注入测速、排序和官方回退、pip/Git 选路、HTTP 429/500 重试、响应头和正文超时、取消、Range/If-Range、重定向后的续传重置、SHA-256 及原子替换。全候选失败、摘要错误和取消时检查旧目标内容与暂存清理。成功用例在收到部分载荷后读取旧目标，并在提交后读取完整新目标。

fixture 的通信都在本机 HTTP 回环地址进行。公网镜像、TLS 握手和部署、代理认证、SOCKS5 实际流量、生产 ABI 接线以及安装成品运行均未实测。

## 构建、部署与许可证边界

共享 Native CMake 当前仍只查找并链接 Qt Core；独立 fixture 自行查找 Qt Core 和 Qt Network。因此本次 CTest 通过不代表共享 DLL 已链接 Network，也不代表生产部署已包含 TLS backend。Windows HTTPS 发布前需要核实 Qt 6.12.1 kit 实际使用的 TLS backend 和部署文件，并在干净环境验证。若使用 Schannel，Qt Windows 部署资料要求包含对应 Schannel backend 插件。

Qt Network 的 Qt 6.12.1 文档列出 LGPLv3/GPLv2 及第三方组件许可。发布前需依据实际 kit 核实 attribution 与 notices，现有通用 Qt license 文件不能单独证明 Network 第三方 notices 已齐全。

## Qt 官方资料

- [Qt Network 6.12.1 文档与许可信息](https://doc.qt.io/qt-6.12/qtnetwork-index.html)
- [QNetworkAccessManager 6.12.1](https://doc.qt.io/qt-6.12/qnetworkaccessmanager.html)
- [QNetworkReply 6.12.1](https://doc.qt.io/qt-6.12/qnetworkreply.html)
- [QNetworkRequest redirect 与 transfer timeout API 6.12.1](https://doc.qt.io/qt-6.12/qnetworkrequest.html)
- [QNetworkProxy 6.12.1](https://doc.qt.io/qt-6.12/qnetworkproxy.html)
- [QSaveFile 6.12.1](https://doc.qt.io/qt-6.12/qsavefile.html)
- [Qt TLS backend 部署 6.12.1](https://doc.qt.io/qt-6.12/ssl.html)
- [Qt Windows 部署 6.12](https://doc.qt.io/qt-6.12/windows-deployment.html)
- [Qt Network licenses and attributions 6.12.1](https://doc.qt.io/qt-6.12/qtnetwork-index.html#licenses-and-attributions)
- [Qt licensing 6.12](https://doc.qt.io/qt-6.12/licensing.html)
- [Qt 6.12.1 HTTP redirect 实现](https://github.com/qt/qtbase/blob/v6.12.1/src/network/access/qnetworkreplyhttpimpl.cpp)
- [Qt 6.12.1 QNetworkProxy 声明](https://github.com/qt/qtbase/blob/v6.12.1/src/network/kernel/qnetworkproxy.h)
- [Qt 6.12.1 QSaveFile 实现](https://github.com/qt/qtbase/blob/v6.12.1/src/corelib/io/qsavefile.cpp)
