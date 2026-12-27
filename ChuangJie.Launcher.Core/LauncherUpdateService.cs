using System.Globalization;
using System.Net;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ChuangJie.Launcher.Core;

public sealed record LauncherUpdate(Version Version, string FileName, Uri DownloadUrl, long Size, string Sha256, string ReleaseNotes);

public sealed class LauncherUpdateService(HttpClient http,NetworkSettings? network=null)
{
    public static bool CanApplyAutomatically(LaunchState state,bool hasActiveTask)
        =>!hasActiveTask&&state is LaunchState.Stopped or LaunchState.Failed;
    public const string Repository = "lefango/comfyui";
    public const string LegacyRepository = "lefango/ChuangJie-ComfyUI-Launcher";
    public const string LauncherTagPrefix = "launcher-v";
    private const string LauncherReleaseTitlePrefix = "创界 ComfyUI 启动器 ";
    private const string ReleaseMetadataMarker = "CHUANGJIE_UPDATE_V1";
    private const string ReleaseBodySelector = "data-test-selector=\"body-content\"";
    private const int MaxReleasePageBytes = 2 * 1024 * 1024;

    public async Task<LauncherUpdate?> CheckAsync(Version current, CancellationToken ct = default)
    {
        ct.ThrowIfCancellationRequested();
        try { return await CheckNamespacedReleasesAsync(current, ct); }
        catch (RateLimitException) { return await CheckNamespacedSearchPageAsync(current, ct); }
    }

    // Used by the 0.8.8 -> 0.8.9 transition validation. The old installed
    // client remains compiled against this legacy repository and /latest path.
    public async Task<LauncherUpdate?> CheckLegacyAsync(Version current, CancellationToken ct = default)
    {
        ct.ThrowIfCancellationRequested();
        using var request = CreateApiRequest($"https://api.github.com/repos/{LegacyRepository}/releases/latest", current);
        using var response = await SendAsync(request, ct);
        if (response.StatusCode == HttpStatusCode.NotFound) return null;
        var content = await response.Content.ReadAsStringAsync(ct);
        if (IsRateLimited(response, content)) return await CheckLegacyReleasePageAsync(current, ct);
        response.EnsureSuccessStatusCode();
        return ParseApiRelease(content, current, LegacyRepository);
    }

    private async Task<LauncherUpdate?> CheckNamespacedReleasesAsync(Version current, CancellationToken ct)
    {
        LauncherUpdate? best = null;
        for (var page = 1; page <= 10; page++)
        {
            using var request = CreateApiRequest(
                $"https://api.github.com/repos/{Repository}/releases?per_page=100&page={page}", current);
            using var response = await SendAsync(request, ct);
            if (response.StatusCode == HttpStatusCode.NotFound) return best;
            var content = await response.Content.ReadAsStringAsync(ct);
            if (IsRateLimited(response, content)) throw new RateLimitException();
            response.EnsureSuccessStatusCode();
            using var json = JsonDocument.Parse(content);
            if (json.RootElement.ValueKind != JsonValueKind.Array)
                throw new InvalidDataException("启动器 Release 列表格式无效");
            var releases = json.RootElement.EnumerateArray().ToArray();
            if (releases.Length == 0) return best;
            foreach (var release in releases)
            {
                var candidate = ParseNamespacedRelease(release, current);
                if (candidate is not null && (best is null || candidate.Version > best.Version)) best = candidate;
            }
            if (releases.Length < 100) return best;
        }
        return best;
    }

