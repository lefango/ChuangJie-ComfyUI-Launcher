using System.Diagnostics;
using System.Net;
using System.Net.Http.Headers;
using System.Text.RegularExpressions;

namespace ChuangJie.Launcher.Core;

public sealed record PipMirror(string Name,string IndexUrl);
public sealed record PipTorchMirror(string Name,string IndexUrl,string FindLinksUrl);

public sealed class PipMirrorSelector : IDisposable
{
    private const string OfficialPyPi="https://pypi.org/simple";
    private const int SampleBytes=256*1024;
    private static readonly PipMirror[] KnownPyPiMirrors=[
        new("阿里云","https://mirrors.aliyun.com/pypi/simple"),
        new("中科大 USTC","https://mirrors.ustc.edu.cn/pypi/simple"),
        new("华为云","https://repo.huaweicloud.com/repository/pypi/simple"),
        new("腾讯云","https://mirrors.cloud.tencent.com/pypi/simple"),
        new("PyPI 官方",OfficialPyPi)
    ];
    private static readonly PipTorchMirror OfficialCu130=new("PyTorch 官方 CUDA 13.0","https://download.pytorch.org/whl/cu130/","https://download.pytorch.org/whl/cu130/");
    private static readonly PipTorchMirror[] KnownCu130Mirrors=[
        new("阿里云 CUDA 13.0","https://mirrors.aliyun.com/pytorch-wheels/cu130/","https://mirrors.aliyun.com/pytorch-wheels/cu130/"),
        OfficialCu130
    ];

    private readonly HttpClient http;
    private readonly bool ownsClient,canProbe;
    private readonly IReadOnlyList<PipMirror> pypiSources;
    private readonly IReadOnlyList<PipTorchMirror> torchSources;

    public PipMirrorSelector(HttpClient http,IReadOnlyList<PipMirror>? pypiSources=null,
        IReadOnlyList<PipTorchMirror>? torchSources=null,bool canProbe=true,bool ownsClient=false)
    {
        this.http=http;this.pypiSources=pypiSources??KnownPyPiMirrors;this.torchSources=torchSources??KnownCu130Mirrors;
        this.canProbe=canProbe;this.ownsClient=ownsClient;
    }

    public static PipMirrorSelector Create(NetworkSettings network)
    {
        var handler=new HttpClientHandler();var canProbe=true;
        if(Uri.TryCreate(network.ProxyAddress,UriKind.Absolute,out var proxy))
        {
            if(proxy.Scheme is "http" or "https"){handler.Proxy=new WebProxy(proxy);handler.UseProxy=true;}
            else if(proxy.Scheme=="socks5")canProbe=false;
        }
        return new(new HttpClient(handler){Timeout=TimeSpan.FromSeconds(8)},canProbe:canProbe,ownsClient:true);
    }

    public Task<PipMirror> SelectPyPiAsync(string? preferred=null,Action<string>? log=null,CancellationToken ct=default)
    {
        ct.ThrowIfCancellationRequested();
        var selected=new PipMirror("PyPI 官方",OfficialPyPi);
        if(!string.IsNullOrWhiteSpace(preferred)&&!IsPyTorchIndex(preferred)&&!SameUrl(preferred,OfficialPyPi))
        {
            if(!Uri.TryCreate(preferred,UriKind.Absolute,out var uri)||uri.Scheme!="https")
                throw new ArgumentException("pip 源必须为有效 HTTPS 地址",nameof(preferred));
            selected=new("当前配置源",preferred.TrimEnd('/'));
        }
        return Task.FromResult(selected);
    }

    public Task<PipTorchMirror> SelectTorchAsync(Action<string>? log=null,CancellationToken ct=default)
    {
        ct.ThrowIfCancellationRequested();
        return Task.FromResult(OfficialCu130);
    }

