using System.Text.Json;
using System.Text.Json.Serialization;

namespace ChuangJie.Launcher.Core;

public sealed record EnvironmentProfile
{
    public string Id { get; init; } = Guid.NewGuid().ToString("N");
    public string Name { get; set; } = "ComfyUI";
    public string RootPath { get; set; } = "";
    public string ComfyPath { get; set; } = "";
    public string PythonPath { get; set; } = "";
    public string GitPath { get; set; } = "git";
    public LaunchOptions Launch { get; set; } = new();
}

public sealed record LaunchOptions
{
    public string Host { get; set; } = "127.0.0.1";
    public int Port { get; set; } = 8188;
    public string Device { get; set; } = "auto";
    public string VramMode { get; set; } = "auto";
    public string Attention { get; set; } = "auto";
    public string Precision { get; set; } = "auto";
    public string PreviewMethod { get; set; } = "none";
    public bool DisableCustomNodes { get; set; }
    public bool EnableCors { get; set; }
    public bool DisableCudaMalloc { get; set; }
    public bool DisableSmartMemory { get; set; }
    public bool Deterministic { get; set; }
    public string VaePrecision { get; set; } = "auto";
    public string UnetPrecision { get; set; } = "auto";
    public string ExtraModelPaths { get; set; } = "";
    public string InputDirectory { get; set; } = "";
    public string OutputDirectory { get; set; } = "";
    public string TempDirectory { get; set; } = "";
    public List<string> ExtraArguments { get; set; } = [];
}

public sealed record NetworkSettings
{
    public Dictionary<string,string>? Mirrors { get; set; }
    public string ProxyAddress { get; set; } = "";
    public string PipIndexUrl { get; set; } = "https://pypi.org/simple";
    public string GitMirrorPrefix { get; set; } = "";
    public string HuggingFaceEndpoint { get; set; } = "";
}

public sealed record AppSettings
{
    public int SchemaVersion { get; set; } = 1;
    public List<EnvironmentProfile> Profiles { get; set; } = [];
    public string? ActiveProfileId { get; set; }
    public string Theme { get; set; } = LauncherTheme.Default;
    public string Complexity { get; set; } = "专业";
    public string BrowserPath { get; set; } = "";
    public bool AutoOpenBrowser { get; set; } = true;
    public string LaunchDestination { get; set; } = "canvas";
    public bool AutoUpdatePlugins { get; set; } = true;
    public NetworkSettings Network { get; set; } = new();
    public AiSettings Ai { get; set; } = new();
    [JsonPropertyName("LocalAi")]
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)]
    public JsonElement LegacyLocalAiConfig { get; init; }
    public Dictionary<string,EnvironmentProfile> PreviousComponents { get; set; } = [];
    public Dictionary<string,string> DependencyAuditStamps { get; set; } = [];
}

public sealed record AiProviderConfig
{
    public string Id { get; init; } = Guid.NewGuid().ToString("N");
    public string Name { get; set; } = "新配置";
    public string ApiBase { get; set; } = "";
    public string Model { get; set; } = "";
    public string ApiKey { get; set; } = "";
    public int Timeout { get; set; } = 30;
    public int MaxTokens { get; set; } = 2048;
    public double Temperature { get; set; } = 0.7;
    public string SystemPrompt { get; set; } = "";
    public bool Enabled { get; set; } = true;
}

public sealed record AiSettings
{
    public List<AiProviderConfig> Configs { get; set; } = [];
    public string? DefaultId { get; set; }
}

public sealed record AiChatMessage(string Role,string Content);

public sealed record CommandSpec(string FileName, IReadOnlyList<string> Arguments, string? WorkingDirectory = null,
    IReadOnlyDictionary<string, string?>? Environment = null)
{
    public Action<DownloadProgress>? OnDownloadProgress { get; init; }
    public TimeSpan? Timeout { get; init; }
}
public sealed record CommandResult(int ExitCode, string StandardOutput, string StandardError)
{
    public bool TimedOut { get; init; }
    public bool Success => ExitCode == 0 && !TimedOut;
    public void EnsureSuccess() { if (!Success) throw new InvalidOperationException($"命令失败 ({ExitCode})：{StandardError}\n{StandardOutput}"); }
}
public interface IProcessRunner
{
    Task<CommandResult> RunAsync(CommandSpec command, Action<string>? onOutput = null, CancellationToken cancellationToken = default);
}
public sealed record DiagnosticItem(string Name, bool Passed, string Detail);
public sealed record GitRevision(string Hash, string Subject, string Date, string Refs);
public sealed record GitReference(string Name,string CommitHash,string Subject,string Date,string Kind,bool IsCurrent)
{ public DateTimeOffset? PublishedAt { get; init; } public bool IsRemote { get; init; } public string ShortHash=>CommitHash.Length<=7?CommitHash:CommitHash[..7]; public string CurrentLabel=>IsCurrent?"✓":""; }
public sealed record GitState(string Branch, string Head, bool IsDirty, string Remote, IReadOnlyList<string> Changes);
public sealed record PythonPackage(string Name, string Version);
public sealed record PluginInfo(string Name, string Path, bool Enabled, bool IsGit, string Remote)
{
    public string DisplayName => Name.EndsWith(".disabled", StringComparison.OrdinalIgnoreCase) ? Name[..^9] : Name;
    public string DisplayRemote => !IsGit ? "非 Git 安装" : string.IsNullOrWhiteSpace(Remote) ? "未配置" : Remote;
    public string UpdatedAt { get; init; } = "未知";
}
public sealed record PluginUpdateCandidate(string Name,string Head,string Branch,string TargetCommit);
public sealed record DownloadProgress(long Received, long? Total)
{
    public double? Percent => Total is > 0 ? 100d * Received / Total : null;
    public string? ResourceId { get; init; }
}
public sealed record DependencyInstallProgress(string Dependency,string Detail,string Message,double? Percent,
    double? BytesPerSecond=null,double? RemainingSeconds=null);
public enum LaunchState { Stopped, Starting, Running, Stopping, Failed }
public sealed record LaunchStatus(LaunchState State, string Message, int? ProcessId = null, Uri? Address = null)
{
    public int? ExitCode { get; init; }
    public string? ErrorCode { get; init; }
    public string? ErrorMessage { get; init; }
}