    private async Task<LauncherUpdate?> CheckNamespacedSearchPageAsync(Version current, CancellationToken ct)
    {
        var query = Uri.EscapeDataString(LauncherTagPrefix.TrimEnd('-'));
        using var request = new HttpRequestMessage(HttpMethod.Get,
            $"https://github.com/{Repository}/releases?q={query}");
        request.Headers.UserAgent.ParseAdd("ChuangJie-ComfyUI-Launcher/" + current.ToString(3));
        request.Headers.Accept.ParseAdd("text/html,application/xhtml+xml");
        request.Headers.CacheControl = new System.Net.Http.Headers.CacheControlHeaderValue { NoCache = true };
        using var response = await SendAsync(request, ct);
        response.EnsureSuccessStatusCode();
        if (response.Content.Headers.ContentType?.MediaType != "text/html")
            throw new InvalidDataException("备用更新源不是 GitHub Release 搜索页面");
        if (response.Content.Headers.ContentLength is > MaxReleasePageBytes)
            throw new InvalidDataException("备用更新页面超过允许大小");
        var html = await response.Content.ReadAsStringAsync(ct);
        if (html.Length > MaxReleasePageBytes) throw new InvalidDataException("备用更新页面超过允许大小");

        var decoded = WebUtility.HtmlDecode(html);
        LauncherUpdate? best = null;
        var blocks = Regex.Matches(html,
            "(?is)<div\\b(?=[^>]*\\b" + ReleaseBodySelector + ")[^>]*>(?<body>.*?)</div\\s*>");
        var sources = blocks.Count == 0 ? [html] : blocks.Select(m => m.Groups["body"].Value).ToArray();
        foreach (var source in sources)
        {
            var metadata = Regex.Match(WebUtility.HtmlDecode(source),
                ReleaseMetadataMarker + @"\|(?<version>(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*))\|(?<asset>[^|<>\s]+)\|(?<size>[1-9]\d*)\|(?<sha256>[0-9a-fA-F]{64})(?![0-9a-fA-F])",
                RegexOptions.CultureInvariant);
            if (!metadata.Success) continue;
            if (!TryParseVersion("v" + metadata.Groups["version"].Value, out var version)) continue;
            var tag = LauncherTagPrefix + version.ToString(3);
            if (!decoded.Contains($"/{Repository}/releases/tag/{tag}", StringComparison.Ordinal)) continue;
            var title = LauncherReleaseTitlePrefix + version.ToString(3);
            if (!decoded.Contains(title, StringComparison.Ordinal)) continue;
            if (!long.TryParse(metadata.Groups["size"].Value, NumberStyles.None,
                    CultureInfo.InvariantCulture, out var size))
                throw new InvalidDataException("备用安装包大小无效");
            var candidate = CreateUpdate(current, version, metadata.Groups["asset"].Value, size,
                metadata.Groups["sha256"].Value, ReadableNotes(Regex.Replace(source,
                    "(?is)<details\\b.*?</details>", "")), Repository, tag);
            if (candidate is not null && (best is null || candidate.Version > best.Version)) best = candidate;
        }
        return best;
    }

    private async Task<LauncherUpdate?> CheckLegacyReleasePageAsync(Version current, CancellationToken ct)
    {
        using var request = new HttpRequestMessage(HttpMethod.Get,
            $"https://github.com/{LegacyRepository}/releases/latest");
        request.Headers.UserAgent.ParseAdd("ChuangJie-ComfyUI-Launcher/" + current.ToString(3));
        request.Headers.Accept.ParseAdd("text/html,application/xhtml+xml");
        request.Headers.CacheControl = new System.Net.Http.Headers.CacheControlHeaderValue { NoCache = true };
        using var response = await SendAsync(request, ct);
        response.EnsureSuccessStatusCode();
        if (response.Content.Headers.ContentType?.MediaType != "text/html")
            throw new InvalidDataException("备用更新源不是 GitHub Release 页面");
        var html = await response.Content.ReadAsStringAsync(ct);
        if (html.Length > MaxReleasePageBytes) throw new InvalidDataException("备用更新页面超过允许大小");
        var matches = Regex.Matches(html,
            "(?is)<div\\b(?=[^>]*\\b" + ReleaseBodySelector + ")[^>]*>(?<body>.*?)</div\\s*>");
        if (matches.Count != 1) throw new InvalidDataException("备用更新页面缺少唯一 Release 说明区");
        var body = WebUtility.HtmlDecode(matches[0].Groups["body"].Value);
        var metadata = Regex.Match(body,
            ReleaseMetadataMarker + @"\|(?<version>(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*))\|(?<asset>[^|<>\s]+)\|(?<size>[1-9]\d*)\|(?<sha256>[0-9a-fA-F]{64})(?![0-9a-fA-F])",
            RegexOptions.CultureInvariant);
        if (!metadata.Success) throw new InvalidDataException("备用更新说明缺少有效校验元数据");
        if (!TryParseVersion("v" + metadata.Groups["version"].Value, out var version))
            throw new InvalidDataException("备用更新版本号无效");
        if (!long.TryParse(metadata.Groups["size"].Value, NumberStyles.None,
                CultureInfo.InvariantCulture, out var size))
            throw new InvalidDataException("备用安装包大小无效");
        var pageUri = response.RequestMessage?.RequestUri;
        if (pageUri is null || pageUri.Scheme != Uri.UriSchemeHttps ||
            !pageUri.Host.Equals("github.com", StringComparison.OrdinalIgnoreCase) ||
            pageUri.AbsolutePath != $"/{LegacyRepository}/releases/tag/v{version}")
            throw new InvalidDataException("备用更新页面与校验版本不匹配");
        var notes = ReadableNotes(Regex.Replace(body, "(?is)<details\\b.*?</details>", ""));
        return CreateUpdate(current, version, metadata.Groups["asset"].Value, size,
            metadata.Groups["sha256"].Value, notes, LegacyRepository, "v" + version);
    }

