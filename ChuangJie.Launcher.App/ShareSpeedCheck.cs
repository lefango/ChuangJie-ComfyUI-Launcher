using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Net.Http.Json;
using System.Security.Cryptography;
using System.Text.Json;
using ChuangJie.Launcher.Core;
using ImageMagick;

namespace ChuangJie.Launcher.App;

internal static class ShareSpeedCheck
{
    private const int MiB = 1024 * 1024;
    private sealed record ArchiveTicket(string Url);

    internal static async Task<HttpResponseMessage> WaitForArchive(HttpClient client,string address,CancellationToken cancellation)
    {
        while (true)
        {
            using var head = Request(client,HttpMethod.Head,address);
            var response = await client.SendAsync(head,cancellation);
            if (response.StatusCode != HttpStatusCode.Accepted)
            {
                if (response.IsSuccessStatusCode) return response;
                using (response) response.EnsureSuccessStatusCode();
            }
            response.Dispose();
            await Task.Delay(1000,cancellation);
        }
    }

    internal static async Task<byte[]> Read(HttpClient client,string address,HttpResponseMessage head,int workers,CancellationToken cancellation,
        string[]? relayHosts=null,System.Collections.Concurrent.ConcurrentDictionary<string,int>? usedHosts=null)
    {
        var size = checked((int)(head.Content.Headers.ContentLength ?? throw new InvalidDataException("缺少长度")));
        var tag = head.Headers.ETag ?? throw new InvalidDataException("缺少 ETag");
        if (workers == 1)
        {
            using var response = await client.GetAsync(address,HttpCompletionOption.ResponseHeadersRead,cancellation);
            response.EnsureSuccessStatusCode();
            if (!Equals(response.Headers.ETag,tag)) throw new InvalidDataException("文件版本变化");
            var bytes = await response.Content.ReadAsByteArrayAsync(cancellation);
            return bytes.Length == size ? bytes : throw new InvalidDataException("文件长度不符");
        }
        var result = new byte[size];
        var chunkSize = Math.Min(8 * MiB,(size + workers - 1) / workers);
        await Parallel.ForEachAsync(Enumerable.Range(0,(size + chunkSize - 1) / chunkSize),
            new ParallelOptions { MaxDegreeOfParallelism=workers,CancellationToken=cancellation },
            async (index,token) =>
            {
                var start = index * chunkSize;
                var end = Math.Min(size,start + chunkSize) - 1;
                var laneIndex = relayHosts == null ? 0 : index % (1 + relayHosts.Length);
                var resource = laneIndex == 0 ? address :
                    RelayAddress(client,address,relayHosts![laneIndex-1]);
                using var request = Request(client,HttpMethod.Get,resource);
                if (laneIndex != 0)
                {
                    request.Headers.Add("Origin",client.BaseAddress!.GetLeftPart(UriPartial.Authority));
                    request.Headers.Add("X-Share-Relay-Grant",head.Headers.GetValues("X-Share-Relay-Grant").Single());
                }
                request.Headers.IfMatch.Add(tag);
                request.Headers.Range = new RangeHeaderValue(start,end);
                using var response = await client.SendAsync(request,HttpCompletionOption.ResponseHeadersRead,token);
                var range = response.Content.Headers.ContentRange;
                if (response.StatusCode != HttpStatusCode.PartialContent || !Equals(response.Headers.ETag,tag) ||
                    range?.From != start || range.To != end || range.Length != size)
                    throw new InvalidDataException($"Range 响应不匹配，HTTP {(int)response.StatusCode}，范围 {start}-{end}。");
                await using var content = await response.Content.ReadAsStreamAsync(token);
                await content.ReadExactlyAsync(result.AsMemory(start,end - start + 1),token);
                usedHosts?.AddOrUpdate(response.RequestMessage!.RequestUri!.Host,1,(_,count) => count+1);
            });
        return result;
    }

    private static HttpRequestMessage Request(HttpClient client,HttpMethod method,string address) =>
        new(method,address) { Version=client.DefaultRequestVersion,VersionPolicy=client.DefaultVersionPolicy };

    private static string RelayAddress(HttpClient client,string address,string host) =>
        new UriBuilder(new Uri(client.BaseAddress!,address)) { Host=host }.Uri.AbsoluteUri;

