namespace ChuangJie.Launcher.Core;

/// <summary>A read-only description of an image written by ComfyUI.</summary>
public sealed record MaterialOutputImage(
    string RelativePath,
    string Name,
    long Size,
    string UpdatedAt,
    string Url)
{
    public string Kind => IsVideoExtension(Path.GetExtension(RelativePath)) ? "video" : "image";
    public string MimeType => ContentType(Path.GetExtension(RelativePath));

    internal static bool IsVideoExtension(string extension) => extension.ToLowerInvariant() is ".mp4" or ".webm" or ".mov" or ".mkv";
    public static string ContentType(string extension) => extension.ToLowerInvariant() switch
    {
        ".jpg" or ".jpeg" => "image/jpeg",
        ".png" => "image/png",
        ".webp" => "image/webp",
        ".gif" => "image/gif",
        ".bmp" => "image/bmp",
        ".avif" => "image/avif",
        ".mp4" => "video/mp4",
        ".webm" => "video/webm",
        ".mov" => "video/quicktime",
        ".mkv" => "video/x-matroska",
        _ => "application/octet-stream"
    };
}

/// <summary>
/// Reads the launcher's ComfyUI output directory without adding output files to the
/// material-library index. The caller can expose Url through a separately mapped
/// virtual host, while this service keeps all filesystem access root-confined.
/// </summary>
public sealed class MaterialOutputService
{
    public const string ImageHost = "outputs.launcher.local";
    private static readonly HashSet<string> MediaExtensions = new(StringComparer.OrdinalIgnoreCase)
    {
        ".png", ".jpg", ".jpeg", ".webp", ".gif", ".bmp", ".avif", ".mp4", ".webm", ".mov", ".mkv"
    };

    public string RootPath { get; }
    public string MediaRootPath { get; }

    public MaterialOutputService(string installationRoot)
    {
        RootPath = Path.GetFullPath(LauncherPaths.OutputImagesRoot(installationRoot));
        MediaRootPath = Path.GetFullPath(LauncherPaths.OutputMediaRoot(installationRoot));
        CheckAncestors(RootPath);
        CheckAncestors(MediaRootPath);
        Directory.CreateDirectory(RootPath);
        Directory.CreateDirectory(MediaRootPath);
    }

    public IReadOnlyList<MaterialOutputImage> ListImages()
    {
        CheckAncestors(RootPath);
        var results = new List<MaterialOutputImage>();
        Enumerate(RootPath, results);
        Enumerate(MediaRootPath, results, "output_media");
        return results
            .OrderByDescending(item => item.UpdatedAt, StringComparer.Ordinal)
            .ThenBy(item => item.RelativePath, StringComparer.OrdinalIgnoreCase)
            .ToArray();
    }

    public string ResolveMediaPath(string relativePath)
    {
        if (string.IsNullOrWhiteSpace(relativePath) || Path.IsPathRooted(relativePath))
            throw new InvalidDataException("输出图片路径无效。");
        var parts = relativePath.Split(new[] { '/', Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar });
        if (parts.Any(part => part is "" or "." or ".." || part.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0))
            throw new InvalidDataException("输出图片路径无效。");
        var isTelaVideo = parts.Length > 1 && parts[0].Equals("output_media", StringComparison.OrdinalIgnoreCase)
            && MaterialOutputImage.IsVideoExtension(Path.GetExtension(parts[^1]));
        var mediaRoot = isTelaVideo ? MediaRootPath : RootPath;
        var localParts = mediaRoot == MediaRootPath ? parts.Skip(1).ToArray() : parts;
        if (localParts.Length == 0) throw new InvalidDataException("输出媒体路径无效。");
        var full = Path.GetFullPath(Path.Combine(mediaRoot, Path.Combine(localParts)));
        if (!full.StartsWith(mediaRoot + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)
            || !MediaExtensions.Contains(Path.GetExtension(full)))
            throw new InvalidDataException("输出媒体路径无效。");
        CheckAncestors(full);
        if (!File.Exists(full)) throw new FileNotFoundException("输出图片不存在。", full);
        return full;
    }

    public string ResolveImagePath(string relativePath) => ResolveMediaPath(relativePath);

    public string BuildMediaUrl(string relativePath, long version = 0)
        => BuildUrl(relativePath, version == 0 ? DateTime.UtcNow.Ticks : version);

    private void Enumerate(string directory, List<MaterialOutputImage> results, string? prefix = null)
    {
        CheckAncestors(directory);
        foreach (var entry in Directory.EnumerateFileSystemEntries(directory))
        {
            CheckAncestors(entry);
            if (Directory.Exists(entry))
            {
                Enumerate(entry, results, prefix);
                continue;
            }
            var extension = Path.GetExtension(entry);
            if (!MediaExtensions.Contains(extension) || (prefix != null && !MaterialOutputImage.IsVideoExtension(extension))) continue;
            var info = new FileInfo(entry);
            var relative = Path.GetRelativePath(prefix is not null ? MediaRootPath : RootPath, entry).Replace(Path.DirectorySeparatorChar, '/');
            if (!string.IsNullOrWhiteSpace(prefix)) relative = prefix + "/" + relative;
            var updated = info.LastWriteTimeUtc.ToString("O", System.Globalization.CultureInfo.InvariantCulture);
            results.Add(new MaterialOutputImage(
                relative,
                info.Name,
                info.Length,
                updated,
                BuildUrl(relative, info.LastWriteTimeUtc.Ticks)));
        }
    }

    private static string BuildUrl(string relativePath, long version)
        => $"https://{ImageHost}/" + string.Join('/', relativePath.Split('/').Select(Uri.EscapeDataString)) + "?v=" + version;

    private static void CheckAncestors(string path)
    {
        for (var current = path; !string.IsNullOrEmpty(current); current = Path.GetDirectoryName(current))
        {
            if ((File.Exists(current) || Directory.Exists(current))
                && (File.GetAttributes(current) & FileAttributes.ReparsePoint) != 0)
                throw new IOException("输出目录包含链接或重解析点。");
        }
    }
}
