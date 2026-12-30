using System.Collections;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ChuangJie.Launcher.Core;

public record SageAttentionState
{
    public string ProfileId {get;init;}="";
    public string PythonPath {get;init;}="";
    public bool Available {get;init;}
    public bool Unsupported {get;init;}
    public string Version {get;init;}="";
    public string TritonVersion {get;init;}="";
    public string Error {get;init;}="";
    public string Message {get;init;}="";
    public string? OverlayPath {get;init;}
}

/// <summary>Installs only verified Sage/Triton wheels in a side-by-side overlay. Never mutates the selected venv.</summary>
public sealed class SageAttentionService(IProcessRunner runner,string root,HttpClient? client=null)
{
    private readonly bool nativeDownloads;

    public SageAttentionService(IProcessRunner runner,string root,HttpClient? client,bool nativeDownloads) : this(runner,root,client)=>this.nativeDownloads=nativeDownloads;

    private readonly string installationRoot=Path.GetFullPath(root);
    private static readonly JsonSerializerOptions JsonOptions=new(){PropertyNameCaseInsensitive=true};
    private sealed record Identity(string PythonPath,string RealPythonPath,string Prefix,string PythonTag,string Platform,string TorchVersion,string CudaRuntime,string[] Caps);
    private sealed record Receipt(int Schema,string ProfileId,string PythonPath,string Fingerprint,string Directory,string Version,string TritonVersion,Dictionary<string,string> Files);
    private sealed record Inspection(SageAttentionState State,Identity? Identity,string? Bucket,string? Fingerprint);

    private const string DetectScript="""
        import sys, os, json, sysconfig, importlib.metadata as md
        import torch
        version = md.version('torch')
        assert version == str(torch.__version__), 'torch metadata and runtime versions differ'
        caps = []
        if torch.cuda.is_available():
            caps = ['%d.%d' % torch.cuda.get_device_capability(i) for i in range(torch.cuda.device_count())]
        print('CJ_SAGE_DETECT:' + json.dumps(dict(python_path=os.path.abspath(sys.executable), real_python_path=os.path.realpath(sys.executable),
            prefix=sys.prefix, python_tag='cp%d%d%s' % (sys.version_info.major, sys.version_info.minor, 't' if sysconfig.get_config_var('Py_GIL_DISABLED') else ''),
            platform=sysconfig.get_platform(), torch_version=version, cuda_runtime=torch.version.cuda or '', caps=caps), ensure_ascii=True))
        """;

