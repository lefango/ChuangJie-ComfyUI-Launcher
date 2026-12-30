using System.Net;
using System.Net.Http.Headers;
using System.Security.Cryptography;
using System.Diagnostics;

namespace ChuangJie.Launcher.Core;

public sealed record DownloadPolicy
{
    public int AttemptsPerSource { get; init; }=3;
    public TimeSpan IdleTimeout { get; init; }=TimeSpan.FromSeconds(120);
    public long MinimumBytesPerSecond { get; init; }=16*1024;
    public TimeSpan SlowSpeedWindow { get; init; }=TimeSpan.FromSeconds(20);
    public TimeSpan RetryDelay { get; init; }=TimeSpan.FromSeconds(2);
    public int MaxConsecutiveTlsFailures { get; init; }=5;
}

public sealed class DownloadService(HttpClient? client=null,DownloadPolicy? policy=null,NetworkSettings? network=null,string? channel=null)
{
    private readonly bool useNative;

    internal DownloadService(HttpClient? client,bool useNative,DownloadPolicy? policy=null,NetworkSettings? network=null,string? channel=null)
        : this(client,policy,network,channel)=>this.useNative=useNative;

    public async Task DownloadAsync(Uri source,string destination,IProgress<DownloadProgress>? progress=null,string? expectedSha256=null,CancellationToken ct=default)
    {
        IReadOnlyList<Uri> sources=network?.Mirrors==null ? DownloadMirrors.Candidates(source)
            : expectedSha256==null ? [source] : await MirrorRoutes.DownloadsAsync(network,source,channel,ct);
        await DownloadFromSourcesAsync(sources,destination,progress,expectedSha256,ct);
    }