    public async Task<PipMirror> SelectFastestPyPiAsync(string? preferred=null,Action<string>? log=null,CancellationToken ct=default)
    {
        var sources=pypiSources.ToList();
        if(!string.IsNullOrWhiteSpace(preferred)&&!IsPyTorchIndex(preferred)
            &&!sources.Any(x=>SameUrl(x.IndexUrl,preferred)))sources.Insert(0,new("当前配置源",preferred.TrimEnd('/')));
        var official=sources.FirstOrDefault(x=>SameUrl(x.IndexUrl,OfficialPyPi))??new PipMirror("PyPI 官方",OfficialPyPi);
        if(!canProbe){log?.Invoke("当前 SOCKS5 代理不支持镜像测速，沿用配置的 Python 包源。");return sources.FirstOrDefault(x=>SameUrl(x.IndexUrl,preferred))??official;}

        var probes=await Task.WhenAll(sources.DistinctBy(x=>x.IndexUrl.TrimEnd('/'),StringComparer.OrdinalIgnoreCase)
            .Select(x=>ProbePyPiAsync(x,ct)));
        var fastest=probes.Where(x=>x!=null).OrderByDescending(x=>x!.BytesPerSecond).FirstOrDefault();
        if(fastest==null){log?.Invoke("国内镜像测速未成功，回退到 PyPI 官方源。");return official;}
        log?.Invoke($"已选择 Python 包源：{fastest.Source.Name}（测速 {FormatSpeed(fastest.BytesPerSecond)}）。");
        return fastest.Source;
    }

    public async Task<PipTorchMirror> SelectFastestTorchAsync(IReadOnlyList<string> requiredWheelFiles,
        Action<string>? log=null,CancellationToken ct=default)
    {
        if(requiredWheelFiles.Count==0)throw new ArgumentException("至少需要一个待验证的 PyTorch wheel 文件名。",nameof(requiredWheelFiles));
        if(!canProbe){log?.Invoke("当前代理无法测速 CUDA wheel，沿用 PyTorch 官方 CUDA 13.0 源。");return OfficialCu130;}
        var probes=await Task.WhenAll(torchSources.DistinctBy(x=>x.FindLinksUrl.TrimEnd('/'),StringComparer.OrdinalIgnoreCase)
            .Select(x=>ProbeTorchAsync(x,requiredWheelFiles,ct)));
        var fastest=probes.Where(x=>x!=null).OrderByDescending(x=>x!.BytesPerSecond).FirstOrDefault();
        if(fastest==null){log?.Invoke("没有通过 wheel 兼容性测速的 CUDA 13.0 镜像，回退到 PyTorch 官方源。");return OfficialCu130;}
        log?.Invoke($"已选择 CUDA wheel 源：{fastest.Source.Name}（试下载测速 {FormatSpeed(fastest.BytesPerSecond)}）。");
        return fastest.Source;
    }

    internal static bool IsPyTorchIndex(string url)=>Uri.TryCreate(url,UriKind.Absolute,out var u)&&u.Host.EndsWith("pytorch.org",StringComparison.OrdinalIgnoreCase);

    private async Task<ProbeResult?> ProbePyPiAsync(PipMirror source,CancellationToken ct)
    {
        using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(TimeSpan.FromSeconds(6));
        var token=timeout.Token;var watch=Stopwatch.StartNew();
        try
        {
            var page=new Uri(source.IndexUrl.TrimEnd('/')+"/pip/");
            using var response=await http.GetAsync(page,HttpCompletionOption.ResponseHeadersRead,token);
            if(!response.IsSuccessStatusCode)return null;
            var html=await response.Content.ReadAsStringAsync(token);
            var match=Regex.Match(html,"href=[\\\"'](?<url>[^\\\"']+\\.whl[^\\\"']*)",RegexOptions.IgnoreCase|RegexOptions.CultureInvariant);
            if(!match.Success)return null;
            if(!Uri.TryCreate(page,match.Groups["url"].Value,out var wheel))return null;
            var bytes=await ReadSampleAsync(wheel,token);
            watch.Stop();return bytes>0?new(source,bytes,Math.Max(watch.Elapsed.TotalSeconds,.001)):null;
        }
        catch(OperationCanceledException)when(!ct.IsCancellationRequested){return null;}
        catch(HttpRequestException){return null;}
        catch(IOException){return null;}
    }

