using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private static readonly Uri TelaReleasesUri = new("https://api.github.com/repos/sfumato-ai/tela/releases?per_page=10");
    private readonly CancellationTokenSource telaLifetime = new();
    private CancellationTokenSource? telaRender;
    private HttpClient? telaHttp;
    private TelaService? telaService;
    private TelaUpdateService? telaUpdates;
    private Process? telaServer;
    private string? telaBoundCheckpoint;
    private IReadOnlyList<string> telaBoundCodecArguments = [];
    private TelaServerStatus telaStatus = new(false, false, "Tela 尚未准备");
    private TelaJobState? telaJob;
    private string telaJobStatus = "idle";
    private string telaJobMessage = "";
    private object? telaOutput;
    private IReadOnlyList<TelaModelInfo> telaModels = [];
    private IReadOnlyList<TelaReleaseAsset> telaReleaseAssets = [];
    private IReadOnlyList<TelaManagedVersion> telaInstalledVersions = [];
    private string telaUpdateMessage = "尚未检查 Tela 版本";
    private bool telaUpdateBusy;

    private TelaUpdateService TelaUpdates => telaUpdates ??= new(InstallationRoot, runner: runner);

    private async Task CheckTelaStatusAsync()
    {
        telaInstalledVersions = TelaUpdates.ListInstalled();
        var service = telaService;
        if (service != null && telaServer is { HasExited: false })
        {
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(telaLifetime.Token);
            timeout.CancelAfter(TimeSpan.FromSeconds(3));
            try
            {
                var detected = await service.CheckStatusAsync(timeout.Token);
                if (ReferenceEquals(telaService, service)) telaStatus = detected;
            }
            catch (OperationCanceledException) when (!telaLifetime.IsCancellationRequested) { }
            catch (ObjectDisposedException) when (!ReferenceEquals(telaService, service)) { }
        }
        else telaStatus = new(false, false, "Tela 尚未启动");
        PostTelaStatus();
    }

    private async Task ReadTelaModelsAsync()
    {
        var root = ModsLibrary.Root(InstallationRoot);
        var models = await Task.Run(() => ListTelaModels(root), telaLifetime.Token);
        var service = telaService;
        string? message = null;
        if (telaStatus.Ready && service != null)
        {
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(telaLifetime.Token);
            timeout.CancelAfter(TimeSpan.FromSeconds(10));
            try
            {
                var cards = await service.GetModelsAsync(timeout.Token);
                if (ReferenceEquals(telaService, service))
                {
                    var activeCheckpointName = Path.GetFileName(telaBoundCheckpoint);
                    var activeCheckpointIsNested = telaBoundCheckpoint != null &&
                        Path.GetRelativePath(Path.Combine(root, "diffusion_models"), telaBoundCheckpoint).Contains(Path.DirectorySeparatorChar);
                    var localTopLevelVideoIds = models.Where(model => !model.IsUpscaler && !model.Id.Contains('/'))
                        .Select(model => model.Id).ToHashSet(StringComparer.OrdinalIgnoreCase);
                    var videoModels = cards.Where(model => !model.IsUpscaler && model.Capabilities.Contains("video") &&
                        localTopLevelVideoIds.Contains(model.Id) &&
                        !(activeCheckpointIsNested && string.Equals(model.Id, activeCheckpointName, StringComparison.OrdinalIgnoreCase))).ToArray();
                    var serverNames = videoModels.Select(model => Path.GetFileName(model.Id)).ToHashSet(StringComparer.OrdinalIgnoreCase);
                    models = [.. videoModels, .. models.Where(model =>
                        model.IsUpscaler ? !model.Id.Contains('/') : model.Id.Contains('/') || !serverNames.Contains(Path.GetFileName(model.Id)))];
                }
            }
            catch (Exception ex) when ((ex is IOException or HttpRequestException or JsonException or OperationCanceledException or ObjectDisposedException) && !closing)
            {
                message = "Tela 模型查询失败，已显示共享模型目录。";
                AppendLog(message + ex.Message);
            }
        }
        telaModels = models;
        if (!closing) PostUi(new { type = "tela.models.result", models = telaModels, message });
    }

    private static List<TelaModelInfo> ListTelaModels(string root)
    {
        var models = new List<TelaModelInfo>();
        foreach (var (folder, upscaler) in new[] { ("diffusion_models", false), ("latent_upscale_models", true) })
        {
            foreach (var file in TelaModelLibrary.Enumerate(root, folder))
            {
                var name = file.RelativePath;
                var label = name.ToLowerInvariant();
                if (upscaler && (name.Contains('/') || label.Contains("refvsr") || label.Contains("seedvr"))) continue;
                if (!upscaler && !(label.Contains("h3") && !label.Contains("h3_image") && !label.Contains("h3-image"))) continue;
                models.Add(new(name, name, upscaler ? "h3-latent" : "h3", upscaler ? [] : ["video"], upscaler));
            }
        }
        return models;
    }

    private async Task ReadTelaAssetsAsync()
    {
        var assets = await Task.Run(BuildTelaAssets, telaLifetime.Token);
        if (!closing) PostUi(new { type = "tela.assets.result", assets });
    }

    private async Task ImportTelaAssetsAsync(IReadOnlyList<string> paths)
    {
        if (paths.Count is < 1 or > 16) throw new InvalidDataException("每次可导入 1 到 16 个 Tela 素材文件。");
        const long maxFileBytes = 1024L * 1024 * 1024;
        var sources = paths.Distinct(StringComparer.OrdinalIgnoreCase).Select(source =>
        {
            if (!Path.IsPathFullyQualified(source) || !File.Exists(source)) throw new InvalidDataException("本地 Tela 素材路径无效。");
            CheckTelaPath(source);
            var info = new FileInfo(source);
            if (TelaMediaKind(info.Name) == null) throw new InvalidDataException("Tela 素材类型不受支持。");
            if (info.Length is <= 0 or > maxFileBytes) throw new InvalidDataException("本地 Tela 素材必须非空，单个文件最大 1 GB。");
            return info;
        }).ToArray();
        if (sources.Sum(info => info.Length) > 2 * maxFileBytes) throw new InvalidDataException("一次最多导入 2 GB 的 Tela 素材。");

        var root = Path.GetFullPath(LauncherPaths.MediaLibraryRoot(InstallationRoot));
        CheckTelaPath(root);
        Directory.CreateDirectory(root);
        var importedIds = new List<string>();
        foreach (var source in sources)
        {
            var folder = Guid.NewGuid().ToString("N");
            var directory = Path.Combine(root, folder);
            var staging = Path.Combine(root, ".import-" + folder);
            Directory.CreateDirectory(staging);
            try
            {
                CheckTelaPath(source.FullName);
                var destination = Path.Combine(staging, source.Name);
                await using (var input = new FileStream(source.FullName, FileMode.Open, FileAccess.Read, FileShare.Read, 65536, FileOptions.Asynchronous))
                await using (var output = new FileStream(destination, FileMode.CreateNew, FileAccess.Write, FileShare.None, 65536, FileOptions.Asynchronous))
                {
                    if (input.Length != source.Length) throw new IOException("导入时素材文件大小发生变化，请重新选择。");
                    await input.CopyToAsync(output, telaLifetime.Token);
                }
                await SaveTelaMediaInfoAsync(destination, TelaMediaKind(destination)!.Value, telaLifetime.Token);
                telaLifetime.Token.ThrowIfCancellationRequested();
                Directory.Move(staging, directory);
                importedIds.Add("media:" + folder + "/" + source.Name);
            }
            finally { if (Directory.Exists(staging)) Directory.Delete(staging, true); }
        }
        var assets = await Task.Run(BuildTelaAssets, telaLifetime.Token);
        if (!closing) PostUi(new { type = "tela.assets.result", assets, importedIds });
    }

    private object[] BuildTelaAssets()
    {
        var results = new List<object>();
        var library = MaterialLibrary.ReadRaw();
        foreach (var material in library.Materials)
        {
            if (string.IsNullOrWhiteSpace(material.Cover)) continue;
            var path = MaterialLibrary.ResolveLibraryPath(material.Cover);
            if (!File.Exists(path)) continue;
            results.Add(new { id = material.Id, name = material.Name, kind = "image", meta = "图片 · " + new FileInfo(path).Length / 1024 + " KB", cover = BuildMaterialUrl(material.Cover), source = "library" });
        }
        var mediaRoot = LauncherPaths.MediaLibraryRoot(InstallationRoot);
        if (Directory.Exists(mediaRoot))
        {
            CheckTelaPath(mediaRoot);
            foreach (var folder in Directory.EnumerateDirectories(mediaRoot))
            {
                if (!Guid.TryParseExact(Path.GetFileName(folder), "N", out _) || (File.GetAttributes(folder) & FileAttributes.ReparsePoint) != 0) continue;
                foreach (var path in Directory.EnumerateFiles(folder))
                {
                    if (TelaMediaKind(path) is not { } kind || path.EndsWith(".tela-cover.jpg", StringComparison.OrdinalIgnoreCase) ||
                        (File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0) continue;
                    var id = "media:" + Path.GetRelativePath(mediaRoot, path).Replace(Path.DirectorySeparatorChar, '/');
                    results.Add(BuildTelaMediaAsset(id, path, kind, "本地媒体"));
                }
            }
        }
        var outputRoot = LauncherPaths.OutputMediaRoot(InstallationRoot);
        if (!Directory.Exists(outputRoot)) return results.ToArray();
        CheckTelaPath(outputRoot);
        foreach (var path in Directory.EnumerateFiles(outputRoot, "*.mp4").OrderByDescending(File.GetLastWriteTimeUtc))
        {
            if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0) continue;
            results.Add(BuildTelaMediaAsset("output:" + Path.GetFileName(path), path, TelaAssetKind.Video, "输出视频"));
        }
        return results.ToArray();
    }

    private static string BuildMaterialUrl(string relative)
        => "https://" + MaterialLibraryService.ImageHost + "/" + string.Join('/', relative.Replace('\\', '/').Split('/').Select(Uri.EscapeDataString));

    private async Task SubmitTelaAsync(JsonElement payload)
    {
        if (closing || telaRender != null) return;
        if (telaUpdateBusy)
        {
            PostTelaJob("failed", "Tela 版本管理正在运行，请稍后生成。");
            return;
        }
        using var render = CancellationTokenSource.CreateLinkedTokenSource(telaLifetime.Token);
        telaRender = render;
        var ct = render.Token;
        telaJob = null;
        telaOutput = null;
        TelaService? service = null;
        PostTelaJob("submitting", "正在准备 Tela 视频任务…");
        try
        {
            var (request, checkpointPath) = await BuildTelaRequestAsync(payload, ct);
            service = await EnsureTelaReadyAsync(checkpointPath, ct);
            using (var timeout = CancellationTokenSource.CreateLinkedTokenSource(telaLifetime.Token))
            {
                // Let submission return its ID so cancellation can delete the accepted job.
                timeout.CancelAfter(TimeSpan.FromSeconds(30));
                telaJob = await service.SubmitVideoAsync(request, timeout.Token);
            }
            ct.ThrowIfCancellationRequested();
            int? previewSequence = null;
            while (telaJob.Status is TelaJobStatus.Queued or TelaJobStatus.InProgress)
            {
                var queued = telaJob.Status == TelaJobStatus.Queued;
                PostTelaJob(queued ? "queued" : "in_progress", queued ? "任务排队中" : "Tela 正在生成视频");
                if (telaJob.PreviewAvailable && (previewSequence == null || previewSequence != telaJob.PreviewSequence))
                {
                    previewSequence = telaJob.PreviewSequence;
                    await PostTelaPreviewAsync(service, telaJob.Id, ct);
                }
                await Task.Delay(TimeSpan.FromSeconds(1), ct);
                telaJob = await service.GetJobAsync(telaJob.Id, ct);
                ct.ThrowIfCancellationRequested();
            }
            if (telaJob.Status == TelaJobStatus.Cancelled) throw new OperationCanceledException();
            if (telaJob.Status != TelaJobStatus.Completed)
                throw new InvalidOperationException(telaJob.Error ?? "Tela 视频生成失败。");
            PostTelaJob("in_progress", "正在保存 MP4 到输出媒体库…");
            var name = await SaveTelaOutputAsync(service, telaJob.Id, ct);
            var url = MaterialOutput.BuildMediaUrl("output_media/" + name);
            telaOutput = new { type = "tela.output", jobId = telaJob.Id, name, kind = "video", url };
            PostUi(telaOutput);
            PostTelaJob("completed", "视频已写入输出媒体库");
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested || telaJob?.Status == TelaJobStatus.Cancelled)
        {
            if (service != null && telaJob != null && !closing)
            {
                using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(5));
                try { await service.CancelJobAsync(telaJob.Id, timeout.Token); }
                catch (Exception ex) when (ex is HttpRequestException or OperationCanceledException or IOException)
                {
                    AppendLog("Tela 未确认取消，正在停止本次服务：" + ex.Message);
                    await StopTelaServerAsync();
                    PostTelaStatus();
                }
            }
            PostTelaJob("cancelled", "Tela 任务已取消");
        }
        catch (Exception ex)
        {
            var message = ex is OperationCanceledException ? "Tela 提交任务超时。" : ex.Message;
            PostTelaJob("failed", message);
            AppendLog("Tela 视频任务失败：" + message);
        }
        finally { telaRender = null; }
    }

    private async Task PostTelaPreviewAsync(TelaService service, string id, CancellationToken ct)
    {
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(ct);
        timeout.CancelAfter(TimeSpan.FromSeconds(3));
        try
        {
            var bytes = await service.DownloadPreviewAsync(id, timeout.Token);
            if (bytes is { Length: > 0 and <= 2_097_152 })
                PostUi(new { type = "tela.preview", jobId = id, url = "data:image/png;base64," + Convert.ToBase64String(bytes) });
        }
        catch (HttpRequestException) { }
        catch (OperationCanceledException) when (!ct.IsCancellationRequested) { }
    }

    private Task CancelTelaAsync()
    {
        if (telaRender is { IsCancellationRequested: false } render && TelaJobBusy)
        {
            PostTelaJob("cancelling", "正在取消 Tela 任务…");
            render.Cancel();
        }
        return Task.CompletedTask;
    }

    private async Task CheckTelaUpdatesAsync()
    {
        if (telaUpdateBusy || closing) return;
        telaUpdateBusy = true;
        telaUpdateMessage = "正在检查 Tela 官方版本…";
        PostTelaUpdate();
        try
        {
            telaReleaseAssets = await TelaUpdates.ReadReleaseAssetsAsync(TelaReleasesUri, 3, telaLifetime.Token);
            telaUpdateMessage = telaReleaseAssets.Count == 0 ? "没有找到兼容的 Windows x64 发布包" : $"找到 {telaReleaseAssets.Select(item => item.Version).Distinct().Count()} 个可选版本";
        }
        catch (Exception ex) when (!closing) { telaUpdateMessage = "Tela 版本检查失败：" + ex.Message; }
        finally { telaUpdateBusy = false; PostTelaUpdate(); }
    }

    private async Task InstallTelaVersionAsync(JsonElement payload)
    {
        if (telaUpdateBusy || closing) return;
        if (telaRender != null)
        {
            telaUpdateMessage = "请等当前生成任务结束后切换 Tela 版本。";
            PostTelaUpdate();
            return;
        }
        var version = PayloadString(payload, "version");
        var variant = PayloadString(payload, "variant");
        var local = telaInstalledVersions.FirstOrDefault(item => item.Version == version && item.Variant == variant);
        var asset = telaReleaseAssets.FirstOrDefault(item => item.Version == version && item.Variant == variant);
        if (local == null && asset == null)
        {
            telaUpdateMessage = "请先检查更新，再选择要安装的版本和 CUDA 包。";
            PostTelaUpdate();
            return;
        }
        telaUpdateBusy = true;
        telaUpdateMessage = $"正在准备 {version} · {variant}…";
        PostTelaUpdate();
        try
        {
            var installed = local ?? await TelaUpdates.InstallAsync(asset!, runDoctor: false, new Progress<TelaUpdateProgress>(item =>
            {
                if (!telaUpdateBusy || closing) return;
                telaUpdateMessage = item.Message;
                PostTelaUpdate(item.Percent, item.Stage);
            }), telaLifetime.Token);
            await StopTelaServerAsync();
            await TelaUpdates.ActivateAsync(installed, telaLifetime.Token);
            telaUpdateMessage = $"{installed.Version} · {installed.Variant} 已启用";
            telaInstalledVersions = TelaUpdates.ListInstalled();
            PostTelaStatus();
        }
        catch (Exception ex) when (!closing) { telaUpdateMessage = "Tela 安装失败：" + ex.Message; }
        finally { telaUpdateBusy = false; PostTelaUpdate(); }
    }

    private async Task<TelaService> EnsureTelaReadyAsync(string checkpointPath, CancellationToken ct)
    {
        var current = TelaUpdates.ReadCurrent() ?? throw new InvalidOperationException("请先在 Tela 版本管理中安装 Windows x64 发布包。");
        var modelsRoot = ModsLibrary.Root(InstallationRoot);
        var codecArguments = TelaCodecLibrary.GetArguments(modelsRoot);
        if (telaServer is { HasExited: false } && telaService != null &&
            string.Equals(telaBoundCheckpoint, checkpointPath, StringComparison.OrdinalIgnoreCase) &&
            telaBoundCodecArguments.SequenceEqual(codecArguments, StringComparer.OrdinalIgnoreCase))
            return telaService;

        await StopTelaServerAsync();
        ct.ThrowIfCancellationRequested();
        var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();
        var port = ((IPEndPoint)listener.LocalEndpoint).Port;
        listener.Stop();
        var key = Convert.ToHexString(RandomNumberGenerator.GetBytes(32));
        var work = Path.Combine(LauncherPaths.TempRoot(InstallationRoot), "tela");
        CheckTelaPath(work);
        Directory.CreateDirectory(work);
        var info = new ProcessStartInfo(current.Executable)
        {
            WorkingDirectory = current.Directory,
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
        };
        foreach (var argument in new[] { "serve", "--listen", $"127.0.0.1:{port}", "--allow-local-paths", "--start-free",
                     "--idle-unload-seconds", "90", "--models", modelsRoot, "--work-dir", work,
                     "--checkpoint", checkpointPath })
            info.ArgumentList.Add(argument);
        foreach (var argument in codecArguments) info.ArgumentList.Add(argument);
        foreach (var (name, value) in LauncherPaths.ManagedProcessEnvironment(InstallationRoot)) info.Environment[name] = value;
        info.Environment["TELA_API_KEY"] = key;
        info.Environment["TELA_OFFLINE"] = "1";
        info.Environment["TELA_CACHE"] = Path.Combine(LauncherPaths.CacheRoot(InstallationRoot), "tela");
        var process = Process.Start(info) ?? throw new InvalidOperationException("Tela 服务启动失败。");
        process.OutputDataReceived += (_, args) => { if (!closing && args.Data is { Length: > 0 } line) AppendLog("Tela · " + line); };
        process.ErrorDataReceived += (_, args) => { if (!closing && args.Data is { Length: > 0 } line) AppendLog("Tela · " + line); };
        telaServer = process;
        telaBoundCheckpoint = checkpointPath;
        telaBoundCodecArguments = codecArguments;
        process.BeginOutputReadLine();
        process.BeginErrorReadLine();
        telaHttp = new(new HttpClientHandler { UseProxy = false, AllowAutoRedirect = false }) { Timeout = TimeSpan.FromMinutes(2) };
        telaHttp.DefaultRequestHeaders.Authorization = new AuthenticationHeaderValue("Bearer", key);
        telaService = new(telaHttp, new Uri($"http://127.0.0.1:{port}/"));
        var service = telaService;
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(ct);
        timeout.CancelAfter(TimeSpan.FromSeconds(30));
        try
        {
            while (true)
            {
                timeout.Token.ThrowIfCancellationRequested();
                if (telaServer is not { HasExited: false }) throw new InvalidOperationException("Tela 服务已退出，请在控制台查看启动日志。");
                telaStatus = await service.CheckStatusAsync(timeout.Token);
                if (telaStatus.Ready) { PostTelaStatus(); return service; }
                await Task.Delay(350, timeout.Token);
            }
        }
        catch (OperationCanceledException) when (!ct.IsCancellationRequested)
        {
            await StopTelaServerAsync();
            throw new TimeoutException("Tela 服务未能在 30 秒内启动，请在控制台查看日志。");
        }
        catch
        {
            await StopTelaServerAsync();
            throw;
        }
    }

    private async Task<(TelaRenderRequest Request, string CheckpointPath)> BuildTelaRequestAsync(JsonElement payload, CancellationToken ct)
    {
        var modelId = PayloadString(payload, "model");
        if (string.IsNullOrWhiteSpace(modelId)) throw new InvalidDataException("请选择创界模型库中的 Tela 视频模型。");
        var checkpointPath = ValidateTelaModelFile("diffusion_models", modelId);
        var mode = PayloadString(payload, "mode", "full-reference");
        var references = new List<TelaAssetReference>();
        if (mode == "full-reference" && payload.TryGetProperty("referenceAssetIds", out var ids) && ids.ValueKind == JsonValueKind.Array)
        {
            if (ids.GetArrayLength() > 16) throw new InvalidDataException("最多选择 16 个参考素材。");
            foreach (var id in ids.EnumerateArray().Where(item => item.ValueKind == JsonValueKind.String).Select(item => item.GetString()!).Distinct(StringComparer.Ordinal))
                references.Add(await ResolveTelaMaterialAsync(id, TelaAssetRole.Reference, ct));
        }
        TelaAssetReference? first = null;
        TelaAssetReference? last = null;
        var firstId = PayloadString(payload, "firstFrameId");
        var lastId = PayloadString(payload, "lastFrameId");
        if (mode == "first-last-frame" && firstId.Length > 0) first = await ResolveTelaMaterialAsync(firstId, TelaAssetRole.FirstFrame, ct);
        if (mode == "first-last-frame" && lastId.Length > 0) last = await ResolveTelaMaterialAsync(lastId, TelaAssetRole.LastFrame, ct);
        var audioMode = PayloadString(payload, "audioMode", "generate");
        if (audioMode == "forced" && references.Count(item => item.Kind is TelaAssetKind.Audio or TelaAssetKind.Video) != 1)
            throw new InvalidDataException("保留参考音频需要选择一个音频文件或一个有声视频。");
        var secondSteps = TelaInteger(payload, "stage2Steps");
        var latentUpscaler = PayloadString(payload, "latentUpscaler");
        if (secondSteps > 0) _ = ValidateTelaModelFile("latent_upscale_models", latentUpscaler);
        var request = new TelaRenderRequest
        {
            Mode = mode,
            Prompt = PayloadString(payload, "prompt"),
            References = references,
            FirstFrame = first,
            LastFrame = last,
            Model = string.Empty,
            Sampler = PayloadString(payload, "sampler", "euler"),
            AudioMode = audioMode,
            Seconds = payload.TryGetProperty("durationSeconds", out var seconds) && seconds.ValueKind == JsonValueKind.Number && seconds.TryGetDouble(out var duration) ? duration : null,
            Width = TelaInteger(payload, "width"),
            Height = TelaInteger(payload, "height"),
            StageOneSteps = TelaInteger(payload, "stage1Steps"),
            StageTwoSteps = secondSteps == 0 ? null : secondSteps,
            LatentUpscaler = latentUpscaler,
        };
        TelaRequestPolicy.Validate(request);
        return (request, checkpointPath);
    }

    private static int? TelaInteger(JsonElement payload, string key)
        => payload.TryGetProperty(key, out var value) && value.ValueKind == JsonValueKind.Number && value.TryGetInt32(out var number) ? number : null;

    private string ValidateTelaModelFile(string folder, string name)
        => TelaModelLibrary.Resolve(ModsLibrary.Root(InstallationRoot), folder, name);

    private Task<TelaAssetReference> ResolveTelaMaterialAsync(string id, TelaAssetRole role, CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        if (id.StartsWith("media:", StringComparison.Ordinal) || id.StartsWith("output:", StringComparison.Ordinal))
        {
            var output = id.StartsWith("output:", StringComparison.Ordinal);
            var relative = id[(output ? 7 : 6)..].Replace('/', Path.DirectorySeparatorChar);
            var root = Path.GetFullPath(output ? LauncherPaths.OutputMediaRoot(InstallationRoot) : LauncherPaths.MediaLibraryRoot(InstallationRoot));
            if (Path.IsPathRooted(relative) || relative.Contains(':')) throw new InvalidDataException("Tela 素材路径无效。");
            var mediaPath = Path.GetFullPath(Path.Combine(root, relative));
            if (!mediaPath.StartsWith(root + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) || !File.Exists(mediaPath))
                throw new InvalidDataException("Tela 媒体素材不存在，请刷新素材库后重试。");
            CheckTelaPath(mediaPath);
            var kind = TelaMediaKind(mediaPath) ?? throw new InvalidDataException("Tela 素材类型不受支持。");
            if (mediaPath.EndsWith(".tela-cover.jpg", StringComparison.OrdinalIgnoreCase) || (output && kind != TelaAssetKind.Video))
                throw new InvalidDataException("Tela 素材类型不受支持。");
            return Task.FromResult(new TelaAssetReference { Id = id, Name = Path.GetFileName(mediaPath), Kind = kind, Role = role, Path = mediaPath });
        }
        var material = MaterialLibrary.ReadRaw().Materials.SingleOrDefault(item => item.Id == id)
            ?? throw new InvalidDataException("Tela 参考素材不存在，请刷新素材库后重试。");
        if (string.IsNullOrWhiteSpace(material.Cover)) throw new InvalidDataException("Tela 参考素材缺少可用图片文件。");
        var path = MaterialLibrary.ResolveLibraryPath(material.Cover);
        if (!File.Exists(path)) throw new FileNotFoundException("Tela 参考图片已移除，请刷新素材库。", path);
        return Task.FromResult(new TelaAssetReference { Id = material.Id, Name = material.Name, Kind = TelaAssetKind.Image, Role = role, Path = path });
    }

    private async Task<string> SaveTelaOutputAsync(TelaService service, string jobId, CancellationToken ct)
    {
        var root = LauncherPaths.OutputMediaRoot(InstallationRoot);
        CheckTelaPath(root);
        Directory.CreateDirectory(root);
        var name = $"tela_{DateTime.Now:yyyyMMdd_HHmmss}_{Guid.NewGuid().ToString("N")[..8]}.mp4";
        var path = Path.Combine(root, name);
        var temporary = path + ".part";
        try
        {
            await using (var stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None, 65536, FileOptions.Asynchronous))
            {
                await service.DownloadVideoAsync(jobId, stream, ct);
                if (stream.Length == 0) throw new InvalidDataException("Tela 返回了空视频文件。");
            }
            ct.ThrowIfCancellationRequested();
            File.Move(temporary, path);
            return name;
        }
        finally { if (File.Exists(temporary)) File.Delete(temporary); }
    }

    private object TelaSnapshot()
    {
        var current = TelaUpdates.ReadCurrent();
        return new { installed = current != null, available = telaStatus.Healthy, ready = telaStatus.Ready,
            version = current?.Version ?? "", variant = current?.Variant ?? "", message = TelaStatusText(current),
            busy = TelaJobBusy, jobId = telaJob?.Id, jobStatus = telaJobStatus, jobMessage = telaJobMessage,
            progress = telaJob?.Progress ?? 0, updateMessage = telaUpdateMessage, updateBusy = telaUpdateBusy,
            assets = TelaReleaseOptions(), models = telaModels, output = telaOutput };
    }

    private bool TelaJobBusy => telaJobStatus is "submitting" or "queued" or "in_progress" or "cancelling";
    private string TelaStatusText(TelaManagedVersion? current)
        => telaStatus.Ready ? "Tela 服务已就绪" : telaStatus.Healthy ? "Tela 服务正在启动" : current != null ? "Tela 已安装，生成时启动" : "Tela 尚未安装";

    private object[] TelaReleaseOptions() => telaInstalledVersions.Select(item => new { item.Version, item.Variant, Size = (long?)null, Local = true })
        .Concat(telaReleaseAssets.Select(item => new { item.Version, item.Variant, item.Size, Local = false }))
        .DistinctBy(item => (item.Version, item.Variant)).Cast<object>().ToArray();

    private void PostTelaStatus()
    {
        if (closing) return;
        var current = TelaUpdates.ReadCurrent();
        PostUi(new { type = "tela.status", installed = current != null, available = telaStatus.Healthy, ready = telaStatus.Ready,
            version = current?.Version ?? "", variant = current?.Variant ?? "", message = TelaStatusText(current), busy = TelaJobBusy, assets = TelaReleaseOptions() });
    }

    private void PostTelaJob(string state, string message)
    {
        telaJobStatus = state;
        telaJobMessage = message;
        if (!closing) PostUi(new { type = "tela.job", id = telaJob?.Id, status = state, progress = telaJob?.Progress ?? 0, message });
    }

    private void PostTelaUpdate(double? percent = null, string? stage = null)
    {
        if (closing) return;
        var current = TelaUpdates.ReadCurrent();
        PostUi(new { type = "tela.update", message = telaUpdateMessage, busy = telaUpdateBusy, percent, stage,
            version = current?.Version ?? "", variant = current?.Variant ?? "", assets = TelaReleaseOptions() });
    }

    private async Task StopTelaServerAsync()
    {
        var process = telaServer;
        telaServer = null;
        telaBoundCheckpoint = null;
        telaBoundCodecArguments = [];
        telaService = null;
        telaHttp?.Dispose();
        telaHttp = null;
        telaStatus = new(false, false, "Tela 尚未启动");
        if (process == null) return;
        using (process)
        {
            try
            {
                if (process.HasExited) return;
                process.Kill(entireProcessTree: true);
                await process.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(5));
            }
            catch (Exception ex) when (ex is InvalidOperationException or TimeoutException or System.ComponentModel.Win32Exception)
            { AppendLog("停止 Tela 服务失败：" + ex.Message); }
        }
    }
}
