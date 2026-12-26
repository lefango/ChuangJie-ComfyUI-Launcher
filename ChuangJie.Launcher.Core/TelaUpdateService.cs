using System.IO.Compression;
using System.Net;
using System.Net.Http.Json;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Xml.Linq;

namespace ChuangJie.Launcher.Core;

public sealed class TelaUpdateService
{
    private const int DefaultReleaseLimit = 3;
    private const string Repository = "sfumato-ai/tela";
    private const string AtomEndpoint = "https://github.com/sfumato-ai/tela/releases.atom";
    private const string LatestEndpoint = "https://github.com/sfumato-ai/tela/releases/latest";
    private static readonly string[] SupportedVariants = ["cu128", "cu134"];
    private readonly string root;
    private readonly DownloadService downloads;
    private readonly IProcessRunner runner;
    private readonly HttpClient? metadataClient;

    public TelaUpdateService(string installationRoot, DownloadService? downloads = null, IProcessRunner? runner = null, HttpClient? metadataClient = null)
    {
        root = Path.GetFullPath(installationRoot);
        this.downloads = downloads ?? new DownloadService();
        this.runner = runner ?? new ProcessRunner();
        this.metadataClient = metadataClient;
    }

    public string ManagedRoot => Path.Combine(LauncherPaths.ToolsRoot(root), "tela");
    public string VersionsRoot => Path.Combine(ManagedRoot, "versions");
    public string CurrentMetadataPath => Path.Combine(ManagedRoot, "current.json");
    private static string ReceiptPath(string directory) => Path.Combine(directory, ".tela-receipt.json");

    public string VersionDirectory(string version, string variant)
    {
        ValidateToken(version, nameof(version));
        ValidateToken(variant, nameof(variant));
        return Path.Combine(VersionsRoot, $"{version}-{variant}");
    }

    public TelaManagedVersion? ReadCurrent()
    {
        if (!File.Exists(CurrentMetadataPath)) return null;
        try
        {
            var current = JsonSerializer.Deserialize<TelaManagedVersion>(File.ReadAllText(CurrentMetadataPath), TelaJson.DefaultOptions);
            if (current == null || !IsWithin(VersionsRoot, current.Directory) || !IsWithin(current.Directory, current.Executable)) return null;
            ValidateToken(current.Version, nameof(current.Version));
            ValidateToken(current.Variant, nameof(current.Variant));
            if (!Path.GetFullPath(current.Directory).Equals(Path.GetFullPath(VersionDirectory(current.Version, current.Variant)), StringComparison.OrdinalIgnoreCase)) return null;
            if (!File.Exists(current.Executable)) return null;
            EnsureNoReparsePath(current.Directory);
            EnsureNoReparsePath(current.Executable);
            if (!HasValidReceipt(current)) return null;
            return current;
        }
        catch (JsonException) { return null; }
        catch (IOException) { return null; }
        catch (ArgumentException) { return null; }
        catch (NotSupportedException) { return null; }
    }

    public IReadOnlyList<TelaManagedVersion> ListInstalled()
    {
        if (!Directory.Exists(VersionsRoot)) return [];
        EnsureNoReparsePath(VersionsRoot);
        var versions = new List<TelaManagedVersion>();
        foreach (var directory in Directory.EnumerateDirectories(VersionsRoot, "*", SearchOption.TopDirectoryOnly))
        {
            EnsureNoReparsePath(directory);
            var installed = ReadInstalledVersion(directory);
            if (installed is null) continue;
            if (!Path.GetFullPath(directory).Equals(Path.GetFullPath(VersionDirectory(installed.Version, installed.Variant)), StringComparison.OrdinalIgnoreCase)) continue;
            if (!HasValidReceipt(installed)) continue;
            versions.Add(installed);
        }
        return versions.OrderByDescending(version => version.InstalledAt).ThenBy(version => version.Version, StringComparer.OrdinalIgnoreCase).ToArray();
    }