    private static bool IsRateLimited(HttpResponseMessage response, string content)
    {
        if (response.StatusCode == HttpStatusCode.TooManyRequests) return true;
        if (response.StatusCode != HttpStatusCode.Forbidden) return false;
        if (response.Headers.RetryAfter is not null) return true;
        if (response.Headers.TryGetValues("X-RateLimit-Remaining", out var remaining) && remaining.Any(v => v.Trim() == "0"))
            return true;
        return content.Contains("rate limit", StringComparison.OrdinalIgnoreCase)
            || content.Contains("abuse detection", StringComparison.OrdinalIgnoreCase);
    }

    private HttpRequestMessage CreateApiRequest(string url, Version current)
    {
        var request = new HttpRequestMessage(HttpMethod.Get, url);
        request.Headers.UserAgent.ParseAdd("ChuangJie-ComfyUI-Launcher/" + current.ToString(3));
        request.Headers.Accept.ParseAdd("application/vnd.github+json");
        request.Headers.Add("X-GitHub-Api-Version", "2022-11-28");
        return request;
    }

    private async Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken ct)
        => await HttpRecovery.SendAsync(http, () =>
        {
            var retry = new HttpRequestMessage(request.Method, request.RequestUri);
            foreach (var header in request.Headers)
                retry.Headers.TryAddWithoutValidation(header.Key, header.Value);
            return retry;
        }, ct);

    private static LauncherUpdate? ParseApiRelease(string content, Version current, string repository)
    {
        using var json = JsonDocument.Parse(content);
        var root = json.RootElement;
        if (root.GetProperty("draft").GetBoolean() || root.GetProperty("prerelease").GetBoolean())
            throw new InvalidDataException("更新源不是正式发布版本");
        var tag = root.GetProperty("tag_name").GetString() ?? "";
        if (!TryParseVersion(tag, out var version)) throw new InvalidDataException("更新版本号无效");
        if (version <= current) return null;
        var name = $"ChuangJie-ComfyUI-Launcher-{version}-win-x64-Setup.exe";
        var assets = root.GetProperty("assets").EnumerateArray().Where(a => a.GetProperty("name").GetString() == name).ToArray();
        if (assets.Length != 1) throw new InvalidDataException("新版缺少唯一的完整 EXE 安装包");
        var asset = assets[0];
        var digest = asset.TryGetProperty("digest", out var d) ? d.GetString() ?? "" : "";
        if (!digest.StartsWith("sha256:", StringComparison.Ordinal) || digest.Length != 71 || !digest[7..].All(Uri.IsHexDigit))
            throw new InvalidDataException("新版安装包缺少有效 SHA-256 校验值");
        var expectedUrl = $"https://github.com/{repository}/releases/download/{tag}/{name}";
        if (asset.GetProperty("browser_download_url").GetString() != expectedUrl || asset.GetProperty("state").GetString() != "uploaded")
            throw new InvalidDataException("新版安装包地址或上传状态无效");
        var size = asset.GetProperty("size").GetInt64();
        var notes=ReadableNotes(root.TryGetProperty("body",out var body)?body.GetString()??"":"");
        return CreateUpdate(current, version, name, size, digest[7..], notes, repository, tag);
    }

    private static LauncherUpdate? ParseNamespacedRelease(JsonElement root, Version current)
    {
        var tag = root.GetProperty("tag_name").GetString() ?? "";
        if (!tag.StartsWith(LauncherTagPrefix, StringComparison.Ordinal) ||
            root.GetProperty("draft").GetBoolean() || root.GetProperty("prerelease").GetBoolean())
            return null;
        if (!TryParseVersion(tag[LauncherTagPrefix.Length..], out var version)) return null;
        var title = root.TryGetProperty("name", out var nameElement) ? nameElement.GetString() ?? "" : "";
        if (title != LauncherReleaseTitlePrefix + version.ToString(3)) return null;
        var name = $"ChuangJie-ComfyUI-Launcher-{version}-win-x64-Setup.exe";
        var assets = root.GetProperty("assets").EnumerateArray()
            .Where(a => a.GetProperty("name").GetString() == name).ToArray();
        if (assets.Length != 1) throw new InvalidDataException("新版缺少唯一的完整 EXE 安装包");
        var asset = assets[0];
        var digest = asset.TryGetProperty("digest", out var d) ? d.GetString() ?? "" : "";
        var url = asset.GetProperty("browser_download_url").GetString() ?? "";
        var expectedUrl = $"https://github.com/{Repository}/releases/download/{tag}/{name}";
        if (!digest.StartsWith("sha256:", StringComparison.Ordinal) || digest.Length != 71 || !digest[7..].All(Uri.IsHexDigit))
            throw new InvalidDataException("新版安装包缺少有效 SHA-256 校验值");
        if (url != expectedUrl || asset.GetProperty("state").GetString() != "uploaded")
            throw new InvalidDataException("新版安装包地址或上传状态无效");
        var notes = ReadableNotes(root.TryGetProperty("body", out var body) ? body.GetString() ?? "" : "");
        return CreateUpdate(current, version, name, asset.GetProperty("size").GetInt64(), digest[7..], notes, Repository, tag);
    }

    private static bool TryParseVersion(string tag, out Version version)
    {
        var value = tag.StartsWith('v') ? tag[1..] : tag;
        if (Version.TryParse(value, out var parsed) && parsed.Build >= 0 && parsed.Revision < 0)
        {
            version = parsed;
            return true;
        }
        version = new Version(0, 0);
        return false;
    }

    private static string ReadableNotes(string body)
    {
        body=Regex.Replace(body,"(?is)<details\\b.*?</details>","");
        body=Regex.Replace(body,"(?is)<h([1-6])\\b[^>]*>",m=>new string('#',int.Parse(m.Groups[1].Value))+" ");
        body=Regex.Replace(body,"(?is)<br\\s*/?>|</p>|</h[1-6]>","\n");
        body=Regex.Replace(body,"(?is)<[^>]+>","");
        return WebUtility.HtmlDecode(body).Trim();
    }

    private static LauncherUpdate? CreateUpdate(Version current, Version version, string name, long size, string sha256, string notes, string repository, string tag)
    {
        var expectedName = $"ChuangJie-ComfyUI-Launcher-{version}-win-x64-Setup.exe";
        if (name != expectedName) throw new InvalidDataException("新版安装包名称无效");
        if (size <= 0) throw new InvalidDataException("新版安装包大小无效");
        if (sha256.Length != 64 || !sha256.All(Uri.IsHexDigit)) throw new InvalidDataException("新版安装包缺少有效 SHA-256 校验值");
        var normalized=notes.Replace("\r\n","\n",StringComparison.Ordinal).Trim();
        var title=Regex.IsMatch(normalized,$"^(?:#\\s*)?{Regex.Escape(LauncherReleaseTitlePrefix)}{Regex.Escape(version.ToString(3))}(?:\\s|$)",RegexOptions.CultureInvariant);
        bool HasSection(string heading)
        {
            var match=Regex.Match(normalized,$"(?m)^## {Regex.Escape(heading)}\\s*$\\s*(?<content>.*?)(?=^## |\\z)",RegexOptions.Singleline|RegexOptions.CultureInvariant);
            return match.Success&&!string.IsNullOrWhiteSpace(match.Groups["content"].Value);
        }
        if(!title||!HasSection("软件用途")||!HasSection("本次更新"))throw new InvalidDataException("新版 Release 说明缺少匹配版本、软件用途或更新内容");
        if (version <= current) return null;
        var expectedUrl = $"https://github.com/{repository}/releases/download/{tag}/{expectedName}";
        return new(version, expectedName, new Uri(expectedUrl), size, sha256, normalized);
    }

    public async Task<string> DownloadAsync(LauncherUpdate update, string directory, IProgress<DownloadProgress>? progress = null, CancellationToken ct = default)
    {
        // Use a unique cache directory so failed verification cannot replace a prior verified installer.
        Directory.CreateDirectory(directory);
        var destination = Path.Combine(directory, update.FileName);
        await new DownloadService(http,network:network,channel:"launcher").DownloadAsync(update.DownloadUrl, destination, progress, update.Sha256, ct);
        try
        {
            await VerifyAsync(update, destination, ct);
            return destination;
        }
        catch { File.Delete(destination); throw; }
    }

    public static async Task VerifyAsync(LauncherUpdate update, string path, CancellationToken ct = default)
    {
        await using var stream = File.OpenRead(path);
        if (stream.Length != update.Size || stream.ReadByte() != 'M' || stream.ReadByte() != 'Z')
            throw new InvalidDataException("新版安装包大小或 EXE 格式不匹配");
        stream.Position = 0;
        var hash = Convert.ToHexString(await SHA256.HashDataAsync(stream, ct));
        if (!hash.Equals(update.Sha256, StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("新版安装包 SHA-256 校验失败");
    }

    private sealed class RateLimitException : Exception;
}
