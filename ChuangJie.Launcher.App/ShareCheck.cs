using System.IO;
using System.IO.Compression;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Net.Http.Json;
using System.Text.Json;
using ChuangJie.Launcher.Core;
using ImageMagick;

namespace ChuangJie.Launcher.App;

internal static class ShareCheck
{
    private sealed record ArchiveTicket(string Url, string? Name);
    public static async Task<int> RunAsync(string evidenceRoot)
    {
        var root=Path.Combine(Path.GetTempPath(),"chuangjie-share-check-"+Guid.NewGuid().ToString("N"));
        var evidence=Path.GetFullPath(evidenceRoot);
        Directory.CreateDirectory(evidence);
        var result=new Dictionary<string,object>();
        var serverErrors=new List<string>();
        ShareServer? server=null;
        var step="init";
        try
        {
            var library=new MaterialLibraryService(root);
            var png=Convert.ToBase64String(new MagickImage(MagickColors.Red,8,8).ToByteArray(MagickFormat.Png));
            var category=library.Request("category.save",JsonSerializer.SerializeToElement(new{id="cat",name="分类",parent="",cover="data:image/png;base64,"+png}));
            library.Request("material.save",JsonSerializer.SerializeToElement(new{id="one",name="图片",categoryId="cat",note="公开提示词",cover="data:image/png;base64,"+png}));
            var store=new MaterialShareStore(Path.Combine(root,"data","shares"),value=>value,value=>value);
            var share=store.Create(new ShareSelection(false,new(){["cat"]=true},new()),1,"hours","备注","pw",false);
            var logs=Path.Combine(root,"logs");
            var primary=new Uri("https://share-test.trycloudflare.com");
            var relays=Enumerable.Range(1,9).Select(index => new Uri($"https://share-test-relay-{index}.trycloudflare.com")).ToArray();
            server=new ShareServer(store,library,new SemaphoreSlim(1,1),logs,serverErrors.Add,()=>new(primary,relays));
            var origin=await server.StartAsync(CancellationToken.None);
            var handler=new HttpClientHandler { CookieContainer=new CookieContainer(),AllowAutoRedirect=false };
            using var client=new HttpClient(handler) { BaseAddress=origin,Timeout=TimeSpan.FromSeconds(30) };
            step="page";
            var page=await client.GetAsync($"/s/{share.Token}/");
            result["page"]=page.StatusCode==HttpStatusCode.OK&&(await page.Content.ReadAsStringAsync()).Contains("素材分享");
            step="catalog";
            var catalog=await client.GetFromJsonAsync<JsonElement>($"/s/{share.Token}/catalog");
            result["catalog"]=catalog.GetProperty("materials").GetArrayLength()==1&&catalog.GetProperty("unlocked").GetBoolean()==false;
            step="locked";
            result["lockedDownload"]=(await client.GetAsync($"/s/{share.Token}/download?id=one")).StatusCode==HttpStatusCode.Unauthorized;
            using var lockedHead=new HttpRequestMessage(HttpMethod.Head,$"/s/{share.Token}/download?id=one");
            using var lockedRange=new HttpRequestMessage(HttpMethod.Get,$"/s/{share.Token}/download?id=one");
            lockedRange.Headers.Range=new RangeHeaderValue(0,3);
            using var lockedHeadResponse=await client.SendAsync(lockedHead);
            using var lockedRangeResponse=await client.SendAsync(lockedRange);
            result["lockedRanges"]=lockedHeadResponse.StatusCode==HttpStatusCode.Unauthorized &&
                lockedRangeResponse.StatusCode==HttpStatusCode.Unauthorized;
            step="wrong";
            using var wrongRequest=new HttpRequestMessage(HttpMethod.Post,$"/s/{share.Token}/unlock") { Content=JsonContent.Create(new{password="bad"}) };
            wrongRequest.Headers.Add("X-Share-Request","1");
            var wrong=await client.SendAsync(wrongRequest);
            result["wrongPassword"]=wrong.StatusCode==HttpStatusCode.Unauthorized;
            step="unlock";
            using var request=new HttpRequestMessage(HttpMethod.Post,$"/s/{share.Token}/unlock") { Content=JsonContent.Create(new{password="pw"}) };
            request.Headers.Add("X-Share-Request","1");
            var unlocked=await client.SendAsync(request);
            var cookie=unlocked.Headers.TryGetValues("Set-Cookie",out var values)
                ? values.FirstOrDefault(value => value.StartsWith("cj-share=",StringComparison.Ordinal))?.Split(';')[0] : null;
            result["unlock"]=unlocked.StatusCode==HttpStatusCode.NoContent&&cookie!=null;
            if (cookie!=null) handler.CookieContainer.SetCookies(origin,$"{cookie}; path=/s/{share.Token}/");
            var original=await File.ReadAllBytesAsync(Path.Combine(library.RootPath,"分类","图片","图片.png"));
            step="download";
            var download=await client.GetAsync($"/s/{share.Token}/download?id=one");
            var bytes=await download.Content.ReadAsByteArrayAsync();
            result["download"]=download.StatusCode==HttpStatusCode.OK&&bytes.SequenceEqual(original);
            step="cross-tunnel";
            using var routedClient=new HttpClient(new HttpClientHandler { UseCookies=false }) { BaseAddress=origin };
            var route=$"/s/{share.Token}/";
            using var relayHead=new HttpRequestMessage(HttpMethod.Head,route+"download?id=one");
            relayHead.Headers.Host=primary.Host;
            relayHead.Headers.Add("Cookie",cookie);
            using var offer=await routedClient.SendAsync(relayHead);
            var grant=offer.Headers.GetValues("X-Share-Relay-Grant").Single();
            result["relayCount"]=offer.Headers.GetValues("X-Share-Relays").Single().Split(',').Length==9;
            Uri? targetRelay=null;
            async Task<HttpResponseMessage> RequestRelay(HttpMethod method,string resource,Uri from,string? proof,
                bool ifRange=false,Uri? relay=null)
            {
                using var message=new HttpRequestMessage(method,route+resource);
                message.Headers.Host=(targetRelay??relays[0]).Host;
                message.Headers.Add("Origin",from.GetLeftPart(UriPartial.Authority));
                if (method==HttpMethod.Options) message.Headers.Add("Access-Control-Request-Method","GET");
                else
                {
                    message.Headers.IfMatch.Add(offer.Headers.ETag!);
                    message.Headers.Range=new RangeHeaderValue(0,3);
                    if (proof!=null) message.Headers.Add("X-Share-Relay-Grant",proof);
                    if (ifRange) message.Headers.IfRange=new RangeConditionHeaderValue(new EntityTagHeaderValue("\"old\""));
                }
                return await routedClient.SendAsync(message);
            }
            using var preflight=await RequestRelay(HttpMethod.Options,"download?id=one",primary,null);
            using var viaRelay=await RequestRelay(HttpMethod.Get,"download?id=one",primary,grant);
            targetRelay=relays[^1];
            using var viaLastRelay=await RequestRelay(HttpMethod.Get,"download?id=one",primary,grant);
            targetRelay=null;
            using var noGrant=await RequestRelay(HttpMethod.Get,"download?id=one",primary,null);
            using var otherFile=await RequestRelay(HttpMethod.Get,"download?id=other",primary,grant);
            using var otherOrigin=await RequestRelay(HttpMethod.Get,"download?id=one",relays[0],grant);
            using var ignoredRange=await RequestRelay(HttpMethod.Get,"download?id=one",primary,grant,true);
            using var unregistered=new HttpRequestMessage(HttpMethod.Get,route+"catalog");
            unregistered.Headers.Host="unregistered.trycloudflare.com";
            using var deniedHost=await routedClient.SendAsync(unregistered);
            result["relayCors"]=preflight.StatusCode==HttpStatusCode.NoContent &&
                preflight.Headers.GetValues("Access-Control-Allow-Origin").Single()==primary.GetLeftPart(UriPartial.Authority);
            result["relayRange"]=viaRelay.StatusCode==HttpStatusCode.PartialContent &&
                (await viaRelay.Content.ReadAsByteArrayAsync()).SequenceEqual(original.Take(4)) &&
                viaLastRelay.StatusCode==HttpStatusCode.PartialContent &&
                (await viaLastRelay.Content.ReadAsByteArrayAsync()).SequenceEqual(original.Take(4));
            result["relayScoped"]=noGrant.StatusCode==HttpStatusCode.Unauthorized &&
                otherFile.StatusCode==HttpStatusCode.Unauthorized && otherOrigin.StatusCode==HttpStatusCode.Forbidden;
            result["relayOnlyRanges"]=ignoredRange.StatusCode==HttpStatusCode.Unauthorized &&
                deniedHost.StatusCode==HttpStatusCode.Forbidden;
            step="parallel-ranges";
            var originalPath=Path.Combine(library.RootPath,"分类","图片","图片.png");
            var fixturePath=originalPath+".fixture";
            const long largeSize=101L*1024*1024;
            var tail=new byte[] {1,3,5,7};
            await using (var large=File.Create(fixturePath))
            {
                await large.WriteAsync(original);
                large.SetLength(largeSize);
                large.Position=largeSize-tail.Length;
                await large.WriteAsync(tail);
            }
            File.Move(fixturePath,originalPath,true);
            var downloadUrl=$"/s/{share.Token}/download?id=one";
            using var headRequest=new HttpRequestMessage(HttpMethod.Head,downloadUrl);
            using var head=await client.SendAsync(headRequest);
            result["largeOriginal"]=head.StatusCode==HttpStatusCode.OK &&
                head.Content.Headers.ContentLength==largeSize && head.Headers.ETag is { IsWeak:false } &&
                head.Headers.AcceptRanges.Contains("bytes");
            async Task<bool> CheckRange(long start,byte[] expected)
            {
                using var range=new HttpRequestMessage(HttpMethod.Get,downloadUrl);
                range.Headers.Range=new RangeHeaderValue(start,start+expected.Length-1);
                if (head.Headers.ETag is { } tag) range.Headers.IfMatch.Add(tag);
                using var part=await client.SendAsync(range,HttpCompletionOption.ResponseHeadersRead);
                var contentRange=part.Content.Headers.ContentRange;
                return part.StatusCode==HttpStatusCode.PartialContent && Equals(part.Headers.ETag,head.Headers.ETag) &&
                    contentRange?.From==start && contentRange.To==start+expected.Length-1 && contentRange.Length==largeSize &&
                    (await part.Content.ReadAsByteArrayAsync()).SequenceEqual(expected);
            }
            result["parallelRanges"]=(await Task.WhenAll(CheckRange(0,original),CheckRange(largeSize-tail.Length,tail))).All(valid => valid);
            await File.WriteAllBytesAsync(fixturePath,original);
            File.Move(fixturePath,originalPath,true);
            using var stale=new HttpRequestMessage(HttpMethod.Get,downloadUrl);
            stale.Headers.Range=new RangeHeaderValue(0,3);
            stale.Headers.IfMatch.Add(head.Headers.ETag ?? new EntityTagHeaderValue("\"stale\""));
            using var rejected=await client.SendAsync(stale,HttpCompletionOption.ResponseHeadersRead);
            result["staleRangeRejected"]=rejected.StatusCode==HttpStatusCode.PreconditionFailed;
            step="preview";
            result["preview"]=(await client.GetAsync($"/s/{share.Token}/preview?id=one&folder=false")).Content.Headers.ContentType?.MediaType=="image/webp";
            step="traversal";
            result["traversal"]=(await client.GetAsync($"/s/{share.Token}/download?id=..%2F..%2Fsecret")).StatusCode==HttpStatusCode.NotFound;
            step="upload";
            result["upload"]=(await client.PostAsync($"/s/{share.Token}/upload",new StringContent("x"))).StatusCode is HttpStatusCode.NotFound or HttpStatusCode.MethodNotAllowed;
            step="batch";
            using var batch=new HttpRequestMessage(HttpMethod.Post,$"/s/{share.Token}/archive") { Content=JsonContent.Create(new{ids=new[]{"one"}}) };
            batch.Headers.Add("X-Share-Request","1");
            var prepared=await client.SendAsync(batch);
            var ticket=prepared.IsSuccessStatusCode ? await prepared.Content.ReadFromJsonAsync<ArchiveTicket>() : null;
            result["archive"]=ticket!=null;
            if (ticket!=null)
            {
                step="archive";
                var archive=await client.GetAsync($"/s/{share.Token}/{ticket.Url}");
                var archiveBytes=await archive.Content.ReadAsByteArrayAsync();
                using var zip=new ZipArchive(new MemoryStream(archiveBytes));
                result["archive"]=archive.StatusCode==HttpStatusCode.OK&&zip.Entries.Count==1;
                step="archive-single-use";
                result["archiveSingleUse"]=(await client.GetAsync($"/s/{share.Token}/{ticket.Url}")).StatusCode==HttpStatusCode.NotFound;
            }
            step="parallel-archive";
            using var parallel=new HttpRequestMessage(HttpMethod.Post,$"/s/{share.Token}/archive")
                { Content=JsonContent.Create(new { ids=new[]{"one"},parallel=true }) };
            parallel.Headers.Add("X-Share-Request","1");
            using var queued=await client.SendAsync(parallel);
            var archiveTicket=await queued.Content.ReadFromJsonAsync<ArchiveTicket>();
            if (queued.StatusCode==HttpStatusCode.Accepted && archiveTicket?.Name=="创界素材.zip")
            {
                var address=$"/s/{share.Token}/{archiveTicket.Url}";
                using var ready=await ShareSpeedCheck.WaitForArchive(client,address,CancellationToken.None);
                using var zipContent=new MemoryStream(await ShareSpeedCheck.Read(client,address,ready,10,CancellationToken.None));
                using var zip=new ZipArchive(zipContent);
                await using var entry=zip.Entries.Single().Open();
                using var extracted=new MemoryStream();
                await entry.CopyToAsync(extracted);
                result["parallelArchive"]=extracted.ToArray().SequenceEqual(original);
                using var anonymous=new HttpClient { BaseAddress=origin };
                using var noPassword=new HttpRequestMessage(HttpMethod.Get,address);
                noPassword.Headers.Range=new RangeHeaderValue(0,1);
                using var denied=await anonymous.SendAsync(noPassword);
                result["parallelArchiveLocked"]=denied.StatusCode==HttpStatusCode.Unauthorized;
                using var released=await client.DeleteAsync(address);
                using var gone=await client.GetAsync(address);
                result["parallelArchiveReleased"]=released.StatusCode==HttpStatusCode.NoContent && gone.StatusCode==HttpStatusCode.NotFound;
            }
            else result["parallelArchive"]=false;
            step="archive-selection-changed";
            using var changed=new HttpRequestMessage(HttpMethod.Post,$"/s/{share.Token}/archive")
                { Content=JsonContent.Create(new { ids=new[]{"one"},parallel=true }) };
            changed.Headers.Add("X-Share-Request","1");
            using var changeQueued=await client.SendAsync(changed);
            changeQueued.EnsureSuccessStatusCode();
            var staleArchive=await changeQueued.Content.ReadFromJsonAsync<ArchiveTicket>() ??
                throw new InvalidDataException("缺少待校验的 ZIP 票据。");
            var staleAddress=$"/s/{share.Token}/{staleArchive.Url}";
            using var readyBeforeEdit=await ShareSpeedCheck.WaitForArchive(client,staleAddress,CancellationToken.None);
            store.Change(share.Token,"edit",ShareSelection.Empty);
            using var withdrawn=await client.GetAsync(staleAddress);
            result["archiveSelectionChanged"]=withdrawn.StatusCode==HttpStatusCode.Conflict;
            step="cancel";
            store.Change(share.Token,"cancel");
            result["cancel"]=(await client.GetAsync($"/s/{share.Token}/")).StatusCode==HttpStatusCode.NotFound;
            step="logs";
            var logText=string.Join("\n",Directory.Exists(logs)?Directory.GetFiles(logs).Select(File.ReadAllText):[]);
            result["logs"]=logText.Contains("\"visit\"")&&logText.Contains("\"download\"")&&logText.Contains("\"password_failed\"")&&!logText.Contains("pw");
            result["passed"]=result.Values.OfType<bool>().All(value => value);
            result["serverErrors"]=serverErrors;
        }
        catch (Exception ex)
        {
            result["passed"]=false;
            result["error"]=step+" / "+ex.GetType().Name+": "+ex.Message;
            result["serverErrors"]=serverErrors;
        }
        finally
        {
            if (server!=null) await server.DisposeAsync();
            try { Directory.Delete(root,true); } catch (IOException) {}
        }
        await File.WriteAllTextAsync(Path.Combine(evidence,"share-check.json"),JsonSerializer.Serialize(result,new JsonSerializerOptions{WriteIndented=true}));
        return result.TryGetValue("passed",out var passed)&&passed is true ? 0 : 1;
    }
}