    private async Task<TorchProbeResult?> ProbeTorchAsync(PipTorchMirror source,IReadOnlyList<string> wheelFiles,CancellationToken ct)
    {
        using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(TimeSpan.FromSeconds(7));
        var token=timeout.Token;var watch=Stopwatch.StartNew();
        try
        {
            foreach(var file in wheelFiles)
                if(!await WheelExistsAsync(BuildWheelUri(source.FindLinksUrl,file),token))return null;
            var sampleName=wheelFiles.FirstOrDefault(x=>x.StartsWith("torch-",StringComparison.OrdinalIgnoreCase))??wheelFiles[0];
            var bytes=await ReadSampleAsync(BuildWheelUri(source.FindLinksUrl,sampleName),token);
            watch.Stop();return bytes>0?new(source,bytes,Math.Max(watch.Elapsed.TotalSeconds,.001)):null;
        }
        catch(OperationCanceledException)when(!ct.IsCancellationRequested){return null;}
        catch(HttpRequestException){return null;}
        catch(IOException){return null;}
    }

    private async Task<bool> WheelExistsAsync(Uri wheel,CancellationToken ct)
    {
        using var request=new HttpRequestMessage(HttpMethod.Head,wheel);
        using var response=await http.SendAsync(request,HttpCompletionOption.ResponseHeadersRead,ct);
        if(response.StatusCode==HttpStatusCode.MethodNotAllowed||response.StatusCode==HttpStatusCode.NotImplemented)
            return await ReadSampleAsync(wheel,ct,1)>0;
        return response.IsSuccessStatusCode;
    }

    private async Task<int> ReadSampleAsync(Uri uri,CancellationToken ct,int limit=SampleBytes)
    {
        using var request=new HttpRequestMessage(HttpMethod.Get,uri);
        request.Headers.Range=new RangeHeaderValue(0,limit-1);
        using var response=await http.SendAsync(request,HttpCompletionOption.ResponseHeadersRead,ct);
        if(!response.IsSuccessStatusCode)return 0;
        await using var stream=await response.Content.ReadAsStreamAsync(ct);
        var buffer=new byte[Math.Min(16*1024,limit)];var total=0;
        while(total<limit)
        {
            var read=await stream.ReadAsync(buffer.AsMemory(0,Math.Min(buffer.Length,limit-total)),ct);
            if(read==0)break;total+=read;
        }
        return total;
    }

    private static Uri BuildWheelUri(string root,string filename)
    {
        if(filename.Contains('/')||filename.Contains('\\')||filename is "." or "..")throw new ArgumentException("无效 wheel 文件名。",nameof(filename));
        return new Uri(root.TrimEnd('/')+"/"+Uri.EscapeDataString(filename));
    }
    private static bool SameUrl(string? left,string? right)=>Uri.TryCreate(left,UriKind.Absolute,out var a)&&Uri.TryCreate(right,UriKind.Absolute,out var b)
        &&a.GetLeftPart(UriPartial.Path).TrimEnd('/').Equals(b.GetLeftPart(UriPartial.Path).TrimEnd('/'),StringComparison.OrdinalIgnoreCase);
    private static string FormatSpeed(double bytesPerSecond)=>bytesPerSecond>=1024*1024?$"{bytesPerSecond/(1024*1024):0.0} MiB/s":$"{bytesPerSecond/1024:0} KiB/s";
    public void Dispose(){if(ownsClient)http.Dispose();}
    private sealed record ProbeResult(PipMirror Source,long Bytes,double Seconds)
    { public double BytesPerSecond=>Bytes/Seconds; }
    private sealed record TorchProbeResult(PipTorchMirror Source,long Bytes,double Seconds)
    { public double BytesPerSecond=>Bytes/Seconds; }
}
