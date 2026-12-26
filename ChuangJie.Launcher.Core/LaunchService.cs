using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed class LaunchMissingDependencyException(string message,string outputTail) : InvalidOperationException(message)
{
    public string OutputTail {get;}=outputTail;
}

public sealed class LaunchService(IProcessRunner runner) : IAsyncDisposable
{
    // Kept in the service contract for callers; long-running children are owned here.
    private readonly IProcessRunner runnerContract = runner ?? throw new ArgumentNullException(nameof(runner));
    private readonly SemaphoreSlim gate = new(1, 1);
    private Process? process;
    private CancellationTokenSource? lifetime;
    private Task? outputPump;
    public event Action<string>? Log;
    public event Action<LaunchStatus>? StatusChanged;
    public LaunchStatus Status { get; private set; } = new(LaunchState.Stopped, "未运行");
    private void Set(LaunchState state, string message, Uri? uri = null)
    { int? pid = null; try { if(process is {HasExited:false})pid=process.Id; } catch(InvalidOperationException) { } Status = new(state, message, pid, uri); StatusChanged?.Invoke(Status); }
    public static IReadOnlyList<string> BuildArguments(EnvironmentProfile profile)
    {
        var o = profile.Launch;
        if (o.Port is < 1 or > 65535) throw new ArgumentOutOfRangeException(nameof(o.Port), "端口必须为 1–65535");
        if (!IPAddress.TryParse(o.Host, out _)) throw new ArgumentException("监听地址必须为有效 IPv4 或 IPv6 地址");
        var args = new List<string> { "-u", "main.py", "--disable-auto-launch", "--listen", o.Host, "--port", o.Port.ToString() };
        if (o.Device == "cpu") args.Add("--cpu");
        else if (o.Device == "directml") args.Add("--directml");
        else if (o.Device.StartsWith("cuda:", StringComparison.Ordinal)) { args.Add("--cuda-device"); args.Add(o.Device[5..]); }
        if (o.VramMode is "highvram" or "normalvram" or "lowvram" or "novram") args.Add("--" + o.VramMode);
        if (o.Attention is "pytorch" or "split" or "quad" or "sage" or "flash") args.Add(o.Attention switch { "pytorch" => "--use-pytorch-cross-attention", "split" => "--use-split-cross-attention", "quad" => "--use-quad-cross-attention", "sage" => "--use-sage-attention", _ => "--use-flash-attention" });
        else if (o.Attention == "disable-xformers") args.Add("--disable-xformers");
        if (o.Precision is "fp32" or "fp16") args.Add("--force-" + o.Precision);
        if (o.PreviewMethod is "none" or "auto" or "latent2rgb" or "taesd") { args.Add("--preview-method"); args.Add(o.PreviewMethod); }
        if (o.DisableCustomNodes) args.Add("--disable-all-custom-nodes");
        if (o.EnableCors) args.Add("--enable-cors-header");
        if (o.DisableCudaMalloc) args.Add("--disable-cuda-malloc");
        if (o.DisableSmartMemory) args.Add("--disable-smart-memory");
        if (o.Deterministic) args.Add("--deterministic");
        if (o.VaePrecision is "fp16" or "fp32" or "bf16") args.Add("--" + o.VaePrecision + "-vae");
        if (o.UnetPrecision is "fp16" or "fp32" or "bf16" or "fp8_e4m3fn" or "fp8_e5m2") args.Add("--" + o.UnetPrecision + "-unet");
        foreach (var (flag, value) in new[] { ("--extra-model-paths-config",o.ExtraModelPaths), ("--input-directory",o.InputDirectory), ("--output-directory",o.OutputDirectory), ("--temp-directory",o.TempDirectory) }) if (!string.IsNullOrWhiteSpace(value)) { args.Add(flag); args.Add(value); }
        args.AddRange(o.ExtraArguments); return args;
    }
    public static bool RequiresSageAttention(EnvironmentProfile profile)=>BuildArguments(profile).Contains("--use-sage-attention");
    public async Task StartAsync(EnvironmentProfile profile, NetworkSettings network, string? managedRoot = null, CancellationToken ct = default,
        IProgress<DownloadProgress>? progress = null)
    {
        await gate.WaitAsync(ct);
        try
        {
            if (process is { HasExited: false }) throw new InvalidOperationException("此启动器的 ComfyUI 已在运行");
            if (!File.Exists(profile.PythonPath)) throw new FileNotFoundException("找不到 Python 解释器", profile.PythonPath);
            if (!File.Exists(Path.Combine(profile.ComfyPath,"main.py"))) throw new FileNotFoundException("找不到 ComfyUI/main.py");
            var args = BuildArguments(profile);
            try
            {
                var bind = new TcpListener(IPAddress.Parse(profile.Launch.Host), profile.Launch.Port); bind.Start(); bind.Stop();
            }
            catch (SocketException ex) { throw new InvalidOperationException($"端口 {profile.Launch.Port} 已被占用，请先停止占用进程或更换端口。", ex); }
            SageAttentionState? attention=null;
            if(RequiresSageAttention(profile)&&!string.IsNullOrWhiteSpace(managedRoot))
            {
                try{attention=new SageAttentionService(runnerContract,managedRoot).GetCached(profile,line=>Log?.Invoke(line));}
                catch(Exception ex){Log?.Invoke("读取已安装的 SageAttention 组件失败，将由 ComfyUI 启动结果决定是否提示安装："+ex.Message);}
            }
            lifetime?.Dispose(); lifetime = CancellationTokenSource.CreateLinkedTokenSource(ct);
            process?.Dispose();
            var childEnvironment=NetworkEnvironment.Build(network);
            if(network.Mirrors!=null)
            {
                var hub=(await MirrorRoutes.OrderAsync(network,"models",ct))[0];
                var privateAccess=new[]{"HF_TOKEN","HUGGING_FACE_HUB_TOKEN","HUGGINGFACE_TOKEN"}
                    .Any(name=>!string.IsNullOrEmpty(Environment.GetEnvironmentVariable(name)));
                childEnvironment["HF_ENDPOINT"]=privateAccess?"https://huggingface.co":hub.Url;
                if(!privateAccess && hub.Key!="official")childEnvironment["HF_HUB_DISABLE_IMPLICIT_TOKEN"]="1";
            }
            if(managedRoot!=null)foreach(var (key,value) in LauncherPaths.ManagedProcessEnvironment(managedRoot))childEnvironment[key]=value;
            if(managedRoot!=null)
            {
                // The material node reads the authoritative launcher library directly.
                // Keep the path in the child environment so generated ComfyUI packages
                // do not need to infer a sibling installation directory.
                childEnvironment["CHUANGJIE_INSTALLATION_ROOT"]=Path.GetFullPath(managedRoot);
                childEnvironment["CHUANGJIE_MATERIALS_ROOT"]=LauncherPaths.MaterialsRoot(managedRoot);
                childEnvironment["CHUANGJIE_IMAGE_LIBRARY"]=LauncherPaths.ImageLibraryRoot(managedRoot);
            }
            if(attention!=null)
            {
                try{foreach(var (key,value) in SageAttentionService.EnvironmentFor(attention))childEnvironment[key]=value;}
                catch(Exception ex){Log?.Invoke("已安装的 SageAttention 组件校验失败，将由 ComfyUI 启动结果决定是否提示修复："+ex.Message);}
            }
            process = new Process { StartInfo = ProcessRunner.StartInfo(new(profile.PythonPath,args,profile.ComfyPath,childEnvironment)) };
            var owned = process; Set(LaunchState.Starting, "正在启动…");
            Log?.Invoke($"Python：{profile.PythonPath}\n工作目录：{profile.ComfyPath}\n参数：{string.Join(" ",args.Select(a => a.Contains(' ') ? '"'+a+'"' : a))}");
            try
            {
                // Publish the PID before releasing the same OS lock used by offline writes.
                // Keeping it after Start would block the plugin's own lifetime lease.
                using(await LoraEnvironmentLease.AcquireAsync(profile.ComfyPath,ct))owned.Start();
                var output=new StringBuilder();var outputGate=new object();
                async Task Pump(StreamReader r)
                {
                    while(await r.ReadLineAsync() is { } line)
                    {
                        lock(outputGate){output.AppendLine(line);if(output.Length>64*1024)output.Remove(0,output.Length-64*1024);}
                        Log?.Invoke(line);
                    }
                }
                outputPump = Task.WhenAll(Pump(owned.StandardOutput),Pump(owned.StandardError));
                var host = profile.Launch.Host is "0.0.0.0" or "::" ? "127.0.0.1" : profile.Launch.Host;
                var address = new UriBuilder("http",host,profile.Launch.Port).Uri;
                using var client = new HttpClient(new HttpClientHandler { UseProxy = false }) { Timeout = TimeSpan.FromSeconds(2) };
                using var timeout = CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token); timeout.CancelAfter(TimeSpan.FromMinutes(3));
                while (true)
                {
                    timeout.Token.ThrowIfCancellationRequested();
                    if (owned.HasExited)
                    {
                        try{await outputPump.WaitAsync(TimeSpan.FromSeconds(2),ct);}catch(TimeoutException){}
                        string captured;lock(outputGate)captured=output.ToString();
                        var tail=Tail(captured);
                        if(RequiresSageAttention(profile)&&LooksLikeMissingSageAttention(captured))
                            throw new LaunchMissingDependencyException("ComfyUI 启动失败：缺少 SageAttention / Triton 依赖。",tail);
                        throw new InvalidOperationException($"ComfyUI 启动失败，退出码 {owned.ExitCode}，请查看控制台日志。"+(tail.Length==0?"":$"\n最近输出：\n{tail}"));
                    }
                    try
                    {
                        using var response = await client.GetAsync(new Uri(address,"system_stats"), timeout.Token);
                        if (response.IsSuccessStatusCode)
                        {
                            using var json = JsonDocument.Parse(await response.Content.ReadAsStringAsync(timeout.Token));
                            if (json.RootElement.TryGetProperty("system",out _) && !owned.HasExited) break;
                        }
                    }
                    catch (Exception ex) when (ex is HttpRequestException or JsonException or TaskCanceledException && !timeout.IsCancellationRequested) { }
                    await Task.Delay(250, timeout.Token);
                }
                Set(LaunchState.Running,"运行中",address); _ = ObserveExitAsync(owned);
            }
            catch (Exception ex)
            {
                ProcessRunner.KillOwned(owned);
                try { await owned.WaitForExitAsync(); } catch(InvalidOperationException) { }
                Set(LaunchState.Failed,ex is OperationCanceledException ? "启动已取消或超时" : ex.Message); throw;
            }
        }
        finally { gate.Release(); }
    }
    private async Task ObserveExitAsync(Process owned)
    {
        try
        {
            await owned.WaitForExitAsync(); if (outputPump != null) await outputPump;
            if (ReferenceEquals(process,owned) && Status.State == LaunchState.Running) Set(LaunchState.Failed,$"ComfyUI 已退出（{owned.ExitCode}）");
        }
        catch (ObjectDisposedException) { }
    }
    public async Task StopAsync(CancellationToken ct = default)
    {
        lifetime?.Cancel(); await gate.WaitAsync(ct);
        try
        {
            if (process is { HasExited: false } owned)
            {
                Set(LaunchState.Stopping,"正在停止…"); ProcessRunner.KillOwned(owned); await owned.WaitForExitAsync(ct); if (outputPump != null) await outputPump;
            }
            Set(LaunchState.Stopped,"未运行");
        }
        finally { gate.Release(); }
    }
    public async ValueTask DisposeAsync() { await StopAsync(); process?.Dispose(); lifetime?.Dispose(); gate.Dispose(); }

    public static bool LooksLikeMissingSageAttention(string output)
    {
        foreach(var line in output.Split(['\r','\n'],StringSplitOptions.RemoveEmptyEntries))
        {
            var text=line.ToLowerInvariant();
            if(!text.Contains("sageattention")&&!text.Contains("triton"))continue;
            if(text.Contains("modulenotfounderror")||text.Contains("no module named")||
                text.Contains("not installed")||text.Contains("must be installed")||text.Contains("not available")||text.Contains("missing dependency")||
                text.Contains("无法导入")||text.Contains("缺少")||
                text.Contains("could not import")||text.Contains("cannot import")||text.Contains("failed to import")||
                text.Contains("import failed")||text.Contains("import error"))return true;
        }
        return false;
    }

    private static string Tail(string output,int maxLines=24,int maxChars=6000)
    {
        var text=output.Trim();
        if(text.Length==0)return "";
        var lines=text.Split(['\r','\n'],StringSplitOptions.RemoveEmptyEntries);
        var tail=string.Join(Environment.NewLine,lines.TakeLast(maxLines));
        return tail.Length<=maxChars?tail:tail[^maxChars..];
    }
}
