# 服务接口约定（开发）

本文件锁定并行工作接口；用户产品文档位于项目外层文档目录。

## 运行与环境
ProcessRunner : IProcessRunner，实现 RunAsync。
ConfigStore(string path)：Task<AppSettings> LoadAsync(CancellationToken ct=default)，Task SaveAsync(AppSettings settings, CancellationToken ct=default)。
EnvironmentService(IProcessRunner runner)：EnvironmentProfile Detect(string root)，Task<EnvironmentProfile> CreateAsync(string target, string name, string seedPython, string gitPath, string repository, Action<string>? log=null, CancellationToken ct=default)。Detect 不执行程序、不写入参考目录，支持绘世目录、portable 和手动安装目录。
LaunchService(IProcessRunner runner)：IAsyncDisposable；event Action<string>? Log；event Action<LaunchStatus>? StatusChanged；LaunchStatus Status；static IReadOnlyList<string> BuildArguments(EnvironmentProfile profile)；Task StartAsync(EnvironmentProfile profile, NetworkSettings network, string? managedRoot=null, CancellationToken ct=default, IProgress<DownloadProgress>? progress=null)；Task StopAsync(CancellationToken ct=default)。具备完整 launch.* 能力时由 Native 会话启动和拥有进程树，并通过 HTTP 就绪、状态与日志轮询接线；缺少能力时保留 C# Process 与就绪检查 fallback。停止只作用于本服务启动并持有的进程树，不能只凭日志输出认定已就绪。
DiagnosticsService(IProcessRunner runner)：Task<IReadOnlyList<DiagnosticItem>> InspectAsync(EnvironmentProfile profile, CancellationToken ct=default)；Task<string> ExportAsync(EnvironmentProfile profile, string targetZip, IReadOnlyList<string> logLines, CancellationToken ct=default)。不得打包模型、用户工作流、凭据。

## 管理
GitService(IProcessRunner runner)：Task<GitState> StatusAsync(EnvironmentProfile profile, CancellationToken ct=default)；Task<IReadOnlyList<GitRevision>> HistoryAsync(EnvironmentProfile profile, int count=50, CancellationToken ct=default)；Task<IReadOnlyList<string>> BranchesAsync(EnvironmentProfile profile, CancellationToken ct=default)；Task FetchAsync(EnvironmentProfile profile, Action<string>? log=null, CancellationToken ct=default)；Task UpdateAsync(EnvironmentProfile profile, Action<string>? log=null, CancellationToken ct=default)；Task CheckoutAsync(EnvironmentProfile profile, string revision, Action<string>? log=null, CancellationToken ct=default)。拒绝覆盖 dirty，更新仅 ff-only。
PackageService(IProcessRunner runner)：Task<IReadOnlyList<PythonPackage>> ListAsync(EnvironmentProfile profile, CancellationToken ct=default)；Task InstallAsync(EnvironmentProfile profile, IReadOnlyList<string> packages, NetworkSettings network, Action<string>? log=null, CancellationToken ct=default)；Task UninstallAsync(EnvironmentProfile profile, IReadOnlyList<string> packages, Action<string>? log=null, CancellationToken ct=default)；Task InstallRequirementsAsync(EnvironmentProfile profile, string requirementsPath, NetworkSettings network, Action<string>? log=null, CancellationToken ct=default)。python -m pip，禁用任意 shell 命令和 option 注入。
PluginService(IProcessRunner runner)：Task<IReadOnlyList<PluginInfo>> ListAsync(EnvironmentProfile profile, CancellationToken ct=default)；Task InstallAsync(EnvironmentProfile profile, string repository, NetworkSettings network, Action<string>? log=null, CancellationToken ct=default)；Task SetEnabledAsync(EnvironmentProfile profile, string name, bool enabled, CancellationToken ct=default)；Task UpdateAsync(EnvironmentProfile profile, string name, Action<string>? log=null, CancellationToken ct=default)。启用/禁用采用 ComfyUI 的 .disabled 后缀，路径限制在 custom_nodes 的直接子目录。
DownloadService(HttpClient? client=null)：Task DownloadAsync(Uri source, string destination, IProgress<DownloadProgress>? progress=null, string? expectedSha256=null, CancellationToken ct=default)。临时.part、原子落盘，校验失败不替换现有文件。

所有管理服务真实执行；仅对用户通过 UI 选定的环境进行变更。开发测试只使用 .runtime 下自行创建的 fixtures，禁止操作 E 盘真实环境。
