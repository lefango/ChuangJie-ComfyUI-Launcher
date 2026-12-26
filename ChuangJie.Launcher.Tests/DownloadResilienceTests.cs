using System.Net;
using System.Net.Http.Headers;
using System.Security.Authentication;
using System.Security.Cryptography;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class DownloadResilienceTests
{
    public static IEnumerable<TestCase> Cases=>[
        new("resilience/download resumes interrupted body",Resume),
        new("resilience/download restarts when Range is ignored",IgnoreRange),
        new("resilience/download switches source after HTTP failure",SwitchSource),
        new("resilience/download switches source after integrity failure",SwitchAfterBadHash),
        new("resilience/download never replaces original on hash mismatch",BadHash),
        new("resilience/download idle timeout retries",IdleTimeout),
        new("resilience/download cancellation does not retry",Cancel),
        new("resilience/download does not concatenate changed entities",ChangedEntity),
        new("resilience/download slow ongoing transfer outlives idle timeout",SlowTransfer),
        new("resilience/download changes source after sustained low throughput",SlowSpeedFallback),
        new("resilience/download retries intermittent TLS handshake failures",TlsRetry),
        new("resilience/download stops after repeated TLS handshake failures",BoundedDownloadTls),
        new("resilience/Hugging Face download offers mirror while preserving query",HuggingFaceMirror),
        new("resilience/http metadata stops after bounded TLS failures",BoundedTls)
    ];
    private static readonly byte[] Data="verified-download-content"u8.ToArray();
    private static string Hash=>Convert.ToHexString(SHA256.HashData(Data));
    private static DownloadPolicy Policy=>new(){AttemptsPerSource=2,RetryDelay=TimeSpan.Zero,IdleTimeout=TimeSpan.FromMilliseconds(100)};
    private static string Target()=>Path.Combine(Test.Fixture("resilient-download"),"target.bin");
    private static HttpResponseMessage Full(byte[]? bytes=null)=>new(HttpStatusCode.OK){Content=new ByteArrayContent(bytes??Data),Headers={ETag=new EntityTagHeaderValue("\"v1\"")}};
    private static HttpResponseMessage Partial(HttpRequestMessage req,string tag="\"v1\"")
    {
        var offset=req.Headers.Range!.Ranges.Single().From!.Value;
        var r=new HttpResponseMessage(HttpStatusCode.PartialContent){Content=new ByteArrayContent(Data[(int)offset..])};
        r.Headers.ETag=new(tag);r.Content.Headers.ContentRange=new ContentRangeHeaderValue(offset,Data.Length-1,Data.Length);return r;
    }
    private static async Task Resume()
    {
        var calls=0;
        using var http=new HttpClient(new Handler(req=>{
            if(++calls==1){var r=Full();r.Content=new StreamContent(new InterruptedStream(Data));r.Content.Headers.ContentLength=Data.Length;return r;}
            Test.Equal(5L,req.Headers.Range!.Ranges.Single().From!.Value);Test.Equal("\"v1\"",req.Headers.IfRange!.EntityTag!.Tag);return Partial(req);
        }));
        var target=Target();await new DownloadService(http,Policy).DownloadAsync(new("https://a.test/file"),target,expectedSha256:Hash);
        Test.Equal(2,calls);Test.True((await File.ReadAllBytesAsync(target)).SequenceEqual(Data));Test.Equal(1,Directory.GetFiles(Path.GetDirectoryName(target)!).Length);
    }
    private static async Task IgnoreRange()
    {
        var calls=0;using var http=new HttpClient(new Handler(_=>{
            if(++calls==1){var r=Full();r.Content=new StreamContent(new InterruptedStream(Data));r.Content.Headers.ContentLength=Data.Length;return r;}return Full();}));
        var target=Target();await new DownloadService(http,Policy).DownloadAsync(new("https://a.test/file"),target,expectedSha256:Hash);Test.True((await File.ReadAllBytesAsync(target)).SequenceEqual(Data));
    }
    private static async Task SwitchSource()
    {
        var hosts=new List<string>();using var http=new HttpClient(new Handler(req=>{hosts.Add(req.RequestUri!.Host);return req.RequestUri.Host=="a.test"?new(HttpStatusCode.ServiceUnavailable):Full();}));
        var target=Target();await new DownloadService(http,Policy).DownloadFromSourcesAsync([new("https://a.test/file"),new("https://b.test/file")],target,expectedSha256:Hash);
        Test.True(hosts.Contains("b.test"));Test.True((await File.ReadAllBytesAsync(target)).SequenceEqual(Data));
    }
    private static async Task BadHash()
    {
        var calls=0;using var http=new HttpClient(new Handler(_=>{calls++;return Full("tampered"u8.ToArray());}));var target=Target();await File.WriteAllTextAsync(target,"original");
        await Test.ThrowsAsync<InvalidDataException>(()=>new DownloadService(http,Policy).DownloadAsync(new("https://a.test/file"),target,expectedSha256:Hash));
        Test.Equal(1,calls);Test.Equal("original",await File.ReadAllTextAsync(target));Test.Equal(1,Directory.GetFiles(Path.GetDirectoryName(target)!).Length);
    }
    private static async Task SwitchAfterBadHash()
    {
        var hosts=new List<string>();using var http=new HttpClient(new Handler(req=>{hosts.Add(req.RequestUri!.Host);return req.RequestUri.Host=="a.test"?Full("tampered"u8.ToArray()):Full();}));
        var target=Target();await new DownloadService(http,Policy).DownloadFromSourcesAsync([new("https://a.test/file"),new("https://b.test/file")],target,expectedSha256:Hash);
        Test.True(hosts.Contains("b.test"));Test.True((await File.ReadAllBytesAsync(target)).SequenceEqual(Data));
    }
    private static async Task IdleTimeout()
    {
        var calls=0;using var http=new HttpClient(new Handler(_=>++calls==1?new(HttpStatusCode.OK){Content=new StreamContent(new DelayedStream(Data,1000))}:Full()));
        await new DownloadService(http,Policy).DownloadAsync(new("https://a.test/file"),Target(),expectedSha256:Hash);Test.Equal(2,calls);
    }
    private static async Task Cancel()
    {
        var calls=0;using var http=new HttpClient(new Handler(_=>{calls++;return new(HttpStatusCode.OK){Content=new StreamContent(new DelayedStream(Data,1000))};}));
        using var cts=new CancellationTokenSource(30);var target=Target();
        await Test.ThrowsAsync<OperationCanceledException>(()=>new DownloadService(http,Policy).DownloadAsync(new("https://a.test/file"),target,ct:cts.Token));Test.Equal(1,calls);Test.Equal(0,Directory.GetFiles(Path.GetDirectoryName(target)!).Length);
    }
    private static async Task ChangedEntity()
    {
        var calls=0;using var http=new HttpClient(new Handler(req=>{
            calls++;if(calls==1){var r=Full();r.Content=new StreamContent(new InterruptedStream(Data));r.Content.Headers.ContentLength=Data.Length;return r;}
            return req.Headers.Range==null?Full():Partial(req,"\"v2\"");}));
        var target=Target();await new DownloadService(http,Policy with{AttemptsPerSource=3}).DownloadAsync(new("https://a.test/file"),target,expectedSha256:Hash);Test.Equal(3,calls);
    }
    private static async Task SlowTransfer()
    {
        using var http=new HttpClient(new Handler(_=>new(HttpStatusCode.OK){Content=new StreamContent(new DelayedStream(Data,20))}));
        var target=Target();await new DownloadService(http,Policy).DownloadAsync(new("https://a.test/file"),target,expectedSha256:Hash);Test.True((await File.ReadAllBytesAsync(target)).SequenceEqual(Data));
    }
    private static async Task SlowSpeedFallback()
    {
        var hosts=new List<string>();
        using var http=new HttpClient(new Handler(request=>
        {
            hosts.Add(request.RequestUri!.Host);
            if(request.RequestUri.Host!="slow.test")return Full();
            var response=new HttpResponseMessage(HttpStatusCode.OK){Content=new StreamContent(new DelayedStream(Data,20))};
            response.Content.Headers.ContentLength=Data.Length;
            return response;
        }));
        var target=Target();
        var policy=Policy with{MinimumBytesPerSecond=100,SlowSpeedWindow=TimeSpan.FromMilliseconds(40)};
        await new DownloadService(http,policy).DownloadFromSourcesAsync(
            [new("https://slow.test/file"),new("https://fast.test/file")],target,expectedSha256:Hash);
        Test.True(hosts.SequenceEqual(["slow.test","fast.test"]));
        Test.True((await File.ReadAllBytesAsync(target)).SequenceEqual(Data));
    }
    private static async Task TlsRetry()
    {
        var calls=0;using var http=new HttpClient(new Handler(_=>{
            if(++calls==1)throw new HttpRequestException("SSL handshake failed",new AuthenticationException("TLS"));
            return Full();
        }));
        var target=Target();
        await new DownloadService(http,Policy).DownloadAsync(new("https://a.test/file"),target,expectedSha256:Hash);
        Test.Equal(2,calls);Test.True((await File.ReadAllBytesAsync(target)).SequenceEqual(Data));
    }
    private static async Task BoundedDownloadTls()
    {
        var calls=0;using var http=new HttpClient(new Handler(_=>{
            calls++;
            throw new HttpRequestException("SSL connection failed",new AuthenticationException("fixture TLS failure"));
        }));
        var target=Target();await File.WriteAllTextAsync(target,"original");
        await Test.ThrowsAsync<HttpRequestException>(()=>new DownloadService(http,Policy with{
            AttemptsPerSource=2,MaxConsecutiveTlsFailures=3
        }).DownloadAsync(new("https://a.test/file"),target,expectedSha256:Hash));
        Test.Equal(3,calls);Test.Equal("original",await File.ReadAllTextAsync(target));
        Test.Equal(1,Directory.GetFiles(Path.GetDirectoryName(target)!).Length);
    }
    private static Task HuggingFaceMirror()
    {
        var source=new Uri("https://huggingface.co/owner/repo/resolve/0123456789012345678901234567890123456789/file.gguf?download=true");
        var candidates=DownloadMirrors.Candidates(source);
        Test.True(candidates.Any(uri=>uri.Host=="hf-mirror.com"&&uri.Query=="?download=true"));
        Test.Equal(source.AbsolutePath,candidates.Single(uri=>uri.Host=="hf-mirror.com").AbsolutePath);
        return Task.CompletedTask;
    }
    private static async Task BoundedTls()
    {
        var calls=0;
        using var http=new HttpClient(new Handler(_=>{
            calls++;
            throw new HttpRequestException("SSL connection failed",new AuthenticationException("fixture inner TLS failure"));
        }));
        await Test.ThrowsAsync<HttpRequestException>(()=>HttpRecovery.SendAsync(
            http,()=>new(HttpMethod.Get,"https://a.test/metadata"),retryDelay:TimeSpan.Zero,maxAttempts:3));
        Test.Equal(3,calls);
    }
    private sealed class Handler(Func<HttpRequestMessage,HttpResponseMessage> action):HttpMessageHandler
    {protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage req,CancellationToken ct)=>Task.FromResult(action(req));}
    private sealed class InterruptedStream(byte[] data):MemoryStream(data)
    {
        public override ValueTask<int> ReadAsync(Memory<byte> buffer,CancellationToken ct=default)
        {if(Position>=5)throw new IOException("connection reset");return base.ReadAsync(buffer[..Math.Min(5,buffer.Length)],ct);}
    }
    private sealed class DelayedStream(byte[] data,int delay):MemoryStream(data)
    {
        public override async ValueTask<int> ReadAsync(Memory<byte> buffer,CancellationToken ct=default)
        {await Task.Delay(delay,ct);return await base.ReadAsync(buffer[..Math.Min(1,buffer.Length)],ct);}
    }
}