    private const string ProbeScript="""
        import sys, os, json, traceback
        overlay = sys.argv[1]
        if overlay:
            sys.path.insert(0, overlay)
        result = dict(available=False, version='', triton_version='', error='', gpu_tested=False, tested_devices=0,
                      max_error=0.0, torch_version='', sage_path='', triton_path='')
        try:
            import torch, importlib.metadata as md
            result['torch_version'] = str(torch.__version__)
            assert result['torch_version'] == sys.argv[2], 'torch changed during Sage preparation'
            try:
                result['version'] = md.version('sageattention')
            except md.PackageNotFoundError:
                pass
            try:
                result['triton_version'] = md.version('triton-windows')
            except md.PackageNotFoundError:
                try:
                    result['triton_version'] = md.version('triton')
                except md.PackageNotFoundError:
                    pass
            import sageattention, triton
            from sageattention import sageattn
            result['sage_path'] = os.path.realpath(sageattention.__file__)
            result['triton_path'] = os.path.realpath(triton.__file__)
            if overlay:
                for path in (result['sage_path'], result['triton_path']):
                    assert os.path.commonpath((os.path.realpath(overlay), path)) == os.path.realpath(overlay), 'Sage/Triton did not load from prepared overlay'
            assert torch.cuda.is_available() and torch.cuda.device_count() > 0, 'No usable CUDA GPU'
            expected = json.loads(sys.argv[3])
            actual = ['%d.%d' % torch.cuda.get_device_capability(i) for i in range(torch.cuda.device_count())]
            assert actual == expected, 'GPU capabilities changed during Sage preparation'
            from torch.nn.attention import sdpa_kernel, SDPBackend
            with torch.inference_mode():
                for device in range(torch.cuda.device_count()):
                    with torch.cuda.device(device):
                        generator = torch.Generator(device='cuda').manual_seed(321 + device)
                        q, k, v = [torch.randn((1, 2, 128, 64), dtype=torch.float16, device='cuda', generator=generator) for _ in range(3)]
                        output = sageattn(q, k, v, tensor_layout="HND", is_causal=False)
                        torch.cuda.synchronize(device)
                        assert output.shape == q.shape, 'Sage output shape mismatch'
                        assert bool(torch.isfinite(output).all().item()), 'Sage output contains NaN/Inf'
                        with sdpa_kernel(backends=[SDPBackend.MATH]):
                            reference = torch.nn.functional.scaled_dot_product_attention(q.float(), k.float(), v.float(), is_causal=False)
                        delta = output.float() - reference
                        error = delta.abs().max().item()
                        relative_rmse = (delta.square().mean().sqrt() / reference.square().mean().sqrt().clamp_min(1e-6)).item()
                        assert error <= 0.15 and relative_rmse <= 0.05, 'Sage SDPA accuracy failed: max=%s, relative_rmse=%s' % (error, relative_rmse)
                        torch.cuda.synchronize(device)
                        result['max_error'] = max(result['max_error'], error)
                        result['tested_devices'] += 1
            result['gpu_tested'] = True
            result['available'] = True
        except Exception:
            result['error'] = traceback.format_exc(limit=8)
        print('CJ_SAGE_PROBE:' + json.dumps(result, ensure_ascii=True))
        """;

    public async Task<SageAttentionState> CheckAsync(EnvironmentProfile p,CancellationToken ct=default)
        =>(await Inspect(Snapshot(p),new(),null,ct)).State;

    public SageAttentionState? GetCached(EnvironmentProfile p,Action<string>? log=null)
    {
        p=Snapshot(p);var attentionRoot=Path.Combine(LauncherPaths.ToolsRoot(installationRoot),"attention");
        if(!Directory.Exists(attentionRoot))return null;
        foreach(var bucket in Directory.EnumerateDirectories(attentionRoot))
        {
            if(!Regex.IsMatch(Path.GetFileName(bucket),@"\A[0-9a-f]{64}\z",RegexOptions.IgnoreCase))continue;
            var current=Path.Combine(bucket,"current.json");if(!File.Exists(current))continue;
            try
            {
                SafeExistingPath(current);var receipt=ReadReceipt(current);
                if(receipt.Schema!=1||receipt.ProfileId!=p.Id||!SamePath(receipt.PythonPath,p.PythonPath)||receipt.Version.Length==0||receipt.TritonVersion.Length==0)continue;
                var candidate=Path.Combine(bucket,receipt.Directory,"site-packages");var layout=Layout(candidate);
                if(!SamePath(layout.Bucket,bucket)||layout.Id!=receipt.Directory)continue;
                var prepared=ReadReceipt(Path.Combine(bucket,receipt.Directory,"receipt.json"));
                if(JsonSerializer.Serialize(prepared)!=JsonSerializer.Serialize(receipt))continue;
                VerifyManifest(candidate,receipt.Files);
                return new SageAttentionState{ProfileId=p.Id,PythonPath=p.PythonPath,Available=true,Version=receipt.Version,
                    TritonVersion=receipt.TritonVersion,OverlayPath=candidate,Message="复用已安装的 SageAttention / Triton 组件"};
            }
            catch(Exception ex)when(ex is IOException or UnauthorizedAccessException or JsonException or ArgumentException or InvalidDataException)
            {log?.Invoke("忽略不可用的 SageAttention 缓存："+bucket+"；"+ex.Message);}
        }
        return null;
    }

