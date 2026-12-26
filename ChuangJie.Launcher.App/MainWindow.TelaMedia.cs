using System.ComponentModel;
using System.Globalization;
using System.IO;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private sealed record TelaMediaInfo(double? Seconds, int? Width, int? Height, string? FavoriteOf = null);
    private readonly SemaphoreSlim telaFavoriteGate = new(1, 1);

    private static TelaAssetKind? TelaMediaKind(string path) => Path.GetExtension(path).ToLowerInvariant() switch
    {
        ".png" or ".jpg" or ".jpeg" or ".webp" or ".gif" or ".bmp" or ".avif" => TelaAssetKind.Image,
        ".mp4" or ".webm" or ".mov" => TelaAssetKind.Video,
        ".wav" or ".mp3" or ".m4a" or ".flac" => TelaAssetKind.Audio,
        _ => null,
    };

    private static void CheckTelaPath(string path)
    {
        for (string? current = Path.GetFullPath(path); current != null; current = Path.GetDirectoryName(current))
        {
            if ((File.Exists(current) || Directory.Exists(current)) && (File.GetAttributes(current) & FileAttributes.ReparsePoint) != 0)
                throw new InvalidDataException("Tela 素材和模型路径不支持重解析点。");
        }
    }

    private async Task FavoriteTelaOutputAsync(string name)
    {
        if (string.IsNullOrWhiteSpace(name) || name.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 ||
            !name.EndsWith(".mp4", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("要收藏的 Tela 输出文件名无效。");

        await telaFavoriteGate.WaitAsync(telaLifetime.Token);
        try
        {
            var mediaRoot = Path.GetFullPath(LauncherPaths.MediaLibraryRoot(InstallationRoot));
            CheckTelaPath(mediaRoot);
            Directory.CreateDirectory(mediaRoot);
            foreach (var folder in Directory.EnumerateDirectories(mediaRoot))
            {
                if (!Guid.TryParseExact(Path.GetFileName(folder), "N", out _) || (File.GetAttributes(folder) & FileAttributes.ReparsePoint) != 0) continue;
                var storedVideo = new FileInfo(Path.Combine(folder, name));
                if (!storedVideo.Exists || (storedVideo.Attributes & FileAttributes.ReparsePoint) != 0) continue;
                if (!string.Equals(ReadTelaMediaInfo(storedVideo.FullName)?.FavoriteOf, name, StringComparison.OrdinalIgnoreCase)) continue;
                var existingAssets = await Task.Run(BuildTelaAssets, telaLifetime.Token);
                if (!closing) PostUi(new { type = "tela.assets.result", assets = existingAssets, favoriteName = name });
                return;
            }

            var sourcePath = new MaterialOutputService(InstallationRoot).ResolveMediaPath("output_media/" + name);
            CheckTelaPath(sourcePath);
            var sourceInfo = new FileInfo(sourcePath);
            if (sourceInfo.Length is <= 0 or > 1024L * 1024 * 1024)
                throw new InvalidDataException("Tela 输出视频必须非空且不超过 1 GB。");

            var folderId = Guid.NewGuid().ToString("N");
            var destinationDirectory = Path.Combine(mediaRoot, folderId);
            var stagingDirectory = Path.Combine(mediaRoot, ".favorite-" + folderId);
            Directory.CreateDirectory(stagingDirectory);
            try
            {
                var stagedVideo = Path.Combine(stagingDirectory, name);
                await using (var input = new FileStream(sourcePath, FileMode.Open, FileAccess.Read, FileShare.Read, 65536, FileOptions.Asynchronous))
                await using (var output = new FileStream(stagedVideo, FileMode.CreateNew, FileAccess.Write, FileShare.None, 65536, FileOptions.Asynchronous))
                {
                    if (input.Length != sourceInfo.Length) throw new IOException("收藏期间输出视频发生变化，请重试。");
                    await input.CopyToAsync(output, telaLifetime.Token);
                    if (input.Length != sourceInfo.Length || output.Length != sourceInfo.Length)
                        throw new IOException("收藏期间输出视频发生变化，未保存不完整副本。");
                }
                await SaveTelaMediaInfoAsync(stagedVideo, TelaAssetKind.Video, telaLifetime.Token);
                var sidecar = stagedVideo + ".tela.json";
                var info = ReadTelaMediaInfo(stagedVideo) ?? new TelaMediaInfo(null, null, null);
                await File.WriteAllTextAsync(sidecar, JsonSerializer.Serialize(info with { FavoriteOf = name }), telaLifetime.Token);
                telaLifetime.Token.ThrowIfCancellationRequested();
                Directory.Move(stagingDirectory, destinationDirectory);
            }
            finally
            {
                if (Directory.Exists(stagingDirectory)) Directory.Delete(stagingDirectory, true);
            }

            var assets = await Task.Run(BuildTelaAssets, telaLifetime.Token);
            if (!closing)
            {
                PostUi(new { type = "tela.assets.result", assets, favoriteName = name });
                PostUi(new { type = "toast", message = "已收藏 Tela 输出视频到素材库" });
            }
            SetStatus("已收藏 Tela 输出视频到素材库");
        }
        finally { telaFavoriteGate.Release(); }
    }

    private async Task FavoriteTelaOutputCommandAsync(JsonElement payload)
    {
        var name = PayloadString(payload, "name");
        try { await FavoriteTelaOutputAsync(name); }
        catch
        {
            if (!closing) PostUi(new { type = "tela.assets.result", favoriteName = name });
            throw;
        }
    }

    private static object BuildTelaMediaAsset(string id, string path, TelaAssetKind kind, string source)
    {
        var info = ReadTelaMediaInfo(path);
        var details = new List<string> { info?.FavoriteOf is null ? source : "已收藏" };
        if (info?.Seconds is > 0 and var seconds) details.Add($"{seconds:0.##} 秒");
        if (info is { Width: > 0, Height: > 0 }) details.Add($"{info.Width}×{info.Height}");
        string? cover = null;
        try
        {
            var thumbnail = new FileInfo(path + ".tela-cover.jpg");
            if (thumbnail.Exists && thumbnail.Length is > 0 and <= 32_768 && (thumbnail.Attributes & FileAttributes.ReparsePoint) == 0)
                cover = "data:image/jpeg;base64," + Convert.ToBase64String(File.ReadAllBytes(thumbnail.FullName));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }
        details.Add($"{new FileInfo(path).Length / 1024:N0} KB");
        return new { id, name = Path.GetFileName(path), kind = kind.ToString().ToLowerInvariant(), meta = string.Join(" · ", details), cover, source = "library", favoriteOf = info?.FavoriteOf };
    }

    private static TelaMediaInfo? ReadTelaMediaInfo(string path)
    {
        try
        {
            var metadata = new FileInfo(path + ".tela.json");
            if (metadata.Exists && metadata.Length < 4096 && (metadata.Attributes & FileAttributes.ReparsePoint) == 0)
                return JsonSerializer.Deserialize<TelaMediaInfo>(File.ReadAllText(metadata.FullName));
        }
        catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException) { }
        return null;
    }

    private async Task SaveTelaMediaInfoAsync(string path, TelaAssetKind kind, CancellationToken ct)
    {
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(ct);
        timeout.CancelAfter(TimeSpan.FromSeconds(8));
        var preview = path + ".tela-cover.jpg";
        try
        {
            var probe = await runner.RunAsync(new CommandSpec("ffprobe", ["-v", "error", "-protocol_whitelist", "file,pipe",
                "-show_entries", "stream=codec_type,width,height:format=duration", "-of", "json", "-i", path]), cancellationToken: timeout.Token);
            if (!probe.Success) return;
            using var json = JsonDocument.Parse(probe.StandardOutput);
            int? width = null;
            int? height = null;
            double? seconds = null;
            if (json.RootElement.TryGetProperty("streams", out var streams))
            {
                foreach (var stream in streams.EnumerateArray())
                {
                    if (!stream.TryGetProperty("codec_type", out var type) || type.GetString() != "video") continue;
                    if (stream.TryGetProperty("width", out var w) && w.TryGetInt32(out var widthValue)) width = widthValue;
                    if (stream.TryGetProperty("height", out var h) && h.TryGetInt32(out var heightValue)) height = heightValue;
                    break;
                }
            }
            if (json.RootElement.TryGetProperty("format", out var format) && format.TryGetProperty("duration", out var duration) &&
                double.TryParse(duration.GetString(), NumberStyles.Float, CultureInfo.InvariantCulture, out var parsed) && double.IsFinite(parsed))
                seconds = parsed;
            await File.WriteAllTextAsync(path + ".tela.json", JsonSerializer.Serialize(new TelaMediaInfo(seconds, width, height)), timeout.Token);
            if (kind == TelaAssetKind.Audio || width == null) return;
            await runner.RunAsync(new CommandSpec("ffmpeg", ["-nostdin", "-v", "error", "-protocol_whitelist", "file,pipe", "-i", path,
                "-map", "0:v:0", "-frames:v", "1", "-vf", "scale=192:192:force_original_aspect_ratio=decrease", "-y", preview]), cancellationToken: timeout.Token);
        }
        catch (Exception ex) when (ex is Win32Exception or IOException or UnauthorizedAccessException or JsonException or OperationCanceledException)
        {
            if (ct.IsCancellationRequested) ct.ThrowIfCancellationRequested();
        }
    }
}