    public async Task DownloadFromSourcesAsync(IReadOnlyList<Uri> sources,string destination,IProgress<DownloadProgress>? progress=null,string? expectedSha256=null,CancellationToken ct=default)
    {
        if(sources.Count==0||sources.Any(x=>!x.IsAbsoluteUri||x.Scheme is not ("http" or "https")))throw new ArgumentException("下载地址必须为 HTTP / HTTPS");
        if(expectedSha256!=null&&(expectedSha256.Length!=64||!expectedSha256.All(Uri.IsHexDigit)))throw new ArgumentException("SHA-256 应为 64 位十六进制");
        var options=policy??new();
        if(options.AttemptsPerSource<1||options.IdleTimeout<=TimeSpan.Zero||options.MinimumBytesPerSecond<0||
            options.SlowSpeedWindow<=TimeSpan.Zero||options.RetryDelay<TimeSpan.Zero||options.MaxConsecutiveTlsFailures<1)
            throw new ArgumentOutOfRangeException(nameof(policy));
        var candidates=sources.Distinct().ToArray();
        ct.ThrowIfCancellationRequested();destination=Path.GetFullPath(destination);Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
        if((client is null||useNative) && NativeLauncherBackend.SupportsOperation("network.download"))
        {
            await NativeLauncherBackend.DownloadAsync(
                candidates,
                destination,
                expectedSha256,
                network?.ProxyAddress,
                options,
                progress,
                ct);
            return;
        }
        var temp=destination+"."+Guid.NewGuid().ToString("N")+".part";
        using var owned=client==null?CreateOwnedClient(network):null;
        var http=client??owned!;EntityTagHeaderValue? etag=null;DateTimeOffset? modified=null;long? total=null;Uri? previous=null;
        try
        {
            var round=0;var consecutiveTlsFailures=0;
            while(true)
            {
                var transient=false;Exception? failure=null;var integrityFailure=false;
                for(var sourceIndex=0;sourceIndex<candidates.Length;sourceIndex++)
                {
                    var source=candidates[sourceIndex];
                    var fasterFallbackAvailable=sourceIndex+1<candidates.Length;
                    // Cross-server continuation requires a trusted digest, never just equal filenames.
                    if(previous!=source){if(expectedSha256==null&&File.Exists(temp))File.Delete(temp);etag=null;modified=null;previous=source;}
                    for(var attempt=0;attempt<options.AttemptsPerSource;attempt++)
                    {
                        ct.ThrowIfCancellationRequested();
                        try
                        {
                            var offset=File.Exists(temp)?new FileInfo(temp).Length:0;
                            if(offset>0&&etag==null&&modified==null&&expectedSha256==null){File.Delete(temp);offset=0;}
                            using var request=new HttpRequestMessage(HttpMethod.Get,source);
                            if(offset>0)
                            {
                                request.Headers.Range=new RangeHeaderValue(offset,null);
                                if(etag!=null)request.Headers.IfRange=new RangeConditionHeaderValue(etag);
                                else if(modified.HasValue)request.Headers.IfRange=new RangeConditionHeaderValue(modified.Value);
                            }
                            using var response=await Send(http,request,options.IdleTimeout,ct);
                            if(!response.IsSuccessStatusCode)
                            {
                                var status=response.StatusCode;
                                if(status==HttpStatusCode.RequestedRangeNotSatisfiable){if(File.Exists(temp))File.Delete(temp);throw new TransferInterrupted("服务器拒绝续传。");}
                                if(status is HttpStatusCode.NotFound or HttpStatusCode.Gone or HttpStatusCode.Forbidden){failure=new HttpRequestException("下载地址缺少此文件",null,status);break;}
                                if(status is HttpStatusCode.RequestTimeout or HttpStatusCode.TooManyRequests||(int)status>=500)
                                    throw new TransferInterrupted("服务器暂不可用。");
                                response.EnsureSuccessStatusCode();
                            }
                            if(response.StatusCode==HttpStatusCode.PartialContent)
                            {
                                var range=response.Content.Headers.ContentRange;
                                if(range?.Unit!="bytes"||range.From!=offset||!range.HasLength||range.To<range.From||range.To>=range.Length||
                                    (etag!=null&&response.Headers.ETag!=null&&!etag.Equals(response.Headers.ETag))||
                                    (modified.HasValue&&response.Content.Headers.LastModified.HasValue&&modified!=response.Content.Headers.LastModified))
                                {if(File.Exists(temp))File.Delete(temp);etag=null;modified=null;throw new TransferInterrupted("续传响应或文件标识变化。");}
                                total=range.Length;
                            }
                            else {offset=0;total=response.Content.Headers.ContentLength;}
                            etag=response.Headers.ETag is {IsWeak:false} tag?tag:null;modified=response.Content.Headers.LastModified;
                            await using var input=await response.Content.ReadAsStreamAsync(ct);
                            double windowReadSeconds=0;
                            long windowBytes=0;
                            await using(var output=new FileStream(temp,offset>0?FileMode.Append:FileMode.Create,FileAccess.Write,FileShare.None,81920,true))
                            {
                                var buffer=new byte[81920];long received=offset;progress?.Report(new(received,total));
                                while(true)
                                {
                                    int count;
                                    var readStarted=Stopwatch.GetTimestamp();
                                    using(var idle=CancellationTokenSource.CreateLinkedTokenSource(ct))
                                    {
                                        idle.CancelAfter(options.IdleTimeout);
                                        try{count=await input.ReadAsync(buffer,idle.Token);}
                                        catch(OperationCanceledException ex)when(!ct.IsCancellationRequested){throw new TransferInterrupted("下载连续无数据。",ex);}
                                        catch(IOException ex){throw new TransferInterrupted("下载连接中断。",ex);}
                                        catch(HttpRequestException ex){throw new TransferInterrupted("下载连接中断。",ex);}
                                    }
                                    if(count==0)break;
                                    if(fasterFallbackAvailable&&options.MinimumBytesPerSecond>0)
                                    {
                                        // Measure time spent waiting for the body, excluding disk writes.
                                        if(windowBytes>0)windowReadSeconds+=(Stopwatch.GetTimestamp()-readStarted)/(double)Stopwatch.Frequency;
                                        windowBytes+=count;
                                        if(windowReadSeconds>=options.SlowSpeedWindow.TotalSeconds)
                                        {
                                            var rate=windowBytes/windowReadSeconds;
                                            if(rate<options.MinimumBytesPerSecond)
                                                throw new TransferInterrupted("下载持续低于最低速度，正在切换候选源。",slowSpeed:true);
                                            windowReadSeconds=0;windowBytes=0;
                                        }
                                    }
                                    // Disk errors must propagate rather than trigger a network retry.
                                    await output.WriteAsync(buffer.AsMemory(0,count),ct);received+=count;progress?.Report(new(received,total));
                                }
                                if(total.HasValue&&received!=total.Value)throw new TransferInterrupted("下载尚未完成。");
                            }
                            if(expectedSha256!=null)
                            {
                                await using var file=File.OpenRead(temp);var hash=Convert.ToHexString(await SHA256.HashDataAsync(file,ct));
                                if(!hash.Equals(expectedSha256,StringComparison.OrdinalIgnoreCase))throw new InvalidDataException("SHA-256 校验失败，原文件未替换");
                            }
                            ct.ThrowIfCancellationRequested();var length=new FileInfo(temp).Length;File.Move(temp,destination,true);progress?.Report(new(length,total));return;
                        }
                        catch(InvalidDataException ex) when(expectedSha256!=null)
                        {
                            // A bad mirror must not block a verified later mirror.
                            integrityFailure=true;failure=ex;
                            if(File.Exists(temp))File.Delete(temp);
                            etag=null;modified=null;total=null;previous=null;
                            break;
                        }
                        catch(TransferInterrupted ex)
                        {
                            failure=ex;transient=true;
                            if(ex.SlowSpeed)break;
                            consecutiveTlsFailures=ex.TlsFailure?consecutiveTlsFailures+1:0;
                            if(consecutiveTlsFailures>=options.MaxConsecutiveTlsFailures)
                                throw new HttpRequestException(
                                    $"TLS 握手连续失败（已尝试 {consecutiveTlsFailures} 次），请检查网络、代理或系统时间后重试。原文件未修改。",ex);
                            if(attempt+1<options.AttemptsPerSource)await Task.Delay(options.RetryDelay*(attempt+1),ct);
                        }
                    }
                }
                if(!transient)
                {
                    if(integrityFailure&&failure is InvalidDataException invalid)throw invalid;
                    throw new HttpRequestException("下载地址未提供所需文件，原文件未修改。",failure);
                }
                // Wait silently for network recovery until success or explicit user cancellation.
                await Task.Delay(TimeSpan.FromMilliseconds(Math.Min(30000,options.RetryDelay.TotalMilliseconds*Math.Min(++round,15))),ct);
            }
        }
        finally{if(File.Exists(temp))File.Delete(temp);}
    }