    public async Task<SageAttentionState> EnsureAsync(EnvironmentProfile p,NetworkSettings n,Action<string>? log=null,
        IProgress<DownloadProgress>? progress=null,CancellationToken ct=default)
    {
        ct.ThrowIfCancellationRequested();p=Snapshot(p);n=n with{};
        var inspected=await Inspect(p,n,log,ct);
        if(inspected.State.Available||inspected.Identity==null||inspected.Identity.Caps.Length==0||inspected.Identity.CudaRuntime.Length==0)return inspected.State;
        try
        {
            using var handler=client==null?new HttpClientHandler():null;
            if(handler!=null&&!string.IsNullOrWhiteSpace(n.ProxyAddress))handler.Proxy=new WebProxy(n.ProxyAddress);
            using var owned=handler==null?null:new HttpClient(handler){Timeout=Timeout.InfiniteTimeSpan};var http=client??owned!;
            using var deadline=CancellationTokenSource.CreateLinkedTokenSource(ct);deadline.CancelAfter(TimeSpan.FromMinutes(20));
            var identity=inspected.Identity;
            log?.Invoke("准备 SageAttention 独立旁路依赖；保留当前 Python 和 PyTorch");
            var wheels=await new SageAttentionCatalog(http).GetAsync(identity.PythonTag,identity.TorchVersion,identity.CudaRuntime,identity.Caps,deadline.Token);
            var wheelArray=wheels.ToArray();ValidateWheels(wheelArray);
            var bucket=inspected.Bucket!;SafeDirectory(bucket);
            var id=Guid.NewGuid().ToString("N");var staging=Path.Combine(bucket,id);
            if(Directory.Exists(staging)||File.Exists(staging))throw new IOException("旁路准备目录已存在，拒绝覆盖");
            Directory.CreateDirectory(staging);var overlay=Path.Combine(staging,"site-packages");Directory.CreateDirectory(overlay);
            var downloads=Path.Combine(staging,"downloads");Directory.CreateDirectory(downloads);
            var localWheels=new List<string>();
            foreach(var wheel in wheelArray)
            {
                deadline.Token.ThrowIfCancellationRequested();var destination=Path.Combine(downloads,wheel.Name);
                deadline.CancelAfter(Timeout.InfiniteTimeSpan);
                log?.Invoke("下载并校验 "+wheel.Name);
                await new DownloadService(client,nativeDownloads,network:n).DownloadAsync(new Uri(wheel.Url),destination,progress,wheel.Sha256,ct);localWheels.Add(destination);
            }
            deadline.CancelAfter(TimeSpan.FromMinutes(20));
            var args=new List<string>{"-m","pip","install","--disable-pip-version-check","--no-input","--no-deps","--no-index","--no-compile","--target",overlay};args.AddRange(localWheels);
            await Run(p,args,n,log,progress,TimeSpan.FromMinutes(10),deadline.Token);
            ValidateOverlayTree(overlay);
            var tested=await Probe(p,identity,overlay,n,log,deadline.Token);
            if(!tested.Available)throw new InvalidOperationException(tested.Error);
            // Detect again immediately before activation: a concurrent Python/torch/GPU change invalidates this candidate.
            var latest=await Detect(p,n,log,deadline.Token);
            if(Fingerprint(p,latest)!=inspected.Fingerprint)throw new InvalidOperationException("Python / PyTorch / CUDA / GPU 条件已变化，候选旁路未激活，请重试");
            var files=await Manifest(overlay,deadline.Token);
            var receipt=new Receipt(1,p.Id,p.PythonPath,inspected.Fingerprint!,id,tested.Version,tested.TritonVersion,files);
            await AtomicWrite(Path.Combine(staging,"receipt.json"),receipt,deadline.Token,false);
            await AtomicWrite(Path.Combine(bucket,"current.json"),receipt,deadline.Token,true);
            return tested with{Message="SageAttention / Triton 已在独立目录安装并通过逐卡 GPU 运算与 SDPA 精度检查"};
        }
        catch(OperationCanceledException)when(ct.IsCancellationRequested){throw;}
        catch(Exception ex)
        {
            var reason=ex is OperationCanceledException?"SageAttention 准备超时":ex.Message;
            log?.Invoke(ex.ToString());
            log?.Invoke(reason);
            return inspected.State with{Available=false,Unsupported=ex is NotSupportedException,OverlayPath=null,Error=Join(inspected.State.Error,reason),Message="SageAttention 准备失败；原环境与此前旁路记录保持不变"};
        }
    }

