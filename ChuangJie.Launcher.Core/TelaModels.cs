using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public enum TelaAssetKind
{
    Image,
    Video,
    Audio,
}

public enum TelaAssetRole
{
    Reference,
    FirstFrame,
    LastFrame,
}

public enum TelaJobStatus
{
    Queued,
    InProgress,
    Completed,
    Failed,
    Cancelled,
    Unknown,
}

public sealed record TelaAssetReference
{
    public string Id { get; init; } = "";
    public string Name { get; init; } = "";
    public TelaAssetKind Kind { get; init; }
    public TelaAssetRole Role { get; init; } = TelaAssetRole.Reference;
    public string Path { get; init; } = "";
}

public sealed record TelaRenderRequest
{
    public string Mode { get; init; } = "full-reference";
    public string Prompt { get; init; } = "";
    public IReadOnlyList<TelaAssetReference> References { get; init; } = [];
    public TelaAssetReference? FirstFrame { get; init; }
    public TelaAssetReference? LastFrame { get; init; }
    public string? Model { get; init; }
    public string? Sampler { get; init; }
    public string AudioMode { get; init; } = "generate";
    public string? AudioPath { get; init; }
    public double? Seconds { get; init; }
    public int? Frames { get; init; }
    public int? Width { get; init; }
    public int? Height { get; init; }
    public int? Seed { get; init; }
    public int? StageOneSteps { get; init; }
    public int? StageTwoSteps { get; init; }
    public string? LatentUpscaler { get; init; }
}

public sealed record TelaServerStatus(bool Healthy, bool Ready, string Detail, string? Version = null);

public sealed record TelaModelInfo(string Id, string Name, string Family, IReadOnlyList<string> Capabilities, bool IsUpscaler);

public sealed record TelaJobState
{
    public string Id { get; init; } = "";
    public TelaJobStatus Status { get; init; } = TelaJobStatus.Unknown;
    public double Progress { get; init; }
    public bool PreviewAvailable { get; init; }
    public int? PreviewSequence { get; init; }
    public string Prompt { get; init; } = "";
    public double? ElapsedSeconds { get; init; }
    public string? Error { get; init; }
    public string? PreviewUrl { get; init; }
    public string? ContentUrl { get; init; }
}

public sealed record TelaReleaseAsset
{
    public string Version { get; init; } = "";
    public string Variant { get; init; } = "";
    public Uri DownloadUrl { get; init; } = new("https://github.com/sfumato-ai/tela/releases");
    public string Sha256 { get; init; } = "";
    public long? Size { get; init; }
    public string? ReleasePage { get; init; }
}

public sealed record TelaManagedVersion
{
    public string Version { get; init; } = "";
    public string Variant { get; init; } = "";
    public string Directory { get; init; } = "";
    public string Executable { get; init; } = "";
    public string Sha256 { get; init; } = "";
    public DateTimeOffset InstalledAt { get; init; }
}

public sealed record TelaUpdateProgress(string Stage, string Message, double? Percent = null);