    public static void ValidateReleaseAsset(TelaReleaseAsset asset)
    {
        ArgumentNullException.ThrowIfNull(asset);
        ValidateToken(asset.Version, nameof(asset.Version));
        ValidateToken(asset.Variant, nameof(asset.Variant));
        if (asset.Variant is not ("cu128" or "cu134")) throw new ArgumentException("Tela CUDA 变体必须为 cu128 或 cu134。", nameof(asset));
        if (!asset.DownloadUrl.IsAbsoluteUri || asset.DownloadUrl.Scheme != "https") throw new ArgumentException("Tela 下载地址必须是 HTTPS。", nameof(asset));
        if (!IsAllowedHost(asset.DownloadUrl.Host)) throw new ArgumentException("Tela 下载地址必须来自 GitHub Release。", nameof(asset));
        if (asset.DownloadUrl.Host.Equals("github.com", StringComparison.OrdinalIgnoreCase) &&
            !asset.DownloadUrl.AbsolutePath.StartsWith("/sfumato-ai/tela/releases/download/", StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("Tela 下载地址必须指向官方 Release 资产。", nameof(asset));
        if (asset.Sha256.Length != 64 || !asset.Sha256.All(Uri.IsHexDigit)) throw new ArgumentException("Tela Release 缺少有效 SHA-256。", nameof(asset));
        if (asset.Size is null or <= 0) throw new ArgumentException("Tela Release 文件大小无效。", nameof(asset));
    }

    public async Task<TelaManagedVersion> InstallAsync(TelaReleaseAsset asset, bool runDoctor = false,
        IProgress<TelaUpdateProgress>? progress = null, CancellationToken ct = default)
    {
        ValidateReleaseAsset(asset);
        var target = VersionDirectory(asset.Version, asset.Variant);
        EnsureSafeDirectory(VersionsRoot);
        if (Directory.Exists(target))
        {
            EnsureNoReparsePath(target);
            var installed = ReadInstalledVersion(target);
            if (installed is not null && installed.Sha256.Equals(asset.Sha256, StringComparison.OrdinalIgnoreCase) &&
                ReadInstalledArchiveSize(installed) == asset.Size)
            {
                await VerifyAsync(installed, runDoctor, progress, ct);
                return installed;
            }
            throw new IOException("Tela 版本目录已存在但凭据无法匹配，安装可以重试前请先核实该目录。");
        }
        var downloadRoot = Path.Combine(ManagedRoot, "downloads");
        EnsureSafeDirectory(downloadRoot);
        var archive = Path.Combine(downloadRoot, $"{asset.Version}-{asset.Variant}.zip.part");
        var staging = target + ".part";
        try
        {
            progress?.Report(new("download", "正在下载 Tela 组件。"));
            await downloads.DownloadAsync(asset.DownloadUrl, archive, new Progress<DownloadProgress>(value => progress?.Report(new("download", "正在下载 Tela 组件。", value.Percent))), asset.Sha256, ct);
            var archiveHash = await HashAsync(archive, ct);
            if (!archiveHash.Equals(asset.Sha256, StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("Tela 下载包 SHA-256 校验失败。");
            if (asset.Size is long expectedSize && new FileInfo(archive).Length != expectedSize)
                throw new InvalidDataException("Tela 下载包大小与 Release 元数据不一致。");
            if (Directory.Exists(staging))
            {
                EnsureSafeDirectory(staging);
                Directory.Delete(staging, true);
            }
            EnsureSafeDirectory(staging);
            progress?.Report(new("extract", "正在安全解压 Tela 组件。"));
            await ExtractZipAsync(archive, staging, ct);
            var executable = FindExecutable(staging) ?? throw new InvalidDataException("Tela ZIP 中缺少 tela.exe。");
            var version = new TelaManagedVersion { Version = asset.Version, Variant = asset.Variant, Directory = Path.GetFullPath(staging), Executable = executable, Sha256 = archiveHash, InstalledAt = DateTimeOffset.UtcNow };
            await VerifyAsync(version, runDoctor, progress, ct);
            await WriteReceiptAsync(version, archive.Length, ct);
            ct.ThrowIfCancellationRequested();
            Directory.Move(staging, target);
            version = version with { Directory = target, Executable = Path.Combine(target, Path.GetRelativePath(staging, executable)) };
            progress?.Report(new("ready", "Tela 组件已准备完成。", 100));
            return version;
        }
        finally
        {
            if (Directory.Exists(staging)) Directory.Delete(staging, true);
            if (File.Exists(archive)) File.Delete(archive);
        }
    }

    public async Task ActivateAsync(TelaManagedVersion version, CancellationToken ct = default)
    {
        ArgumentNullException.ThrowIfNull(version);
        ValidateToken(version.Version, nameof(version.Version));
        ValidateToken(version.Variant, nameof(version.Variant));
        var expectedDirectory = VersionDirectory(version.Version, version.Variant);
        if (version.Variant is not ("cu128" or "cu134") || !Path.GetFullPath(version.Directory).Equals(Path.GetFullPath(expectedDirectory), StringComparison.OrdinalIgnoreCase) || !IsWithin(version.Directory, version.Executable) || !File.Exists(version.Executable))
            throw new ArgumentException("Tela 版本必须位于启动器管理目录中。", nameof(version));
        EnsureNoReparsePath(version.Directory);
        if (!HasValidReceipt(version))
        {
            await VerifyAsync(version, runDoctor: false, progress: null, ct);
            await WriteReceiptAsync(version, new FileInfo(version.Executable).Length, ct);
        }
        EnsureSafeDirectory(ManagedRoot);
        var temporary = CurrentMetadataPath + ".part";
        await File.WriteAllTextAsync(temporary, JsonSerializer.Serialize(version, TelaJson.DefaultOptions), ct);
        ct.ThrowIfCancellationRequested();
        File.Move(temporary, CurrentMetadataPath, true);
    }

    public Task<IReadOnlyList<TelaReleaseAsset>> ReadReleaseAssetsAsync(Uri apiEndpoint, CancellationToken ct = default)
        => ReadReleaseAssetsAsync(apiEndpoint, DefaultReleaseLimit, ct);

    public async Task<IReadOnlyList<TelaReleaseAsset>> ReadReleaseAssetsAsync(Uri apiEndpoint, int maxReleases, CancellationToken ct = default)
    {
        if (!apiEndpoint.IsAbsoluteUri || apiEndpoint.Scheme != "https" || !apiEndpoint.Host.Equals("api.github.com", StringComparison.OrdinalIgnoreCase) ||
            !apiEndpoint.AbsolutePath.Contains("/repos/sfumato-ai/tela/releases", StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("Release 地址必须是 Tela 官方 GitHub API 地址。", nameof(apiEndpoint));
        if (maxReleases is < 1 or > 3) throw new ArgumentOutOfRangeException(nameof(maxReleases));
        var client = metadataClient ?? new HttpClient(new HttpClientHandler { AllowAutoRedirect = true });
        using var owned = metadataClient == null ? client : null;
        try
        {
            var releases = await ReadApiReleasesAsync(client, apiEndpoint, maxReleases, ct);
            if (releases.Count > 0) return releases;
        }
        catch (HttpRequestException ex) when (IsRateLimited(ex)) { }
        catch (HttpRequestException ex) when (ex.StatusCode is null) { }
        catch (TaskCanceledException) when (!ct.IsCancellationRequested) { }
        return await ReadOfficialFallbackAsync(client, maxReleases, ct);
    }

    private async Task<IReadOnlyList<TelaReleaseAsset>> ReadApiReleasesAsync(HttpClient client, Uri endpoint, int maxReleases, CancellationToken ct)
    {
        using var request = NewRequest(HttpMethod.Get, endpoint);
        using var response = await client.SendAsync(request, ct);
        if ((int)response.StatusCode is 403 or 429) throw new HttpRequestException("GitHub API rate limit", null, response.StatusCode);
        response.EnsureSuccessStatusCode();
        using var document = JsonDocument.Parse(await response.Content.ReadAsStreamAsync(ct));
        var values = document.RootElement.ValueKind == JsonValueKind.Array ? document.RootElement.EnumerateArray().ToArray() : [document.RootElement];
        var result = new List<TelaReleaseAsset>();
        foreach (var release in values.Where(IsStableRelease).Take(maxReleases))
            result.AddRange(await ParseReleaseAssetsAsync(client, release, ct));
        return result;
    }

    private async Task<IReadOnlyList<TelaReleaseAsset>> ReadOfficialFallbackAsync(HttpClient client, int maxReleases, CancellationToken ct)
    {
        using var latest = await client.SendAsync(NewRequest(HttpMethod.Get, new Uri(LatestEndpoint)), HttpCompletionOption.ResponseHeadersRead, ct);
        latest.EnsureSuccessStatusCode();
        var latestUri = latest.RequestMessage?.RequestUri;
        if (latestUri is null || !latestUri.Host.Equals("github.com", StringComparison.OrdinalIgnoreCase) || !IsStableTag(latestUri))
            throw new InvalidDataException("Tela 官方 latest 地址没有重定向到稳定 Release 标签。");
        var latestTag = latestUri != null && latestUri.AbsolutePath.Contains("/tag/", StringComparison.OrdinalIgnoreCase)
            ? Uri.UnescapeDataString(latestUri.AbsolutePath[(latestUri.AbsolutePath.LastIndexOf("/tag/", StringComparison.OrdinalIgnoreCase) + 5)..]) : null;
        var tags = new List<string>();
        if (!string.IsNullOrWhiteSpace(latestTag)) tags.Add(latestTag);
        using var atom = await client.SendAsync(NewRequest(HttpMethod.Get, new Uri(AtomEndpoint)), ct);
        atom.EnsureSuccessStatusCode();
        var xml = XDocument.Parse(await atom.Content.ReadAsStringAsync(ct));
        foreach (var link in xml.Descendants().Where(x => x.Name.LocalName == "link").Select(x => (string?)x.Attribute("href")))
        {
            if (string.IsNullOrWhiteSpace(link) || !Uri.TryCreate(link, UriKind.Absolute, out var uri) || !uri.Host.Equals("github.com", StringComparison.OrdinalIgnoreCase) || !IsStableTag(uri)) continue;
            var marker = "/releases/tag/";
            var index = uri.AbsolutePath.IndexOf(marker, StringComparison.OrdinalIgnoreCase);
            if (index < 0) continue;
            var tag = Uri.UnescapeDataString(uri.AbsolutePath[(index + marker.Length)..]);
            if (tag.Length == 0 || tag.Contains('/') || tag.Contains("..", StringComparison.Ordinal)) continue;
            if (!tags.Contains(tag, StringComparer.OrdinalIgnoreCase)) tags.Add(tag);
            if (tags.Count >= maxReleases) break;
        }
        var result = new List<TelaReleaseAsset>();
        foreach (var tag in tags.Take(maxReleases))
        {
            var checksumUrl = new Uri($"https://github.com/{Repository}/releases/download/{Uri.EscapeDataString(tag)}/SHA256SUMS.txt");
            using var checksumResponse = await client.SendAsync(NewRequest(HttpMethod.Get, checksumUrl), ct);
            if (!checksumResponse.IsSuccessStatusCode) continue;
            var checksums = ParseChecksums(await checksumResponse.Content.ReadAsStringAsync(ct));
            foreach (var variant in SupportedVariants)
            {
                var name = $"tela-windows-x86_64-{variant}.zip";
                if (!checksums.TryGetValue(name, out var digest)) continue;
                var url = new Uri($"https://github.com/{Repository}/releases/download/{Uri.EscapeDataString(tag)}/{name}");
                var size = await ReadRemoteSizeAsync(client, url, ct);
                if (size is null) continue;
                var parsed = new TelaReleaseAsset { Version = tag, Variant = variant, DownloadUrl = url, Sha256 = digest, Size = size, ReleasePage = $"https://github.com/{Repository}/releases/tag/{Uri.EscapeDataString(tag)}" };
                try { ValidateReleaseAsset(parsed); result.Add(parsed); }
                catch (ArgumentException) { }
            }
        }
        return result;
    }

    private async Task<IReadOnlyList<TelaReleaseAsset>> ParseReleaseAssetsAsync(HttpClient client, JsonElement release, CancellationToken ct)
    {
        var version = StringProperty(release, "tag_name") ?? "";
        if (!release.TryGetProperty("assets", out var assets) || assets.ValueKind != JsonValueKind.Array) return [];
        var checksumText = "";
        var checksumAsset = assets.EnumerateArray().FirstOrDefault(item => (StringProperty(item, "name") ?? "").Equals("SHA256SUMS.txt", StringComparison.OrdinalIgnoreCase));
        if (checksumAsset.ValueKind == JsonValueKind.Object)
        {
            var url = StringProperty(checksumAsset, "browser_download_url");
            if (Uri.TryCreate(url, UriKind.Absolute, out var checksumUrl))
            {
                if (!IsTelaReleaseAssetUrl(checksumUrl, version, "SHA256SUMS.txt")) return [];
                using var response = await client.SendAsync(NewRequest(HttpMethod.Get, checksumUrl), ct);
                if (response.IsSuccessStatusCode) checksumText = await response.Content.ReadAsStringAsync(ct);
            }
        }
        var checksums = ParseChecksums(checksumText);
        var result = new List<TelaReleaseAsset>();
        foreach (var item in assets.EnumerateArray())
        {
            var name = StringProperty(item, "name") ?? "";
            if (!TryParseZipName(name, out var variant)) continue;
            var download = StringProperty(item, "browser_download_url");
            if (!Uri.TryCreate(download, UriKind.Absolute, out var downloadUrl)) continue;
            var digest = StringProperty(item, "digest")?.Replace("sha256:", "", StringComparison.OrdinalIgnoreCase) ?? "";
            if (!IsSha256(digest ?? "")) checksums.TryGetValue(name, out digest);
            if (!IsSha256(digest ?? "")) continue;
            long? size = item.TryGetProperty("size", out var sizeProperty) && sizeProperty.TryGetInt64(out var bytes) ? bytes : null;
            if (size is null or <= 0) continue;
            if (!IsTelaReleaseAssetUrl(downloadUrl, version, name)) continue;
            var parsed = new TelaReleaseAsset { Version = version, Variant = variant, DownloadUrl = downloadUrl, Sha256 = digest!, Size = size, ReleasePage = StringProperty(release, "html_url") };
            try { ValidateReleaseAsset(parsed); result.Add(parsed); }
            catch (ArgumentException) { }
        }
        return result;
    }

    private static HttpRequestMessage NewRequest(HttpMethod method, Uri uri)
    {
        var request = new HttpRequestMessage(method, uri);
        request.Headers.UserAgent.ParseAdd("ChuangJie-Launcher-Tela/1.0");
        return request;
    }

    private static bool IsStableRelease(JsonElement release)
        => (!release.TryGetProperty("draft", out var draft) || draft.ValueKind != JsonValueKind.True) && (!release.TryGetProperty("prerelease", out var pre) || pre.ValueKind != JsonValueKind.True);

    private static bool IsStableTag(Uri uri)
    {
        var marker = "/releases/tag/";
        var index = uri.AbsolutePath.LastIndexOf(marker, StringComparison.OrdinalIgnoreCase);
        if (index < 0) return false;
        var tag = uri.AbsolutePath[(index + marker.Length)..];
        return tag.Length > 0 && !tag.Contains('-') && tag.All(c => char.IsLetterOrDigit(c) || c is '.' or '_');
    }

    private static bool IsTelaReleaseAssetUrl(Uri uri, string version, string fileName)
    {
        var path = $"/{Repository}/releases/download/{Uri.EscapeDataString(version)}/{Uri.EscapeDataString(fileName)}";
        return uri.IsAbsoluteUri && uri.Scheme == "https" && uri.Host.Equals("github.com", StringComparison.OrdinalIgnoreCase) && uri.AbsolutePath.Equals(path, StringComparison.OrdinalIgnoreCase);
    }

    private static bool TryParseZipName(string name, out string variant)
    {
        var match = Regex.Match(name, "^tela-windows-x86_64-(cu128|cu134)\\.zip$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        variant = match.Success ? match.Groups[1].Value.ToLowerInvariant() : "";
        return match.Success;
    }

    private static Dictionary<string, string> ParseChecksums(string text)
    {
        var result = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var line in text.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            var match = Regex.Match(line, "^([0-9a-fA-F]{64})\\s+[* ]?(.+)$", RegexOptions.CultureInvariant);
            if (match.Success) result[Path.GetFileName(match.Groups[2].Value.Trim())] = match.Groups[1].Value.ToLowerInvariant();
        }
        return result;
    }

    private static bool IsSha256(string value) => value.Length == 64 && value.All(Uri.IsHexDigit);
    private static bool IsRateLimited(HttpRequestException ex) => ex.StatusCode is HttpStatusCode.Forbidden or HttpStatusCode.TooManyRequests;

    private static async Task<long?> ReadRemoteSizeAsync(HttpClient client, Uri uri, CancellationToken ct)
    {
        using var response = await client.SendAsync(NewRequest(HttpMethod.Head, uri), HttpCompletionOption.ResponseHeadersRead, ct);
        return response.IsSuccessStatusCode && response.Content.Headers.ContentLength is > 0 ? response.Content.Headers.ContentLength : null;
    }

    private static async Task WriteReceiptAsync(TelaManagedVersion version, long archiveSize, CancellationToken ct)
    {
        var receipt = new { version.Version, version.Variant, version.Sha256, archiveSize, executable = Path.GetRelativePath(version.Directory, version.Executable), installedAt = version.InstalledAt };
        var destination = ReceiptPath(version.Directory);
        var temporary = destination + ".part";
        await File.WriteAllTextAsync(temporary, JsonSerializer.Serialize(receipt, TelaJson.DefaultOptions), ct);
        ct.ThrowIfCancellationRequested();
        File.Move(temporary, destination, true);
    }

    private static TelaManagedVersion? ReadInstalledVersion(string directory)
    {
        try
        {
            var receiptPath = ReceiptPath(directory);
            if (!File.Exists(receiptPath)) return null;
            using var document = JsonDocument.Parse(File.ReadAllText(receiptPath));
            var version = StringProperty(document.RootElement, "version") ?? "";
            var variant = StringProperty(document.RootElement, "variant") ?? "";
            var sha = StringProperty(document.RootElement, "sha256") ?? "";
            var executable = StringProperty(document.RootElement, "executable") ?? "";
            var installedAt = document.RootElement.TryGetProperty("installed_at", out var date) && date.TryGetDateTimeOffset(out var parsedDate) ? parsedDate : DateTimeOffset.MinValue;
            if (!IsSha256(sha) || string.IsNullOrWhiteSpace(executable)) return null;
            var fullDirectory = Path.GetFullPath(directory);
            var fullExecutable = Path.GetFullPath(Path.Combine(fullDirectory, executable));
            if (!IsWithin(fullDirectory, fullExecutable)) return null;
            ValidateToken(version, nameof(version));
            ValidateToken(variant, nameof(variant));
            if (variant is not ("cu128" or "cu134") || !File.Exists(fullExecutable)) return null;
            return new TelaManagedVersion { Version = version, Variant = variant, Directory = fullDirectory, Executable = fullExecutable, Sha256 = sha, InstalledAt = installedAt };
        }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException or ArgumentException or InvalidOperationException or NotSupportedException) { return null; }
    }

    private static bool HasValidReceipt(TelaManagedVersion version)
    {
        try
        {
            if (!File.Exists(ReceiptPath(version.Directory))) return false;
            using var document = JsonDocument.Parse(File.ReadAllText(ReceiptPath(version.Directory)));
            var root = document.RootElement;
            var executable = StringProperty(root, "executable");
            return StringProperty(root, "version") == version.Version &&
                StringProperty(root, "variant") == version.Variant &&
                StringProperty(root, "sha256")?.Equals(version.Sha256, StringComparison.OrdinalIgnoreCase) == true &&
                executable == Path.GetRelativePath(version.Directory, version.Executable) &&
                IsWithin(version.Directory, Path.GetFullPath(Path.Combine(version.Directory, executable ?? ""))) &&
                root.TryGetProperty("archive_size", out var archiveSize) && archiveSize.TryGetInt64(out var archiveBytes) && archiveBytes > 0 &&
                root.TryGetProperty("installed_at", out var installedAt) && installedAt.TryGetDateTimeOffset(out _);
        }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException or ArgumentException or InvalidOperationException or NotSupportedException) { return false; }
    }

    private static long? ReadInstalledArchiveSize(TelaManagedVersion version)
    {
        try
        {
            using var document = JsonDocument.Parse(File.ReadAllText(ReceiptPath(version.Directory)));
            return document.RootElement.TryGetProperty("archive_size", out var size) && size.TryGetInt64(out var value) && value > 0 ? value : null;
        }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException) { return null; }
    }

    private async Task VerifyAsync(TelaManagedVersion version, bool runDoctor, IProgress<TelaUpdateProgress>? progress, CancellationToken ct)
    {
        progress?.Report(new("verify", "正在验证 Tela 可执行文件。"));
        var environment = LauncherPaths.ManagedProcessEnvironment(root);
        var help = await runner.RunAsync(new CommandSpec(version.Executable, ["--help"], version.Directory, environment), cancellationToken: ct);
        if (!help.Success) throw new InvalidDataException("Tela --help 验证失败。");
        if (runDoctor)
        {
            progress?.Report(new("doctor", "正在运行 Tela doctor。"));
            var doctor = await runner.RunAsync(new CommandSpec(version.Executable, ["doctor"], version.Directory, environment), cancellationToken: ct);
            if (!doctor.Success) throw new InvalidDataException("Tela doctor 验证失败。");
        }
    }

    private static async Task ExtractZipAsync(string archive, string target, CancellationToken ct)
    {
        using var zip = ZipFile.OpenRead(archive);
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        long total = 0;
        foreach (var entry in zip.Entries)
        {
            ct.ThrowIfCancellationRequested();
            var name = entry.FullName.Replace('\\', '/');
            var kind = (entry.ExternalAttributes >> 16) & 0xF000;
            if (kind != 0 && kind != 0x8000 && kind != 0x4000 || (entry.ExternalAttributes & (int)FileAttributes.ReparsePoint) != 0)
                throw new InvalidDataException("Tela ZIP 包含符号链接或特殊文件。");
            if (name.StartsWith('/') || name.Contains(':') || name.Contains('\0') || name.Any(char.IsControl)) throw new InvalidDataException("Tela ZIP 路径不安全。");
            var parts = name.TrimEnd('/').Split('/');
            if (parts.Any(x => x is "" or "." or ".." || x.EndsWith(' ') || x.EndsWith('.') || x.IndexOfAny(['<', '>', '"', '|', '?', '*']) >= 0))
                throw new InvalidDataException("Tela ZIP 路径不安全。");
            var destination = Path.GetFullPath(Path.Combine(target, Path.Combine(parts)));
            if (!destination.StartsWith(target + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) || !names.Add(destination)) throw new InvalidDataException("Tela ZIP 路径越界或重复。");
            total = checked(total + entry.Length);
            if (total > 8L * 1024 * 1024 * 1024 || zip.Entries.Count > 100000) throw new InvalidDataException("Tela ZIP 展开大小超出安全限制。");
            if (name.EndsWith('/')) { EnsureSafeDirectory(destination); continue; }
            EnsureSafeDirectory(Path.GetDirectoryName(destination)!);
            await using var input = entry.Open();
            await using var output = new FileStream(destination, FileMode.CreateNew, FileAccess.Write, FileShare.None, 81920, true);
            await input.CopyToAsync(output, ct);
        }
    }

    private static string? FindExecutable(string directory)
    {
        if (!Directory.Exists(directory)) return null;
        foreach (var name in new[] { "tela.exe", "tela" })
            foreach (var path in Directory.EnumerateFiles(directory, name, SearchOption.AllDirectories))
                if (File.Exists(path) && (File.GetAttributes(path) & FileAttributes.ReparsePoint) == 0 && new FileInfo(path).Length > 0) return Path.GetFullPath(path);
        return null;
    }

    private static async Task<string> HashAsync(string path, CancellationToken ct)
    {
        await using var stream = File.OpenRead(path);
        return Convert.ToHexString(await SHA256.HashDataAsync(stream, ct));
    }

    private static bool IsAllowedHost(string host) => host.Equals("github.com", StringComparison.OrdinalIgnoreCase) || host.Equals("api.github.com", StringComparison.OrdinalIgnoreCase) || host.Equals("objects.githubusercontent.com", StringComparison.OrdinalIgnoreCase) || host.Equals("release-assets.githubusercontent.com", StringComparison.OrdinalIgnoreCase);
    private static void ValidateToken(string value, string name)
    {
        if (string.IsNullOrWhiteSpace(value) || value.Any(c => char.IsControl(c) || c is '/' or '\\' or ':' or '"' or '<' or '>' or '|')) throw new ArgumentException("Tela 版本标识无效。", name);
    }
    private static bool IsWithin(string root, string path)
    {
        var basePath = Path.TrimEndingDirectorySeparator(Path.GetFullPath(root));
        var candidate = Path.GetFullPath(path);
        return candidate.Equals(basePath, StringComparison.OrdinalIgnoreCase) || candidate.StartsWith(basePath + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase);
    }
    private static void EnsureNoReparsePath(string path)
    {
        var full = Path.GetFullPath(path);
        for (var current = full; current != null; current = Path.GetDirectoryName(current))
            if ((Directory.Exists(current) || File.Exists(current)) && (File.GetAttributes(current) & FileAttributes.ReparsePoint) != 0)
                throw new IOException("Tela 管理路径包含重解析点。");
    }
    private static void EnsureSafeDirectory(string path)
    {
        path = Path.GetFullPath(path);
        for (var current = path; current != null; current = Path.GetDirectoryName(current))
        {
            if (File.Exists(current)) throw new IOException("Tela 管理路径被文件占用。");
            if (Directory.Exists(current) && (File.GetAttributes(current) & FileAttributes.ReparsePoint) != 0) throw new IOException("Tela 管理路径包含重解析点。");
        }
        Directory.CreateDirectory(path);
    }
    private static string? StringProperty(JsonElement value, string name) => value.TryGetProperty(name, out var property) && property.ValueKind == JsonValueKind.String ? property.GetString() : null;
}