    private static HttpClient CreateOwnedClient(NetworkSettings? network)
    {
        var handler=new SocketsHttpHandler{ConnectTimeout=TimeSpan.FromSeconds(30)};
        if(!string.IsNullOrWhiteSpace(network?.ProxyAddress))
        {
            handler.Proxy=new WebProxy(network.ProxyAddress);
            handler.UseProxy=true;
        }
        return new HttpClient(handler){Timeout=Timeout.InfiniteTimeSpan};
    }

    private static async Task<HttpResponseMessage> Send(HttpClient http,HttpRequestMessage request,TimeSpan timeout,CancellationToken ct)
    {
        using var idle=CancellationTokenSource.CreateLinkedTokenSource(ct);idle.CancelAfter(timeout);
        try{return await http.SendAsync(request,HttpCompletionOption.ResponseHeadersRead,idle.Token);}
        catch(OperationCanceledException ex)when(!ct.IsCancellationRequested){throw new TransferInterrupted("连接或响应头超时。",ex);}
        catch(HttpRequestException ex)when(ex.StatusCode==null)
        {
            var tls=FindTlsFailure(ex);
            throw new TransferInterrupted(tls?"TLS 握手失败，正在重试。":"连接失败，正在重试。",ex,tls);
        }
        catch(System.Security.Authentication.AuthenticationException ex)
        {
            throw new TransferInterrupted("TLS 握手失败，正在重试。",ex,true);
        }
    }
    private static bool FindTlsFailure(Exception? error)
    {
        for(var current=error;current!=null;current=current.InnerException)
            if(current is System.Security.Authentication.AuthenticationException)return true;
        return false;
    }
    private sealed class TransferInterrupted(string message,Exception? inner=null,bool tlsFailure=false,bool slowSpeed=false):Exception(message,inner)
    {
        public bool TlsFailure{get;}=tlsFailure;
        public bool SlowSpeed{get;}=slowSpeed;
    }
}

public static class DownloadMirrors
{
    public static IReadOnlyList<Uri> Candidates(Uri source)
    {
        var urls=new List<Uri>{source};
        if(!source.IsAbsoluteUri||source.Scheme!="https"||!string.IsNullOrEmpty(source.UserInfo))return urls;
        // Hugging Face resolve URLs carry ?download=true. Keep the query when offering
        // one alternate host; the expected LFS SHA-256 still verifies the bytes.
        if(source.Host.Equals("huggingface.co",StringComparison.OrdinalIgnoreCase))
            urls.Add(new UriBuilder(source){Host="hf-mirror.com",Port=-1}.Uri);
        if(!string.IsNullOrEmpty(source.Query))return urls;
        if(source.Host=="www.python.org"&&source.AbsolutePath.StartsWith("/ftp/python/",StringComparison.Ordinal))
        {
            var path=source.AbsolutePath["/ftp/python/".Length..];
            urls.AddRange([new("https://mirrors.huaweicloud.com/python/"+path),new("https://registry.npmmirror.com/-/binary/python/"+path)]);
        }
        if(source.Host=="github.com"&&source.AbsolutePath.StartsWith("/git-for-windows/git/releases/download/",StringComparison.Ordinal))
        {
            var path=source.AbsolutePath["/git-for-windows/git/releases/download/".Length..];
            urls.AddRange([new("https://mirrors.huaweicloud.com/git-for-windows/"+path),new("https://registry.npmmirror.com/-/binary/git-for-windows/"+path)]);
        }
        if(source.Host=="github.com"&&source.AbsolutePath.Contains("/releases/download/",StringComparison.Ordinal))
            urls.Add(new("https://gh-proxy.com/"+source.AbsoluteUri));
        return urls;
    }
}