    public static Dictionary<string,string?> EnvironmentFor(SageAttentionState state)
    {
        if(!state.Available)throw new InvalidOperationException("SageAttention 尚未通过 GPU 验收，不能创建启动环境");
        var env=CleanEnvironment();env["PYTHONPATH"]=null;
        // ComfyUI imports its own sibling packages from main.py's directory.
        // Probes use -I; the real child must retain Python's script-directory lookup.
        env["PYTHONSAFEPATH"]=null;
        env.Remove("PIP_CACHE_DIR");
        if(state.Available&&state.OverlayPath!=null)
        {
            var (overlay,bucket,id)=Layout(state.OverlayPath);
            var receipt=ReadReceipt(Path.Combine(bucket,id,"receipt.json"));
            if(receipt.Schema!=1||receipt.Directory!=id||receipt.ProfileId!=state.ProfileId||!SamePath(receipt.PythonPath,state.PythonPath)||
                receipt.Version!=state.Version||receipt.TritonVersion!=state.TritonVersion)throw new InvalidDataException("旁路状态与已验收元信息不匹配");
            VerifyManifest(overlay,receipt.Files);env["PYTHONPATH"]=overlay;
        }
        // No cache variables here: LaunchService merges its managed caches before this dictionary.
        return env;
    }

    private async Task<Inspection> Inspect(EnvironmentProfile p,NetworkSettings network,Action<string>? log,CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();var state=new SageAttentionState{ProfileId=p.Id,PythonPath=p.PythonPath};Identity? identity=null;string? bucket=null;string? fingerprint=null;
        try
        {
            identity=await Detect(p,network,log,ct);fingerprint=Fingerprint(p,identity);
            var key=Hex(Encoding.UTF8.GetBytes(p.Id+"\n"+Path.GetFullPath(p.PythonPath)+"\n"+identity.RealPythonPath));
            bucket=Path.Combine(LauncherPaths.ToolsRoot(installationRoot),"attention",key);
            if(identity.Caps.Length==0||identity.CudaRuntime.Length==0)return new(state with{Unsupported=true,Error="未检测到可用 CUDA GPU；SageAttention 需要兼容的 NVIDIA 显卡",Message="当前环境不能启用 SageAttention"},identity,bucket,fingerprint);
            string? overlay=null;string metadataError="";var current=Path.Combine(bucket,"current.json");
            try
            {
                if(File.Exists(current))
                {
                    SafeExistingPath(current);var receipt=ReadReceipt(current);
                    if(receipt.Schema!=1||receipt.ProfileId!=p.Id||!SamePath(receipt.PythonPath,p.PythonPath))throw new InvalidDataException("旁路元信息不属于当前环境");
                    if(receipt.Fingerprint!=fingerprint)metadataError="原旁路与当前解释器 / PyTorch / CUDA / GPU 指纹不符";
                    else
                    {
                        var candidate=Path.Combine(bucket,receipt.Directory,"site-packages");var layout=Layout(candidate);
                        if(!SamePath(layout.Bucket,bucket)||layout.Id!=receipt.Directory)throw new InvalidDataException("旁路元信息路径越界");
                        var prepared=ReadReceipt(Path.Combine(bucket,receipt.Directory,"receipt.json"));
                        if(JsonSerializer.Serialize(prepared)!=JsonSerializer.Serialize(receipt))throw new InvalidDataException("旁路激活记录与验收元信息不匹配");
                        VerifyManifest(candidate,receipt.Files);overlay=candidate;
                    }
                }
            }
            catch(Exception ex)when(ex is IOException or UnauthorizedAccessException or JsonException or ArgumentException)
            {metadataError="旁路元信息无效："+ex.Message;}
            state=await Probe(p,identity,overlay,network,log,ct);
            if(!state.Available&&metadataError.Length>0)state=state with{Error=Join(metadataError,state.Error)};
            return new(state,identity,bucket,fingerprint);
        }
        catch(OperationCanceledException)when(ct.IsCancellationRequested){throw;}
        catch(Exception ex){log?.Invoke(ex.ToString());return new(state with{Available=false,Error=ex.Message,Message="SageAttention 检测失败"},identity,bucket,fingerprint);}
    }
    private async Task<Identity> Detect(EnvironmentProfile p,NetworkSettings network,Action<string>? log,CancellationToken ct)
    {
        var result=await Run(p,["-I","-B","-c",DetectScript],network,log,null,TimeSpan.FromMinutes(2),ct);
        using var doc=Parse(result.StandardOutput,"CJ_SAGE_DETECT:");var j=doc.RootElement;
        string Read(string name)=>j.GetProperty(name).GetString()??"";
        var identity=new Identity(Read("python_path"),Read("real_python_path"),Read("prefix"),Read("python_tag"),Read("platform"),Read("torch_version"),Read("cuda_runtime"),j.GetProperty("caps").EnumerateArray().Select(x=>x.GetString()??"").ToArray());
        if(!Path.IsPathFullyQualified(identity.PythonPath)||!Path.IsPathFullyQualified(identity.RealPythonPath)||identity.PythonTag.Length==0||identity.TorchVersion.Length==0||identity.Caps.Any(x=>!Regex.IsMatch(x,@"\A\d+\.\d+\z")))
            throw new InvalidDataException("SageAttention 环境检测返回了无效的实际解释器或兼容条件");
        if(!SamePath(identity.PythonPath,p.PythonPath))throw new InvalidDataException("实际运行的 Python 与所选环境路径不一致");return identity;
    }
    private async Task<SageAttentionState> Probe(EnvironmentProfile p,Identity identity,string? overlay,NetworkSettings network,Action<string>? log,CancellationToken ct)
    {
        var result=await Run(p,["-I","-B","-c",ProbeScript,overlay??"",identity.TorchVersion,JsonSerializer.Serialize(identity.Caps)],network,log,null,TimeSpan.FromMinutes(8),ct);
        using var doc=Parse(result.StandardOutput,"CJ_SAGE_PROBE:");var j=doc.RootElement;
        var version=j.GetProperty("version").GetString()??"";var triton=j.GetProperty("triton_version").GetString()??"";var error=j.GetProperty("error").GetString()??"";
        var available=j.GetProperty("available").GetBoolean()&&j.GetProperty("gpu_tested").GetBoolean()&&j.GetProperty("tested_devices").GetInt32()==identity.Caps.Length&&identity.Caps.Length>0&&
            version.Length>0&&triton.Length>0&&j.GetProperty("torch_version").GetString()==identity.TorchVersion&&j.GetProperty("max_error").GetDouble() is >=0 and <=0.15;
        if(available&&overlay!=null)
        {
            foreach(var name in new[]{"sage_path","triton_path"})
            {var path=j.GetProperty(name).GetString()??"";if(!Within(path,overlay))throw new InvalidDataException("SageAttention / Triton 未从准备的旁路目录加载");SafeExistingPath(path);}
        }
        if(!available&&error.Length==0)error="未完成全部显卡的真实 SageAttention GPU 运算与精度验收";
        if(error.Length>0)log?.Invoke(error);
        return new(){ProfileId=p.Id,PythonPath=p.PythonPath,Available=available,Version=version,TritonVersion=triton,Error=error,OverlayPath=available?overlay:null,
            Message=available?"SageAttention / Triton 已通过逐卡 GPU 运算与 SDPA 精度检查":"SageAttention 不可用"};
    }
    private async Task<CommandResult> Run(EnvironmentProfile p,IReadOnlyList<string> args,NetworkSettings network,Action<string>? log,IProgress<DownloadProgress>? progress,TimeSpan limit,CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();if(!Path.IsPathFullyQualified(p.PythonPath)||!File.Exists(p.PythonPath))throw new FileNotFoundException("当前 Python 解释器不存在",p.PythonPath);
        ValidateManagedPaths();
        var env=CleanEnvironment();foreach(var (key,value) in LauncherPaths.ManagedProcessEnvironment(installationRoot))env[key]=value;
        foreach(var (key,value) in NetworkEnvironment.Build(network))env[key]=value;
        env["PIP_DEFAULT_TIMEOUT"]="60";env["PIP_RETRIES"]="1";
        using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(limit);
        try
        {
            var result=await runner.RunAsync(new(p.PythonPath,args,Directory.Exists(p.ComfyPath)?p.ComfyPath:Path.GetDirectoryName(p.PythonPath),env)
                {OnDownloadProgress=progress==null?null:progress.Report},log,timeout.Token);
            timeout.Token.ThrowIfCancellationRequested();result.EnsureSuccess();return result;
        }
        catch(OperationCanceledException)when(!ct.IsCancellationRequested&&timeout.IsCancellationRequested){throw new TimeoutException("SageAttention 子进程超时，旧环境与旧旁路保持不变");}
    }
    private void ValidateManagedPaths()
    {
        var tools=LauncherPaths.ToolsRoot(installationRoot);var cache=LauncherPaths.CacheRoot(installationRoot);
        var paths=new List<string>{installationRoot,tools,cache,LauncherPaths.TempRoot(installationRoot),Path.Combine(tools,"extensions")};
        paths.AddRange(new[]{"pip","torch","huggingface","huggingface/hub","xdg","torchinductor","triton","cuda"}.Select(x=>Path.Combine(cache,x)));
        // ManagedProcessEnvironment creates some directories itself. Check all destinations before any creation or Python execution.
        foreach(var path in paths)
        {SafeExistingPath(path);if(File.Exists(path))throw new IOException("托管缓存目录被文件占用："+path);}
    }
    private static Dictionary<string,string?> CleanEnvironment()
    {
        var env=new Dictionary<string,string?>(StringComparer.OrdinalIgnoreCase);
        foreach(DictionaryEntry entry in Environment.GetEnvironmentVariables())
        {var key=(string)entry.Key;if(key.StartsWith("PIP_",StringComparison.OrdinalIgnoreCase)||key.StartsWith("PYTHON",StringComparison.OrdinalIgnoreCase))env[key]=null;}
        foreach(var key in new[]{"PYTHONPATH","PYTHONHOME","PYTHONUSERBASE","PYTHONSTARTUP","PYTHONEXECUTABLE","PYTHONINSPECT","VIRTUAL_ENV","CONDA_PREFIX"})env[key]=null;
        env["PYTHONNOUSERSITE"]="1";env["PYTHONSAFEPATH"]="1";env["PYTHONDONTWRITEBYTECODE"]="1";env["PYTHONIOENCODING"]="utf-8";
        env["PIP_CONFIG_FILE"]=OperatingSystem.IsWindows()?"NUL":"/dev/null";env["PIP_NO_INPUT"]="1";env["PIP_DISABLE_PIP_VERSION_CHECK"]="1";return env;
    }
    private static EnvironmentProfile Snapshot(EnvironmentProfile p)=>p with{PythonPath=Path.GetFullPath(p.PythonPath),Launch=p.Launch with{ExtraArguments=[..p.Launch.ExtraArguments]}};
    private static JsonDocument Parse(string text,string marker)
    {var start=text.LastIndexOf(marker,StringComparison.Ordinal);if(start<0)throw new InvalidDataException("SageAttention 子进程未返回结构化检测结果");return JsonDocument.Parse(text[(start+marker.Length)..].Split(['\r','\n'])[0]);}
    private static string Fingerprint(EnvironmentProfile p,Identity identity)=>Hex(Encoding.UTF8.GetBytes(JsonSerializer.Serialize(new{p.Id,ConfiguredPython=p.PythonPath,Identity=identity})));
    private static string Hex(byte[] data)=>Convert.ToHexString(SHA256.HashData(data)).ToLowerInvariant();
    private static string Join(string left,string right)=>left.Length==0?right:right.Length==0?left:left+"\n"+right;
    private static bool SamePath(string left,string right)=>Path.GetFullPath(left).Equals(Path.GetFullPath(right),OperatingSystem.IsWindows()?StringComparison.OrdinalIgnoreCase:StringComparison.Ordinal);
    private static bool Within(string path,string parent)=>Path.IsPathFullyQualified(path)&&Path.GetFullPath(path).StartsWith(Path.TrimEndingDirectorySeparator(Path.GetFullPath(parent))+Path.DirectorySeparatorChar,OperatingSystem.IsWindows()?StringComparison.OrdinalIgnoreCase:StringComparison.Ordinal);
    private static void SafeExistingPath(string path)
    {
        for(var current=Path.GetFullPath(path);current!=null;current=Path.GetDirectoryName(current))
            if((File.Exists(current)||Directory.Exists(current))&&(File.GetAttributes(current)&FileAttributes.ReparsePoint)!=0)throw new InvalidDataException("旁路路径包含符号链接或重解析点");
    }
    private static void SafeDirectory(string path)
    {SafeExistingPath(path);if(File.Exists(path))throw new IOException("旁路目录被文件占用");Directory.CreateDirectory(path);}
    private static (string Overlay,string Bucket,string Id) Layout(string path)
    {
        if(!Path.IsPathFullyQualified(path))throw new InvalidDataException("旁路目录必须为绝对路径");
        var overlay=Path.TrimEndingDirectorySeparator(Path.GetFullPath(path));var uuid=Directory.GetParent(overlay);var bucket=uuid?.Parent;var attention=bucket?.Parent;
        if(Path.GetFileName(overlay)!="site-packages"||uuid==null||bucket==null||attention==null||!Regex.IsMatch(uuid.Name,@"\A[0-9a-f]{32}\z")||
            !Regex.IsMatch(bucket.Name,@"\A[0-9a-f]{64}\z")||attention.Name!="attention"||attention.Parent?.Name!="tools"||!Directory.Exists(overlay))throw new InvalidDataException("旁路目录不属于启动器管理布局");
        SafeExistingPath(overlay);return(overlay,bucket.FullName,uuid.Name);
    }
    private static Receipt ReadReceipt(string path)
    {SafeExistingPath(path);if(new FileInfo(path).Length>8*1024*1024)throw new InvalidDataException("旁路元信息过大");return JsonSerializer.Deserialize<Receipt>(File.ReadAllText(path),JsonOptions)??throw new InvalidDataException("旁路元信息为空");}
    private static void ValidateWheels(IReadOnlyList<AttentionWheel> wheels)
    {
        if(wheels.Count!=2||wheels.Select(x=>x.Name).Distinct(StringComparer.OrdinalIgnoreCase).Count()!=2||
            wheels.Count(x=>x.Name.StartsWith("sageattention-",StringComparison.OrdinalIgnoreCase))!=1||
            wheels.Count(x=>x.Name.StartsWith("triton",StringComparison.OrdinalIgnoreCase))!=1)throw new InvalidDataException("目录必须提供精确匹配的 SageAttention 和 Triton 两个 wheel");
        foreach(var wheel in wheels)
            if(Path.GetFileName(wheel.Name)!=wheel.Name||wheel.Name.IndexOfAny(['/', '\\', ':'])>=0||!wheel.Name.EndsWith(".whl",StringComparison.OrdinalIgnoreCase)||
                !Uri.TryCreate(wheel.Url,UriKind.Absolute,out var uri)||uri.Scheme!="https"||wheel.Sha256.Length!=64||!wheel.Sha256.All(Uri.IsHexDigit))throw new InvalidDataException("wheel 地址、名称或 SHA-256 无效");
    }
    private static IEnumerable<string> Tree(string directory)
    {
        SafeExistingPath(directory);var pending=new Stack<string>();pending.Push(directory);var count=0;
        while(pending.Count>0)
            foreach(var path in Directory.EnumerateFileSystemEntries(pending.Pop()))
            {SafeExistingPath(path);if(++count>100000)throw new InvalidDataException("旁路文件数量异常");if(Directory.Exists(path))pending.Push(path);else yield return path;}
    }
    private static void ValidateOverlayTree(string overlay)
    {
        foreach(var path in Tree(overlay))
        {
            var first=Path.GetRelativePath(overlay,path).Split(Path.DirectorySeparatorChar)[0].ToLowerInvariant();
            if(new[]{"torch","torchvision","torchaudio","pip","setuptools","sitecustomize.py","usercustomize.py"}.Any(x=>first==x||first.StartsWith(x+"-",StringComparison.Ordinal)||first==x+".py"))
                throw new InvalidDataException("旁路 wheel 包含受保护的 PyTorch / pip 或解释器启动注入文件");
        }
    }
    private static async Task<Dictionary<string,string>> Manifest(string overlay,CancellationToken ct)
    {
        var files=new Dictionary<string,string>(StringComparer.Ordinal);
        foreach(var path in Tree(overlay)){ct.ThrowIfCancellationRequested();await using var file=File.OpenRead(path);files.Add(Path.GetRelativePath(overlay,path),Convert.ToHexString(await SHA256.HashDataAsync(file,ct)));}
        if(files.Count==0)throw new InvalidDataException("旁路安装目录为空");return files;
    }
    private static void VerifyManifest(string overlay,Dictionary<string,string> files)
    {
        if(files==null||files.Count==0||files.Count>100000)throw new InvalidDataException("旁路文件校验清单无效");
        ValidateOverlayTree(overlay);
        if(Tree(overlay).Count()!=files.Count)throw new InvalidDataException("旁路文件集合已变化");
        foreach(var (relative,hash) in files)
        {
            var path=Path.GetFullPath(Path.Combine(overlay,relative));if(Path.IsPathFullyQualified(relative)||!Within(path,overlay))throw new InvalidDataException("旁路校验路径越界");
            SafeExistingPath(path);using var stream=File.OpenRead(path);if(!Convert.ToHexString(SHA256.HashData(stream)).Equals(hash,StringComparison.OrdinalIgnoreCase))throw new InvalidDataException("旁路文件摘要不匹配");
        }
    }
    private static async Task AtomicWrite(string path,Receipt receipt,CancellationToken ct,bool replace)
    {
        SafeExistingPath(path);var temp=path+"."+Guid.NewGuid().ToString("N")+".tmp";
        await using(var file=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None,81920,true))
        {await JsonSerializer.SerializeAsync(file,receipt,cancellationToken:ct);await file.FlushAsync(ct);file.Flush(true);}
        ct.ThrowIfCancellationRequested();SafeExistingPath(path);File.Move(temp,path,replace);
    }
}
