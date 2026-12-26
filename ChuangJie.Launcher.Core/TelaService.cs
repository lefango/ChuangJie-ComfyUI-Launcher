using System.Net;
using System.Text;
using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed class TelaService
{
    private readonly HttpClient http;
    private readonly Uri endpoint;

    public TelaService(HttpClient? client = null, Uri? endpoint = null)
    {
        http = client ?? new HttpClient { Timeout = TimeSpan.FromMinutes(10) };
        this.endpoint = NormalizeEndpoint(endpoint ?? http.BaseAddress ?? new Uri("http://127.0.0.1:8765/"));
    }

    public async Task<TelaServerStatus> CheckStatusAsync(CancellationToken ct = default)
    {
        var health = await GetOptionalAsync("health", ct);
        var ready = await GetOptionalAsync("readyz", ct);
        var readyBody = ready?.Body ?? "";
        var version = ExtractVersion(health?.Body);
        return new(health?.Success == true && version != null, ready?.Success == true && version != null, readyBody.Trim(), version);
    }

    public async Task<IReadOnlyList<TelaModelInfo>> GetModelsAsync(CancellationToken ct = default)
    {
        using var response = await http.GetAsync(Address("v1/models"), ct);
        await EnsureSuccess(response, "读取 Tela 模型失败", ct);
        using var document = JsonDocument.Parse(await response.Content.ReadAsStreamAsync(ct));
        var values = document.RootElement.ValueKind == JsonValueKind.Object && document.RootElement.TryGetProperty("data", out var data) && data.ValueKind == JsonValueKind.Array
            ? data.EnumerateArray()
            : document.RootElement.ValueKind == JsonValueKind.Array ? document.RootElement.EnumerateArray() : [];
        var result = new List<TelaModelInfo>();
        foreach (var value in values)
        {
            var id = StringProperty(value, "id");
            if (string.IsNullOrWhiteSpace(id)) continue;
            var capabilities = value.TryGetProperty("capabilities", out var caps) && caps.ValueKind == JsonValueKind.Object
                ? caps.EnumerateObject().Where(item => item.Value.ValueKind == JsonValueKind.True).Select(item => item.Name).ToArray()
                : [];
            result.Add(new(id, StringProperty(value, "name") ?? id, StringProperty(value, "family") ?? "", capabilities,
                value.TryGetProperty("upscaler", out var upscaler) && upscaler.ValueKind == JsonValueKind.True));
        }
        return result;
    }

    public async Task<TelaJobState> SubmitVideoAsync(TelaRenderRequest request, CancellationToken ct = default)
    {
        TelaRequestPolicy.Validate(request);
        // Tela requires Content-Length for JSON requests.
        using var body = new StringContent(JsonSerializer.Serialize(BuildVideoPayload(request), TelaJson.DefaultOptions), Encoding.UTF8, "application/json");
        using var response = await http.PostAsync(Address("v1/videos"), body, ct);
        await EnsureSuccess(response, "Tela 视频任务提交失败", ct);
        using var document = JsonDocument.Parse(await response.Content.ReadAsStreamAsync(ct));
        // The asynchronous 202 response is allowed to contain only the newly allocated ID.
        // Poll responses are validated more strictly because progress drives the UI.
        var job = ParseJob(document.RootElement);
        if (string.IsNullOrWhiteSpace(job.Id)) throw new InvalidDataException("Tela 未返回视频任务 ID。");
        return job;
    }

    public async Task<TelaJobState> GetJobAsync(string id, CancellationToken ct = default)
    {
        var jobId = RequireJobId(id);
        using var response = await http.GetAsync(Address($"v1/videos/{Uri.EscapeDataString(jobId)}"), ct);
        await EnsureSuccess(response, "读取 Tela 视频任务失败", ct);
        using var document = JsonDocument.Parse(await response.Content.ReadAsStreamAsync(ct));
        return ParseJob(document.RootElement, jobId, requireProgress: true);
    }

    public async Task<byte[]?> DownloadPreviewAsync(string id, CancellationToken ct = default)
    {
        var jobId = RequireJobId(id);
        using var response = await http.GetAsync(Address($"v1/videos/{Uri.EscapeDataString(jobId)}/preview"), ct);
        if (response.StatusCode == HttpStatusCode.NotFound) return null;
        await EnsureSuccess(response, "读取 Tela 视频预览失败", ct);
        return await response.Content.ReadAsByteArrayAsync(ct);
    }

    public async Task DownloadVideoAsync(string id, Stream destination, CancellationToken ct = default)
    {
        var jobId = RequireJobId(id);
        using var response = await http.GetAsync(Address($"v1/videos/{Uri.EscapeDataString(jobId)}/content"), HttpCompletionOption.ResponseHeadersRead, ct);
        await EnsureSuccess(response, "读取 Tela 视频输出失败", ct);
        if (response.Content.Headers.ContentType?.MediaType != "video/mp4") throw new InvalidDataException("Tela 输出不是 MP4 视频。");
        await response.Content.CopyToAsync(destination, ct);
    }

    public async Task CancelJobAsync(string id, CancellationToken ct = default)
    {
        var jobId = RequireJobId(id);
        using var response = await http.DeleteAsync(Address($"v1/videos/{Uri.EscapeDataString(jobId)}"), ct);
        if (response.StatusCode == HttpStatusCode.NotFound) return;
        await EnsureSuccess(response, "取消 Tela 视频任务失败", ct);
    }

    public static Dictionary<string, object?> BuildVideoPayload(TelaRenderRequest request)
    {
        TelaRequestPolicy.Validate(request);
        var references = request.References.Select(x => x.Path).ToList();
        if (request.AudioMode == "path" && !references.Contains(request.AudioPath!, StringComparer.OrdinalIgnoreCase))
            references.Add(request.AudioPath!);
        var size = TelaRequestPolicy.Size(request);
        var baseSize = size;
        string[] options = [];
        var steps = request.StageOneSteps;
        if (request.StageTwoSteps is int second)
        {
            baseSize = $"{request.Width!.Value / 64 * 32}x{request.Height!.Value / 64 * 32}";
            steps = checked(request.StageOneSteps!.Value + second);
            options = [$"latent-upscaler={request.LatentUpscaler}:{request.StageOneSteps}+{second}:size={size}"];
        }
        var payload = new Dictionary<string, object?>(StringComparer.Ordinal)
        {
            ["prompt"] = request.Prompt,
            ["refs"] = references.ToArray(),
            ["model"] = request.Model,
            ["sampler"] = request.Sampler,
            ["audio"] = request.AudioMode == "path" ? "forced" : request.AudioMode,
            ["seconds"] = request.Seconds,
            ["frames"] = request.Frames,
            ["size"] = baseSize,
            ["steps"] = steps,
            ["seed"] = request.Seed,
            ["first_frame"] = request.FirstFrame?.Path,
            ["last_frame"] = request.LastFrame?.Path,
            ["preview"] = "auto",
            ["pix_fmt"] = "yuv420p",
            ["options"] = options,
        };
        return payload.Where(pair => pair.Value != null).ToDictionary(pair => pair.Key, pair => pair.Value, StringComparer.Ordinal);
    }

    private async Task<(bool Success, string Body)?> GetOptionalAsync(string path, CancellationToken ct)
    {
        try
        {
            using var response = await http.GetAsync(Address(path), ct);
            var body = await response.Content.ReadAsStringAsync(ct);
            return (response.IsSuccessStatusCode, body);
        }
        catch (HttpRequestException) { return null; }
        catch (TaskCanceledException) when (!ct.IsCancellationRequested) { return null; }
    }

    private static async Task EnsureSuccess(HttpResponseMessage response, string message, CancellationToken ct)
    {
        if (response.IsSuccessStatusCode) return;
        var detail = await response.Content.ReadAsStringAsync(ct);
        throw new HttpRequestException($"{message}（HTTP {(int)response.StatusCode}）：{ErrorMessage(detail)}", null, response.StatusCode);
    }

    private TelaJobState ParseJob(JsonElement value, string? fallbackId = null, bool requireProgress = false)
    {
        var id = StringProperty(value, "id") ?? fallbackId ?? "";
        if (string.IsNullOrWhiteSpace(id)) throw new InvalidDataException("Tela 响应缺少视频任务 ID。");
        RequireJobId(id);
        if (fallbackId != null && id != fallbackId) throw new InvalidDataException("Tela 返回了另一项视频任务。");
        var progress = NumberProperty(value, "progress");
        if (requireProgress && progress is null) throw new InvalidDataException("Tela 响应缺少视频任务进度。");
        if (progress is < 0 or > 100) throw new InvalidDataException("Tela 视频任务进度超出 0 到 100。");
        var status = StringProperty(value, "status")?.ToLowerInvariant() switch
        {
            "queued" or "pending" => TelaJobStatus.Queued,
            "in_progress" or "processing" or "running" => TelaJobStatus.InProgress,
            "completed" or "succeeded" or "success" => TelaJobStatus.Completed,
            "failed" or "error" => TelaJobStatus.Failed,
            "cancelled" or "canceled" => TelaJobStatus.Cancelled,
            _ when !requireProgress => TelaJobStatus.Queued,
            _ => throw new InvalidDataException("Tela 返回了未知的视频任务状态。"),
        };
        var error = value.TryGetProperty("error", out var errorNode) && errorNode.ValueKind != JsonValueKind.Null
            ? ErrorMessage(errorNode.GetRawText()) : null;
        return new()
        {
            Id = id,
            Status = status,
            Progress = progress ?? 0,
            PreviewAvailable = BoolProperty(value, "preview_available"),
            PreviewSequence = value.TryGetProperty("preview_seq", out var sequence) && sequence.ValueKind == JsonValueKind.Number && sequence.TryGetInt32(out var seq) ? seq : null,
            Prompt = StringProperty(value, "prompt") ?? "",
            ElapsedSeconds = NumberProperty(value, "elapsed_s") ?? NumberProperty(value, "elapsed_seconds"),
            Error = error,
            PreviewUrl = string.IsNullOrWhiteSpace(id) ? null : new Uri(endpoint, $"v1/videos/{Uri.EscapeDataString(id)}/preview").ToString(),
            ContentUrl = string.IsNullOrWhiteSpace(id) ? null : new Uri(endpoint, $"v1/videos/{Uri.EscapeDataString(id)}/content").ToString(),
        };
    }

    private Uri Address(string path) => new(endpoint, path);

    private static string ErrorMessage(string body)
    {
        try
        {
            using var document = JsonDocument.Parse(body);
            var value = document.RootElement;
            if (value.ValueKind == JsonValueKind.String) return value.GetString() ?? "";
            if (value.ValueKind == JsonValueKind.Object)
            {
                if (value.TryGetProperty("error", out var error) && error.ValueKind == JsonValueKind.Object) value = error;
                return StringProperty(value, "message") ?? body.Trim();
            }
        }
        catch (JsonException) { }
        return body.Trim();
    }

    private static string RequireJobId(string id)
    {
        if (string.IsNullOrWhiteSpace(id) || id.Length > 160 || id.Any(c => !char.IsAsciiLetterOrDigit(c) && c is not ('_' or '-')))
            throw new ArgumentException("Tela 任务 ID 无效。", nameof(id));
        return id;
    }

    private static Uri NormalizeEndpoint(Uri value)
    {
        if (!value.IsAbsoluteUri || value.Scheme is not ("http" or "https")) throw new ArgumentException("Tela 服务地址必须是 HTTP 或 HTTPS。", nameof(value));
        return value.AbsoluteUri.EndsWith('/') ? value : new Uri(value.AbsoluteUri + "/");
    }

    private static string? StringProperty(JsonElement value, string name)
        => value.ValueKind == JsonValueKind.Object && value.TryGetProperty(name, out var property) && property.ValueKind == JsonValueKind.String ? property.GetString() : null;

    private static double? NumberProperty(JsonElement value, string name)
        => value.TryGetProperty(name, out var property) && property.ValueKind == JsonValueKind.Number && property.TryGetDouble(out var result) ? result : null;

    private static bool BoolProperty(JsonElement value, string name)
        => value.TryGetProperty(name, out var property) && property.ValueKind == JsonValueKind.True;

    private static string? ExtractVersion(string? body)
    {
        if (string.IsNullOrWhiteSpace(body)) return null;
        try
        {
            using var document = JsonDocument.Parse(body);
            return StringProperty(document.RootElement, "version");
        }
        catch (JsonException) { return null; }
    }
}