    public static async Task<int> RunAsync(string evidence,bool publicTunnel,bool compareTunnelCounts)
    {
        if (compareTunnelCounts && !publicTunnel) throw new ArgumentException("隧道数量对照需要公网隧道。");
        var root = Path.Combine(Path.GetTempPath(),"chuangjie-share-speed-"+Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(evidence);
        var summary = new Dictionary<string,object> { ["mode"]=publicTunnel ? "public-quick-tunnel" : "loopback" };
        var faults = new System.Collections.Concurrent.ConcurrentQueue<string>();
        using var timeout = new CancellationTokenSource(TimeSpan.FromMinutes(compareTunnelCounts ? 20 : 10));
        var cancellation = timeout.Token;
        var library = new MaterialLibraryService(root);
        var store = new MaterialShareStore(Path.Combine(root,"data","shares"),text=>text,text=>text);
        using var gate = new SemaphoreSlim(1,1);
        var relays = Enumerable.Range(0,compareTunnelCounts ? 9 : 2).Select(_ => new ShareTunnel()).ToArray();
        var stage = "fixture";
        try
        {
            using var image = new MagickImage(MagickColors.Red,8,8);
            var cover = "data:image/png;base64,"+Convert.ToBase64String(image.ToByteArray(MagickFormat.Png));
            var expected = new Dictionary<string,byte[]>();
            foreach (var (id,mebibytes) in new[] { ("large",publicTunnel ? 40 : 105), ("extra",24) })
            {
                library.Request("material.save",JsonSerializer.SerializeToElement(new { id,name=id,categoryId="",cover }));
                var relative = library.ReadRaw().Materials.Single(item => item.Id == id).Cover!;
                var path = library.ResolveLibraryPath(relative);
                await using (var output = new FileStream(path,FileMode.Append,FileAccess.Write,FileShare.None,65536,FileOptions.Asynchronous))
                {
                    var random = new Random(mebibytes);
                    var block = new byte[MiB];
                    for (var index = 0; index < mebibytes; index++)
                    {
                        random.NextBytes(block);
                        await output.WriteAsync(block,cancellation);
                    }
                }
                await using var input = File.OpenRead(path);
                expected.Add(id+".png",await SHA256.HashDataAsync(input,cancellation));
            }
            var password = Convert.ToHexString(RandomNumberGenerator.GetBytes(16));
            var share = store.Create(new ShareSelection(true,[],[]),1,"hours","合成数据测速",password,false);
            using var tunnel = new ShareTunnel();
            await using var server = new ShareServer(store,library,gate,Path.Combine(root,"logs"),faults.Enqueue,
                () => new(tunnel.Address,relays.Select(relay => relay.Address).OfType<Uri>().ToArray()));
            var origin = await server.StartAsync(cancellation);
            using var bootstrap = new HttpClient();
            var startupErrors = new System.Collections.Concurrent.ConcurrentQueue<string>();
            if (publicTunnel)
            {
                stage = "start-quick-tunnel";
                var local = origin;
                var cache = Path.Combine(root,"tunnel");
                for (var attempt = 0; ; attempt++)
                {
                    try { await tunnel.StartAsync(local,cache,bootstrap,cancellation); break; }
                    catch (IOException) when (attempt < 2)
                    {
                        await Task.Delay(2000,cancellation);
                    }
                }
                foreach (var relay in relays)
                {
                    for (var attempt = 0; relay.Address == null; attempt++)
                    {
                        try { await relay.StartAsync(local,cache,bootstrap,cancellation); }
                        catch (Exception ex) when (attempt < 5)
                        {
                            startupErrors.Enqueue(ex.Message);
                            await Task.Delay(1500,cancellation);
                        }
                    }
                }
                origin = tunnel.Address ?? throw new IOException("公网隧道已关闭。");
                summary["publicHosts"] = new[] { origin.Host }.Concat(relays.Select(relay => relay.Address?.Host).OfType<string>()).ToArray();
                summary["startupErrors"] = startupErrors.ToArray();
                if (compareTunnelCounts && ((string[])summary["publicHosts"]).Distinct().Count() != 10)
                    throw new IOException("对照测速需要 10 条独立公网隧道。");
                Console.WriteLine($"公网隧道已建立：{((string[])summary["publicHosts"]).Length} 条。");
            }
            var cookies = new CookieContainer();
            using var client = new HttpClient(new HttpClientHandler { CookieContainer=cookies,AllowAutoRedirect=false })
            {
                BaseAddress=origin,Timeout=TimeSpan.FromMinutes(3),
                DefaultRequestVersion=HttpVersion.Version20,DefaultVersionPolicy=HttpVersionPolicy.RequestVersionOrLower
            };
            var route = $"/s/{share.Token}/";
            stage = "public-share-ready";
            for (var attempt = 0; ; attempt++)
            {
                try
                {
                    using var page = await client.GetAsync(route,cancellation);
                    if (page.IsSuccessStatusCode) break;
                    if (attempt == 19) page.EnsureSuccessStatusCode();
                }
                catch (HttpRequestException) when (attempt < 19) {}
                await Task.Delay(1500,cancellation);
            }
            stage = "unlock";
            using var unlock = new HttpRequestMessage(HttpMethod.Post,route+"unlock") { Content=JsonContent.Create(new { password }) };
            unlock.Headers.Add("X-Share-Request","1");
            using var unlocked = await client.SendAsync(unlock,cancellation);
            unlocked.EnsureSuccessStatusCode();
            if (!publicTunnel && unlocked.Headers.TryGetValues("Set-Cookie",out var values))
                cookies.SetCookies(origin,$"{values.Single().Split(';')[0]}; path={route}");
            stage = "single-file";
            var single = route+"download?id=large";
            using var singleHead = await WaitForArchive(client,single,cancellation);
            summary["singleFile"] = await Compare(client,single,singleHead,publicTunnel,
                bytes => SHA256.HashData(bytes).SequenceEqual(expected["large.png"]),cancellation,
                compareTunnelCounts ? [3,10] : null);
            stage = "prepare-zip";
            var prepare = Stopwatch.StartNew();
            using var batch = new HttpRequestMessage(HttpMethod.Post,route+"archive")
                { Content=JsonContent.Create(new { parallel=true }) };
            batch.Headers.Add("X-Share-Request","1");
            using var queued = await client.SendAsync(batch,cancellation);
            if (queued.StatusCode != HttpStatusCode.Accepted) throw new IOException($"准备 ZIP 返回 HTTP {(int)queued.StatusCode}。");
            var ticket = await queued.Content.ReadFromJsonAsync<ArchiveTicket>(cancellation);
            var address = route+(ticket ?? throw new IOException("缺少 ZIP URL。")).Url;
            using var zipHead = await WaitForArchive(client,address,cancellation);
            summary["zipPrepareSeconds"] = Math.Round(prepare.Elapsed.TotalSeconds,3);
            stage = "batch-zip";
            summary["batchZip"] = await Compare(client,address,zipHead,publicTunnel,bytes =>
            {
                using var stream = new MemoryStream(bytes);
                using var zip = new ZipArchive(stream);
                return zip.Entries.Count == expected.Count && zip.Entries.All(entry =>
                {
                    using var item = entry.Open();
                    return expected.TryGetValue(entry.FullName,out var digest) && SHA256.HashData(item).SequenceEqual(digest);
                });
            },cancellation,compareTunnelCounts ? [10,3] : null);
            stage = "release-zip";
            using var released = await client.DeleteAsync(address,cancellation);
            released.EnsureSuccessStatusCode();
            summary["passed"] = faults.IsEmpty;
        }
        catch (Exception ex)
        {
            summary["passed"] = false;
            summary["failure"] = stage+" / "+ex.GetType().Name+": "+ex.Message+
                (ex.InnerException == null ? "" : " / "+ex.InnerException.Message);
        }
        finally
        {
            foreach (var relay in relays) relay.Dispose();
            if (Directory.Exists(root)) Directory.Delete(root,true);
        }
        summary["serverErrors"] = faults.ToArray();
        await File.WriteAllTextAsync(Path.Combine(evidence,"share-speed.json"),
            JsonSerializer.Serialize(summary,new JsonSerializerOptions { WriteIndented=true }));
        return (bool)summary["passed"] ? 0 : 1;
    }

    private static async Task<object[]> Compare(HttpClient client,string address,HttpResponseMessage head,bool publicTunnel,
        Func<byte[],bool> verify,CancellationToken cancellation,int[]? tunnelCounts=null)
    {
        string[] lanes = head.Headers.TryGetValues("X-Share-Relays",out var values) ?
            values.Single().Split(',',StringSplitOptions.RemoveEmptyEntries) : [];
        if (publicTunnel && (lanes.Length == 0 || tunnelCounts?.Max() > lanes.Length+1))
            throw new IOException("可用公网辅助隧道数量不足。");
        await Task.WhenAll(lanes.Select(async lane =>
        {
            var origin = client.BaseAddress!.GetLeftPart(UriPartial.Authority);
            using var preflight = Request(client,HttpMethod.Options,RelayAddress(client,address,lane));
            preflight.Headers.Add("Origin",origin);
            preflight.Headers.Add("Access-Control-Request-Method","GET");
            preflight.Headers.Add("Access-Control-Request-Headers","range,if-match,x-share-relay-grant");
            using var response = await client.SendAsync(preflight,cancellation);
            if (response.StatusCode != HttpStatusCode.NoContent ||
                !response.Headers.TryGetValues("Access-Control-Allow-Origin",out var allowed) || allowed.Single() != origin)
                throw new IOException($"辅助线路 CORS 预检返回 HTTP {(int)response.StatusCode}。");
        }));
        var results = new List<object>();
        foreach (var count in tunnelCounts ?? (publicTunnel ? [1,lanes.Length+1] : [0,0]))
        {
            var workers = !publicTunnel && results.Count == 0 ? 1 : 10;
            var relayHosts = publicTunnel ? lanes.Take(count-1).ToArray() : null;
            var usedHosts = new System.Collections.Concurrent.ConcurrentDictionary<string,int>();
            var watch = Stopwatch.StartNew();
            var bytes = await Read(client,address,head,workers,cancellation,relayHosts,usedHosts);
            var seconds = watch.Elapsed.TotalSeconds;
            if (!verify(bytes)) throw new InvalidDataException("下载后的 SHA-256 与合成原件不符。");
            if (relayHosts != null && usedHosts.Count != 1+relayHosts.Length)
                throw new InvalidDataException("测速请求未覆盖已公布的全部公网线路。");
            var measurement = new { workers,tunnels=count,bytes=bytes.Length,seconds=Math.Round(seconds,3),
                MiBPerSecond=Math.Round(bytes.Length / (double)MiB / seconds,2),httpVersion=head.Version.ToString(),
                sha256=Convert.ToHexStringLower(SHA256.HashData(bytes)),hosts=usedHosts };
            results.Add(measurement);
            Console.WriteLine(JsonSerializer.Serialize(measurement));
        }
        return results.ToArray();
    }
}