public static class TelaRequestPolicy
{
    public static void Validate(TelaRenderRequest request)
    {
        ArgumentNullException.ThrowIfNull(request);
        if (string.IsNullOrWhiteSpace(request.Prompt)) throw new ArgumentException("Tela 提示词不能为空。", nameof(request));
        if (request.Prompt.Length > 20_000) throw new ArgumentException("Tela 提示词最多 20,000 字符。", nameof(request));
        if (request.Mode is not ("full-reference" or "text-to-video" or "first-last-frame"))
            throw new ArgumentException("Tela 视频模式无效。", nameof(request));
        if (request.AudioMode is not ("forced" or "generate" or "none" or "path"))
            throw new ArgumentException("Tela 音频模式无效。", nameof(request));
        if (request.AudioMode == "path" && string.IsNullOrWhiteSpace(request.AudioPath))
            throw new ArgumentException("音频路径模式必须提供参考音频。", nameof(request));
        if (!string.IsNullOrWhiteSpace(request.AudioPath) && !Path.IsPathFullyQualified(request.AudioPath))
            throw new ArgumentException("参考音频路径必须是绝对路径。", nameof(request));
        if (request.Seconds is <= 0 || request.Seconds > 3600) throw new ArgumentOutOfRangeException(nameof(request.Seconds));
        if (request.Frames is <= 0 || request.Frames > 100_000) throw new ArgumentOutOfRangeException(nameof(request.Frames));
        if (request.Seconds.HasValue && request.Frames.HasValue) throw new ArgumentException("时长和帧数只能选择一个。", nameof(request));
        if (request.Width is <= 0 || request.Height is <= 0) throw new ArgumentOutOfRangeException(nameof(request.Width));
        if (request.Width.HasValue != request.Height.HasValue) throw new ArgumentException("宽度和高度必须同时填写。", nameof(request));
        if (request.Width % 32 is > 0 || request.Height % 32 is > 0)
            throw new ArgumentException("Tela 分辨率的宽和高都需要是 32 的倍数。", nameof(request));
        if (request.StageOneSteps is <= 0 || request.StageTwoSteps is <= 0) throw new ArgumentOutOfRangeException(nameof(request.StageOneSteps));
        if (request.StageTwoSteps.HasValue && (!request.StageOneSteps.HasValue || !request.Width.HasValue ||
            request.Width < 64 || request.Height < 64 || string.IsNullOrWhiteSpace(request.LatentUpscaler)))
            throw new ArgumentException("二采需要设置一采步数和放大模型，宽和高至少 64。", nameof(request));
        ValidateModelId(request.Model);
        ValidateModelId(request.LatentUpscaler);
        if (request.Mode == "first-last-frame" && request.FirstFrame == null)
            throw new ArgumentException("首尾帧模式至少需要首帧。", nameof(request));
        ValidateAsset(request.FirstFrame, allowRole: TelaAssetRole.FirstFrame);
        ValidateAsset(request.LastFrame, allowRole: TelaAssetRole.LastFrame);
        foreach (var asset in request.References) ValidateAsset(asset, allowRole: TelaAssetRole.Reference);
        if (request.References.Count > 16) throw new ArgumentException("参考素材最多 16 个。", nameof(request));
    }

    private static void ValidateAsset(TelaAssetReference? asset, TelaAssetRole allowRole)
    {
        if (asset == null) return;
        if (string.IsNullOrWhiteSpace(asset.Id) || string.IsNullOrWhiteSpace(asset.Path))
            throw new ArgumentException("参考素材缺少稳定 ID 或路径。", nameof(asset));
        if (asset.Role != allowRole) throw new ArgumentException("参考素材角色与插槽不匹配。", nameof(asset));
        if (allowRole != TelaAssetRole.Reference && asset.Kind != TelaAssetKind.Image)
            throw new ArgumentException("首尾帧需要图片素材。", nameof(asset));
        if (!Path.IsPathFullyQualified(asset.Path)) throw new ArgumentException("参考素材路径必须是绝对路径。", nameof(asset));
    }

    public static string? Size(TelaRenderRequest request)
        => request.Width.HasValue && request.Height.HasValue ? $"{request.Width}x{request.Height}" : null;

    private static void ValidateModelId(string? id)
    {
        if (!string.IsNullOrEmpty(id) && (id is "." or ".." || id.IndexOfAny(['/', (char)92, ':']) >= 0 || id.Any(char.IsControl)))
            throw new ArgumentException("Tela 模型必须使用模型库中的文件名。", nameof(id));
    }
}

public static class TelaJson
{
    public static JsonSerializerOptions DefaultOptions { get; } = new(JsonSerializerDefaults.Web)
    {
        PropertyNamingPolicy = JsonNamingPolicy.SnakeCaseLower,
        DictionaryKeyPolicy = JsonNamingPolicy.SnakeCaseLower,
    };
}
