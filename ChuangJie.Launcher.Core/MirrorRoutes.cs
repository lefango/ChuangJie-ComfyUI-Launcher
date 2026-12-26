using System.Collections.Concurrent;
using System.Diagnostics;
using System.Net;
using System.Text;
using System.Text.RegularExpressions;

namespace ChuangJie.Launcher.Core;

public static class MirrorRoutes
{
    public sealed record Source(string Key,string Name,string Url);
    public sealed record Sample(string Key,long? Ms);
    static readonly Source Proxy=new("proxy","GH-Proxy","https://gh-proxy.com");
    static readonly Source Fast=new("fast","GHFast","https://ghfast.top");
    static readonly Source[] Wheels=[new("nju","南京大学","https://mirrors.nju.edu.cn/pytorch/whl"),
        new("ali","阿里云","https://mirrors.aliyun.com/pytorch-wheels")];
    const string Pip="https://pypi.org/simple", Git="https://github.com", Python="https://www.python.org/ftp/python";
    public static readonly Dictionary<string,Source[]> Catalog=new()
    {
        ["git"]=[Proxy,Fast],["files"]=[Proxy,Fast],["plugins"]=[Proxy,Fast],["launcher"]=[Proxy,Fast],
        ["kernel"]=[new("jihulab","ComfyUI 同步镜像","https://jihulab.com/hanamizuki/comfyui"),Proxy],
        ["torch"]=Wheels,["cuda"]=Wheels,
        ["models"]=[new("hf","HF-Mirror","https://hf-mirror.com")],
        ["python"]=[new("huawei","华为云","https://mirrors.huaweicloud.com/python"),
            new("npm","npmmirror","https://registry.npmmirror.com/-/binary/python")],
        ["pip"]=[new("tsinghua","清华 PyPI","https://pypi.tuna.tsinghua.edu.cn/simple"),
            new("ali","阿里云 PyPI","https://mirrors.aliyun.com/pypi/simple"),
            new("ustc","中科大","https://mirrors.ustc.edu.cn/pypi/simple"),
            new("huawei","华为云","https://repo.huaweicloud.com/repository/pypi/simple"),
            new("tencent","腾讯云","https://mirrors.cloud.tencent.com/pypi/simple")]
    };
    static string Official(string id)=>id switch
    {
        "python"=>Python,"pip"=>Pip,"models"=>"https://huggingface.co",
        "torch" or "cuda"=>"https://download.pytorch.org/whl",_=>Git
    };
    public static bool Valid(string url)=>url.Length<=512 && !url.Any(char.IsWhiteSpace) &&
        !url.Contains('\\') && Uri.TryCreate(url,UriKind.Absolute,out var uri) && uri.Scheme=="https"
        && uri.UserInfo=="" && uri.Query=="" && uri.Fragment=="" && !uri.IsLoopback;
    public static void Initialize(NetworkSettings network)
    {
        if(network.Mirrors!=null)return;
        network.Mirrors=[];
        void Add(string id,string url)
        {
            if(!string.IsNullOrEmpty(url)&&Valid(url)&&url.TrimEnd('/')!=Official(id))
                network.Mirrors[id]=url.TrimEnd('/');
        }
        Add("pip",network.PipIndexUrl);Add("models",network.HuggingFaceEndpoint);
        foreach(var id in new[]{"git","plugins","kernel"})Add(id,network.GitMirrorPrefix);
    }
    public static string Choice(NetworkSettings n,string id)
    {
        var value=n.Mirrors?.GetValueOrDefault(id)??"auto";
        return value=="official"||Catalog[id].Any(s=>s.Key==value)||Valid(value)?value:"auto";
    }
    static Source[] Options(NetworkSettings n,string id)
    {
        var choice=Choice(n,id);
        Source[] custom=Valid(choice)?[new("custom","自定义地址",choice.TrimEnd('/'))]:[];
        return [..custom,..Catalog[id],new("official","官方源",Official(id))];
    }

