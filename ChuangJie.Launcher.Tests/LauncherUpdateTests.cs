using System.Net;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Security.Cryptography;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;
public static class LauncherUpdateTests
{
    private static readonly byte[] Payload = [77,90,1,2,3,4];
    private static readonly string Hash=Convert.ToHexString(SHA256.HashData(Payload)).ToLowerInvariant();
    private static string Release(string version="0.1.10",string? digest=null,string? url=null,bool draft=false,bool pre=false,long? size=null)=>JsonSerializer.Serialize(new {
        tag_name="v"+version,draft,prerelease=pre,body=$"# 创界 ComfyUI 启动器 {version}\n\n## 软件用途\n独立管理 ComfyUI。\n\n## 本次更新\n改进版本管理。",assets=new[]{new{name=$"ChuangJie-ComfyUI-Launcher-{version}-win-x64-Setup.exe",state="uploaded",size=size??Payload.Length,digest=digest??"sha256:"+Hash,browser_download_url=url??$"https://github.com/lefango/ChuangJie-ComfyUI-Launcher/releases/download/v{version}/ChuangJie-ComfyUI-Launcher-{version}-win-x64-Setup.exe"}}});
    private static string NamespacedRelease(string version="0.1.10",string? digest=null,string? url=null,bool draft=false,bool pre=false,long? size=null)=>JsonSerializer.Serialize(new {
        tag_name="launcher-v"+version,name="创界 ComfyUI 启动器 "+version,draft,prerelease=pre,body=$"# 创界 ComfyUI 启动器 {version}\n\n## 软件用途\n独立管理 ComfyUI。\n\n## 本次更新\n改进版本管理。",assets=new[]{new{name=$"ChuangJie-ComfyUI-Launcher-{version}-win-x64-Setup.exe",state="uploaded",size=size??Payload.Length,digest=digest??"sha256:"+Hash,browser_download_url=url??$"https://github.com/lefango/comfyui/releases/download/launcher-v{version}/ChuangJie-ComfyUI-Launcher-{version}-win-x64-Setup.exe"}}});
    private static string NamespacedList(params string[] versions)=>"["+string.Join(",",versions.Select(version=>NamespacedRelease(version)))+"]";
    private static string ReleasePageMetadata(string version="0.1.10",long size=6,string? digest=null)
    {
        var name=$"ChuangJie-ComfyUI-Launcher-{version}-win-x64-Setup.exe";
        return $"<html><div data-test-selector=\"body-content\"><h1>创界 ComfyUI 启动器 {version}</h1><h2>软件用途</h2><p>独立管理 ComfyUI。</p><h2>本次更新</h2><p>改进版本管理。</p><details><p>CHUANGJIE_UPDATE_V1|{version}|{name}|{size}|{digest??Hash}</p></details></div></html>";
    }
    private static string NamespacedReleasePageMetadata(string version="0.1.10",long size=6,string? digest=null)
    {
        var name=$"ChuangJie-ComfyUI-Launcher-{version}-win-x64-Setup.exe";
        return $"<html><article><a href=\"/lefango/comfyui/releases/tag/launcher-v{version}\">创界 ComfyUI 启动器 {version}</a><div data-test-selector=\"body-content\"><h1>创界 ComfyUI 启动器 {version}</h1><h2>软件用途</h2><p>独立管理 ComfyUI。</p><h2>本次更新</h2><p>改进版本管理。</p><details><p>CHUANGJIE_UPDATE_V1|{version}|{name}|{size}|{digest??Hash}</p></details></div></article></html>";
    }
    private static string WithBody(string json,string body){var node=JsonNode.Parse(json)!;node["body"]=body;return node.ToJsonString();}
    private sealed class Handler(string json,byte[]? bytes=null,HttpStatusCode code=HttpStatusCode.OK,string? html=null,bool rateLimited=false,Uri? pageUri=null):HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken ct)
        {
            var uri=request.RequestUri!;
            Test.True(uri.Scheme=="https");
            if(uri.Host.Equals("api.github.com",StringComparison.OrdinalIgnoreCase))
            {
                Test.True(request.Headers.UserAgent.Count>0);
                if(uri.AbsolutePath==$"/repos/{LauncherUpdateService.LegacyRepository}/releases/latest")
                {
                    Test.Equal("",uri.Query);
                    var response=new HttpResponseMessage(code){Content=new StringContent(json,Encoding.UTF8,"application/json")};
                    if(rateLimited)response.Headers.TryAddWithoutValidation("X-RateLimit-Remaining","0");
                    return Task.FromResult(response);
                }
                if(uri.AbsolutePath==$"/repos/{LauncherUpdateService.Repository}/releases")
                {
                    Test.True(uri.Query.Contains("per_page=100",StringComparison.Ordinal));
                    Test.True(uri.Query.Contains("page=",StringComparison.Ordinal));
                    var response=new HttpResponseMessage(code){Content=new StringContent(json,Encoding.UTF8,"application/json")};
                    if(rateLimited)response.Headers.TryAddWithoutValidation("X-RateLimit-Remaining","0");
                    return Task.FromResult(response);
                }
                throw new InvalidOperationException($"Unexpected GitHub API path: {uri}");
            }
            if(uri.AbsolutePath==$"/{LauncherUpdateService.LegacyRepository}/releases/latest")
            {
                Test.True(uri.Host.Equals("github.com",StringComparison.OrdinalIgnoreCase));
                Test.Equal("",uri.Query);
                var match=System.Text.RegularExpressions.Regex.Match(html??"",@"CHUANGJIE_UPDATE_V1\|(?<version>\d+\.\d+\.\d+)");
                var version=match.Success?match.Groups["version"].Value:"0.1.10";
                request.RequestUri=pageUri??new Uri($"https://github.com/{LauncherUpdateService.LegacyRepository}/releases/tag/v{version}");
                return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK){Content=new StringContent(html??"",Encoding.UTF8,"text/html"),RequestMessage=request});
            }
            if(uri.AbsolutePath==$"/{LauncherUpdateService.Repository}/releases")
            {
                Test.True(uri.Host.Equals("github.com",StringComparison.OrdinalIgnoreCase));
                Test.Equal("?q=launcher-v",uri.Query);
                request.RequestUri=pageUri??new Uri($"https://github.com/{LauncherUpdateService.Repository}/releases/tag/launcher-v0.1.10");
                return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK){Content=new StringContent(html??"",Encoding.UTF8,"text/html"),RequestMessage=request});
            }
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK){Content=new ByteArrayContent(bytes??Payload)});
        }
    }
    private static async Task<LauncherUpdate?> Check(string json,Version? current=null,HttpStatusCode code=HttpStatusCode.OK,string? html=null,bool rateLimited=false,Uri? pageUri=null)
    {using var http=new HttpClient(new Handler(json,code:code,html:html,rateLimited:rateLimited,pageUri:pageUri));return await new LauncherUpdateService(http).CheckLegacyAsync(current??new Version(0,1,2));}
    private static async Task<LauncherUpdate?> CheckSource(string json,Version? current=null,HttpStatusCode code=HttpStatusCode.OK,string? html=null,bool rateLimited=false,Uri? pageUri=null)
    {using var http=new HttpClient(new Handler(json,code:code,html:html,rateLimited:rateLimited,pageUri:pageUri));return await new LauncherUpdateService(http).CheckAsync(current??new Version(0,1,2));}
    public static IEnumerable<TestCase> Cases=>[
        new("LauncherUpdate defers installation while ComfyUI or management tasks are active",()=>
        {
            var policy=typeof(LauncherUpdateService).GetMethod("CanApplyAutomatically");
            Test.True(policy!=null,"自动安装必须以 ComfyUI 状态和当前任务共同决定");
            foreach(var state in Enum.GetValues<LaunchState>())
            {
                var expected=state is LaunchState.Stopped or LaunchState.Failed;
                Test.Equal(expected,(bool)policy!.Invoke(null,[state,false])!);
                Test.True(!(bool)policy.Invoke(null,[state,true])!,"管理任务未结束时不能安装");
            }
            return Task.CompletedTask;
        }),
        new("LauncherUpdate numeric version comparison",async()=>{var u=await Check(Release());Test.Equal(new Version(0,1,10),u!.Version);Test.True(u.ReleaseNotes.Contains("改进版本管理"));}),
        new("LauncherUpdate same and older versions skipped",async()=>{Test.True(await Check(Release("0.1.2"))==null);Test.True(await Check(Release("0.1.1"))==null);}),
        new("LauncherUpdate rejects draft and preview",async()=>{await Test.ThrowsAsync<InvalidDataException>(()=>Check(Release(draft:true)));await Test.ThrowsAsync<InvalidDataException>(()=>Check(Release(pre:true)));}),
        new("LauncherUpdate rejects missing or malformed digest",async()=>{await Test.ThrowsAsync<InvalidDataException>(()=>Check(Release(digest:"")));await Test.ThrowsAsync<InvalidDataException>(()=>Check(Release(digest:"sha256:bad")));}),
        new("LauncherUpdate rejects mismatched release notes version",async()=>await Test.ThrowsAsync<InvalidDataException>(()=>Check(WithBody(Release(),"# 创界 ComfyUI 启动器 0.1.9\n\n## 软件用途\n用途\n\n## 本次更新\n更新")))),
        new("LauncherUpdate rejects empty release notes section",async()=>await Test.ThrowsAsync<InvalidDataException>(()=>Check(WithBody(Release(),"# 创界 ComfyUI 启动器 0.1.10\n\n## 软件用途\n用途\n\n## 本次更新\n")))),
        new("LauncherUpdate rejects foreign and HTTP assets",async()=>{await Test.ThrowsAsync<InvalidDataException>(()=>Check(Release(url:"https://example.org/setup.exe")));await Test.ThrowsAsync<InvalidDataException>(()=>Check(Release(url:"http://github.com/lefango/setup.exe")));}),
        new("LauncherUpdate rejects missing and duplicate installers",async()=>{var json=Release();using var parsed=JsonDocument.Parse(json);var a=parsed.RootElement.GetProperty("assets")[0].GetRawText();await Test.ThrowsAsync<InvalidDataException>(()=>Check(json.Replace(a,"")));await Test.ThrowsAsync<InvalidDataException>(()=>Check(json.Replace(a,a+","+a)));}),
        new("LauncherUpdate rejects non EXE payload",async()=>{byte[] bytes=[1,2,3,4];var digest="sha256:"+Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant();using var http=new HttpClient(new Handler(Release(digest:digest,size:4),bytes));var service=new LauncherUpdateService(http);var u=(await service.CheckLegacyAsync(new(0,1,2)))!;var dir=Test.Fixture("not-exe");await Test.ThrowsAsync<InvalidDataException>(()=>service.DownloadAsync(u,dir));Test.Equal(0,Directory.GetFiles(dir).Length);}),
        new("LauncherUpdate cancelled check",async()=>{using var http=new HttpClient(new Handler("[]"));using var cancel=new CancellationTokenSource();cancel.Cancel();await Test.ThrowsAsync<OperationCanceledException>(()=>new LauncherUpdateService(http).CheckAsync(new(0,1,2),cancel.Token));}),
        new("LauncherUpdate not published yet",async()=>Test.True(await Check("{}",code:HttpStatusCode.NotFound)==null)),
        new("LauncherUpdate falls back to release page on API rate limit",async()=>{var u=await Check("{}",code:HttpStatusCode.Forbidden,html:ReleasePageMetadata(),rateLimited:true);Test.Equal(new Version(0,1,10),u!.Version);Test.Equal(6L,u.Size);Test.Equal(Hash,u.Sha256);Test.Equal("https://github.com/lefango/ChuangJie-ComfyUI-Launcher/releases/download/v0.1.10/ChuangJie-ComfyUI-Launcher-0.1.10-win-x64-Setup.exe",u.DownloadUrl.AbsoluteUri);}),
        new("LauncherUpdate recognizes rate limiting from API response body",async()=>{var u=await Check("{\"message\":\"API rate limit exceeded\"}",code:HttpStatusCode.Forbidden,html:ReleasePageMetadata());Test.Equal(new Version(0,1,10),u!.Version);}),
        new("LauncherUpdate rejects missing or duplicate fallback metadata",async()=>{await Test.ThrowsAsync<InvalidDataException>(()=>Check("{}",code:HttpStatusCode.Forbidden,html:"<html>no metadata</html>",rateLimited:true));var marker=ReleasePageMetadata();await Test.ThrowsAsync<InvalidDataException>(()=>Check("{}",code:HttpStatusCode.Forbidden,html:marker+marker,rateLimited:true));}),
        new("LauncherUpdate rejects malformed fallback metadata",async()=>{var page=ReleasePageMetadata(digest:"bad");await Test.ThrowsAsync<InvalidDataException>(()=>Check("{}",code:HttpStatusCode.Forbidden,html:page,rateLimited:true));}),
        new("LauncherUpdate rejects fallback from mismatched or foreign page",async()=>{var foreign=new Uri("https://example.org/lefango/ChuangJie-ComfyUI-Launcher/releases/tag/v0.1.10");await Test.ThrowsAsync<InvalidDataException>(()=>Check("{}",code:HttpStatusCode.Forbidden,html:ReleasePageMetadata(),rateLimited:true,pageUri:foreign));}),
        new("LauncherUpdate ordinary forbidden response remains failure",async()=>await Test.ThrowsAsync<HttpRequestException>(()=>Check("{}",code:HttpStatusCode.Forbidden,html:ReleasePageMetadata()))),
        new("LauncherUpdate also falls back on HTTP 429",async()=>{var u=await Check("{}",code:HttpStatusCode.TooManyRequests,html:ReleasePageMetadata());Test.Equal(new Version(0,1,10),u!.Version);}),
        new("LauncherUpdate verifies download",async()=>{using var http=new HttpClient(new Handler(Release()));var service=new LauncherUpdateService(http);var u=(await service.CheckLegacyAsync(new(0,1,2)))!;var path=await service.DownloadAsync(u,Test.Fixture("update"));Test.True(File.ReadAllBytes(path).SequenceEqual(Payload));}),
        new("LauncherUpdate hash mismatch never installs",async()=>{using var http=new HttpClient(new Handler(Release(),[77,90,9,9,9,9]));var service=new LauncherUpdateService(http);var u=(await service.CheckLegacyAsync(new(0,1,2)))!;var dir=Test.Fixture("bad-update");await Test.ThrowsAsync<InvalidDataException>(()=>service.DownloadAsync(u,dir));Test.Equal(0,Directory.GetFiles(dir).Length);}),
        new("LauncherUpdate size mismatch never installs",async()=>{using var http=new HttpClient(new Handler(Release(size:100)));var service=new LauncherUpdateService(http);var u=(await service.CheckLegacyAsync(new(0,1,2)))!;var dir=Test.Fixture("size-update");await Test.ThrowsAsync<InvalidDataException>(()=>service.DownloadAsync(u,dir));Test.Equal(0,Directory.GetFiles(dir).Length);}),
        new("LauncherUpdate legacy auto install setting is ignored",()=>{var settings=JsonSerializer.Deserialize<AppSettings>("{\"AutoInstallLauncherUpdates\":true}");var saved=JsonSerializer.Serialize(settings);Test.True(!saved.Contains("AutoInstallLauncherUpdates",StringComparison.Ordinal));return Task.CompletedTask;})
        ,new("LauncherUpdate source API filters launcher tag and title",async()=>{var u=await CheckSource(NamespacedList("0.1.9","0.1.10"));Test.Equal(new Version(0,1,10),u!.Version);Test.Equal("https://github.com/lefango/comfyui/releases/download/launcher-v0.1.10/ChuangJie-ComfyUI-Launcher-0.1.10-win-x64-Setup.exe",u.DownloadUrl.AbsoluteUri);})
        ,new("LauncherUpdate source API ignores other product releases",async()=>{var other=JsonSerializer.Serialize(new{tag_name="v9.0.0",name="Other product",draft=false,prerelease=false,body="other",assets=Array.Empty<object>()});Test.True(await CheckSource("["+other+"]")==null);})
        ,new("LauncherUpdate source API falls back to namespaced search page",async()=>{var u=await CheckSource("{}",code:HttpStatusCode.Forbidden,html:NamespacedReleasePageMetadata(),rateLimited:true);Test.Equal(new Version(0,1,10),u!.Version);Test.Equal("https://github.com/lefango/comfyui/releases/download/launcher-v0.1.10/ChuangJie-ComfyUI-Launcher-0.1.10-win-x64-Setup.exe",u.DownloadUrl.AbsoluteUri);})
        ,new("LauncherUpdate source search rejects a legacy tag page",async()=>{var page=NamespacedReleasePageMetadata().Replace("launcher-v0.1.10","v0.1.10",StringComparison.Ordinal);Test.True(await CheckSource("{}",code:HttpStatusCode.Forbidden,html:page,rateLimited:true)==null);})
    ];
}