    static readonly ConcurrentDictionary<(string,string,string,string?),(DateTimeOffset Time,Sample[] Samples)> Cache=new();
    static readonly SemaphoreSlim Slots=new(6);
    const int WheelSampleBytes=64*1024;
    static bool IsGitChannel(string id)=>id is "git" or "plugins" or "kernel";
    public static Task<Sample[]> TestAsync(NetworkSettings n,string id,bool force,CancellationToken ct)
        => TestAsync(n,id,force,ct,id is "torch" or "cuda"?"cu130":null);

    static async Task<Sample[]> TestAsync(NetworkSettings n,string id,bool force,CancellationToken ct,string? variant)
    {
        ct.ThrowIfCancellationRequested();
        var key=(id,Choice(n,id),n.ProxyAddress,variant);
        if(!force && Cache.TryGetValue(key,out var entry)&&DateTimeOffset.UtcNow-entry.Time<
            (entry.Samples.Any(x=>x.Ms!=null)?TimeSpan.FromMinutes(10):TimeSpan.FromSeconds(30)))
            return entry.Samples;
        using var handler=new HttpClientHandler{AutomaticDecompression=DecompressionMethods.All};
        if(!string.IsNullOrWhiteSpace(n.ProxyAddress))handler.Proxy=new WebProxy(n.ProxyAddress);
        using var http=new HttpClient(handler);
        http.DefaultRequestHeaders.UserAgent.ParseAdd("ChuangJie-Launcher/0.7");
        var options=Options(n,id).Where(s=>variant!="cpu"||s.Key!="ali");
        // This source can serve the index in a browser while native pip finds no packages.
        if(!force && id=="pip")options=options.Where(s=>s.Key!="tsinghua");
        var results=await Task.WhenAll(options.Select(s=>Probe(http,id,s,variant,ct)));
        Cache[key]=(DateTimeOffset.UtcNow,results);
        return results;
    }
    internal static async Task<Sample> Probe(HttpClient http,string id,Source source,string? variant,CancellationToken ct)
    {
        await Slots.WaitAsync(ct);
        try
        {
            using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);
            timeout.CancelAfter(TimeSpan.FromSeconds(6));
            var root=source.Url;
            if(Official(id)==Git && source.Key!="official"&&!(id=="kernel"&&source.Key=="jihulab"))root+="/"+Git;
            var tail=id switch
            {
                "python"=>"/3.13.11/python-3.13.11-amd64.exe",
                "pip"=>"/packaging/",
                "models"=>"/hf-internal-testing/tiny-random-bert/resolve/main/config.json",
                "torch" or "cuda"=>"/"+variant+(source.Key=="ali"?"/":"/torch/"),
                "files"=>"/git-for-windows/git/releases/download/v2.39.2.windows.1/MinGit-2.39.2-64-bit.zip",
                "launcher"=>"/lefango/ChuangJie-ComfyUI-Launcher/releases/download/v0.7.1/ChuangJie-ComfyUI-Launcher-0.7.1-win-x64-Setup.exe",
                "kernel"=>"/Comfy-Org/ComfyUI.git/info/refs?service=git-upload-pack",
                _=>"/lefango/ComfyUI-ChuangJie.git/info/refs?service=git-upload-pack"
            };
            var requestUrl=id=="kernel"&&source.Key=="jihulab"
                ?root+".git/info/refs?service=git-upload-pack"
                :root+tail;
            using var request=new HttpRequestMessage(HttpMethod.Get,requestUrl);
            if(IsGitChannel(id))request.Headers.TryAddWithoutValidation("Git-Protocol","version=2");
            bool binary=id is "python" or "files" or "launcher";
            if(binary)request.Headers.Range=new(0,WheelSampleBytes-1);
            var sw=Stopwatch.StartNew();
            using var response=await http.SendAsync(request,HttpCompletionOption.ResponseHeadersRead,timeout.Token);
            if(!IsSecureSuccess(response))return new(source.Key,null);
            if(id is "pip" or "torch" or "cuda")
            {
                var wheel=await FindProbeWheelAsync(response,id=="pip",source.Url,timeout.Token);
                if(wheel==null||!await ReadWheelSampleAsync(http,wheel,timeout.Token))return new(source.Key,null);
                return new(source.Key,Math.Max(1,sw.ElapsedMilliseconds));
            }
            await using var stream=await response.Content.ReadAsStreamAsync(timeout.Token);
            var git=IsGitChannel(id);
            var bytes=new byte[binary?WheelSampleBytes:git?32:32768];
            var count=await stream.ReadAtLeastAsync(bytes,binary?WheelSampleBytes:git?32:4096,false,timeout.Token);
            string signature=id switch
            {
                "python" or "launcher"=>"MZ","files"=>"PK","models"=>"model_type",_=>"git-upload-pack"
            };
            var content=Encoding.UTF8.GetString(bytes,0,count);
            var ok=binary
                ?content.StartsWith(signature,StringComparison.Ordinal)
                :git
                ?response.Content.Headers.ContentType?.MediaType=="application/x-git-upload-pack-advertisement" &&
                    (content.StartsWith("001e# service=git-upload-pack",StringComparison.Ordinal)||content.StartsWith("000eversion 2\n",StringComparison.Ordinal))
                :content.Contains(signature,StringComparison.OrdinalIgnoreCase);
            return new(source.Key,ok?Math.Max(1,sw.ElapsedMilliseconds):null);
        }
        catch(Exception ex) when(ex is HttpRequestException or IOException or OperationCanceledException)
        {ct.ThrowIfCancellationRequested();return new(source.Key,null);}
        finally{Slots.Release();}
    }
    static bool IsSecureSuccess(HttpResponseMessage response)
        =>response.IsSuccessStatusCode&&response.RequestMessage?.RequestUri?.Scheme=="https";

    static readonly Regex WheelLinks=new("href\\s*=\\s*[\"'](?<url>[^\"']+)[\"']",RegexOptions.IgnoreCase|RegexOptions.CultureInvariant);

    static async Task<Uri?> FindProbeWheelAsync(HttpResponseMessage page,bool pypi,string sourceRoot,CancellationToken ct)
    {
        const int indexLimit=512*1024;
        var sourceHost=new Uri(sourceRoot).Host;
        await using var stream=await page.Content.ReadAsStreamAsync(ct);
        var bytes=new byte[16*1024];
        var pending=string.Empty;
        var received=0;
        while(received<indexLimit)
        {
            var count=await stream.ReadAsync(bytes.AsMemory(0,Math.Min(bytes.Length,indexLimit-received)),ct);
            if(count==0)return null;
            received+=count;
            var content=pending+Encoding.UTF8.GetString(bytes,0,count);
            foreach(Match match in WheelLinks.Matches(content))
            {
                var href=WebUtility.HtmlDecode(match.Groups["url"].Value);
                if(!Uri.TryCreate(page.RequestMessage!.RequestUri,href,out var url) || url.Scheme!="https" || url.UserInfo!="" || url.IsLoopback)
                    continue;
                var trustedPypiCdn=pypi&&sourceHost.Equals("pypi.org",StringComparison.OrdinalIgnoreCase)
                    &&url.Host.Equals("files.pythonhosted.org",StringComparison.OrdinalIgnoreCase);
                var trustedTorchCdn=!pypi&&sourceHost.Equals("download.pytorch.org",StringComparison.OrdinalIgnoreCase)
                    &&url.Host.Equals("download-r2.pytorch.org",StringComparison.OrdinalIgnoreCase);
                if(!url.Host.Equals(sourceHost,StringComparison.OrdinalIgnoreCase)&&!trustedPypiCdn&&!trustedTorchCdn)continue;
                var name=url.Segments[^1];
                if(pypi?name.Equals("packaging-25.0-py3-none-any.whl",StringComparison.OrdinalIgnoreCase)
                    :name.StartsWith("torch-",StringComparison.OrdinalIgnoreCase)&&name.EndsWith("-win_amd64.whl",StringComparison.OrdinalIgnoreCase))
                    return url;
            }
            pending=content.Length>1024?content[^1024..]:content;
        }
        return null;
    }

    static async Task<bool> ReadWheelSampleAsync(HttpClient http,Uri wheel,CancellationToken ct)
    {
        using var request=new HttpRequestMessage(HttpMethod.Get,wheel);
        request.Headers.Range=new(0,WheelSampleBytes-1);
        using var response=await http.SendAsync(request,HttpCompletionOption.ResponseHeadersRead,ct);
        if(!IsSecureSuccess(response))return false;
        await using var stream=await response.Content.ReadAsStreamAsync(ct);
        var sample=new byte[WheelSampleBytes];
        var count=await stream.ReadAtLeastAsync(sample,sample.Length,false,ct);
        return count==sample.Length&&sample.AsSpan(0,4).SequenceEqual("PK\u0003\u0004"u8);
    }

    public static Task<Source[]> OrderAsync(NetworkSettings n,string id,CancellationToken ct)
        =>OrderAsync(n,id,ct,id is "torch" or "cuda"?"cu130":null);

    internal static async Task<Source[]> OrderAsync(NetworkSettings n,string id,CancellationToken ct,string? variant)
    {
        ct.ThrowIfCancellationRequested();
        var options=Options(n,id);
        var choice=Choice(n,id);
        if(choice=="official")return [options[^1]];
        if(choice=="auto")
        {
            var samples=await TestAsync(n,id,false,ct,variant);
            return RankAutomatic(id,options,samples);
        }
        return options.OrderByDescending(s=>s.Key==choice||s.Key=="custom").DistinctBy(s=>s.Url).ToArray();
    }

    internal static Source[] RankAutomatic(string id,Source[] options,IReadOnlyList<Sample> samples)
    {
        var latency=samples.ToDictionary(x=>x.Key,x=>x.Ms);
        var compareOfficial=IsGitChannel(id)||id is "pip" or "torch" or "cuda";
        var ranked=options.Where(x=>(compareOfficial||x.Key!="official")&&
                (id!="pip"||x.Key!="tsinghua")&&latency.GetValueOrDefault(x.Key)!=null)
            .OrderBy(x=>latency[x.Key]).ThenByDescending(x=>x.Key=="official");
        var results=ranked.Append(options[^1]);
        // A short probe miss can be temporary. Leave Git mirrors available for the real operation.
        if(IsGitChannel(id))results=results.Concat(options);
        if(!ranked.Any(x=>x.Key!="official"))
        {
            // When every probe times out, try the official route first and retain tested
            // package mirrors as recovery candidates if that route also fails.
            var recovery=id=="pip"?options.Where(x=>x.Key=="ali"):
                id is "torch" or "cuda"?options.Where(x=>x.Key!="official"):[];
            results=results.Concat(recovery);
        }
        return results.DistinctBy(x=>x.Url).ToArray();
    }
    public static async Task<Uri[]> DownloadsAsync(NetworkSettings n,Uri uri,string? channel,CancellationToken ct)
    {
        var url=uri.AbsoluteUri;
        if(!Valid(url))return [uri];
        var python=url.StartsWith(Python+"/",StringComparison.Ordinal);
        if(!python&&(!url.StartsWith(Git+"/",StringComparison.Ordinal)||!uri.AbsolutePath.Contains("/releases/download/")))return [uri];
        var sources=await OrderAsync(n,python?"python":channel??"files",ct);
        return sources.Select(s=>s.Key=="official"?uri:new Uri(s.Url+(python?url[Python.Length..]:"/"+url))).Distinct().ToArray();
    }
}
