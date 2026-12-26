using System.Security.Cryptography;
using System.Net;
using System.Xml;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Xml.Linq;

namespace ChuangJie.Launcher.Core;

public sealed class StableVersionCatalog(IProcessRunner runner,string cacheDirectory,NetworkSettings? network=null)
{
    private static readonly JsonSerializerOptions Json=new(){WriteIndented=true,PropertyNameCaseInsensitive=true};
    private static readonly Regex StableTag=new(@"^v?\d+(?:\.\d+){1,3}$",RegexOptions.CultureInvariant|RegexOptions.Compiled);

    public IReadOnlyList<GitReference> LoadCached(EnvironmentProfile profile)
    {
        var path=CachePath(profile);
        if(!File.Exists(path))return [];
        try
        {
            var cache=JsonSerializer.Deserialize<CacheFile>(File.ReadAllText(path),Json);
            if(cache?.SchemaVersion!=1||cache.ProfileId!=profile.Id
                ||!Path.GetFullPath(cache.ComfyPath).Equals(Path.GetFullPath(profile.ComfyPath),StringComparison.OrdinalIgnoreCase)
                ||cache.References==null)return [];
            return cache.References.Where(IsStableReference).ToArray();
        }
        catch(Exception ex)when(ex is IOException or UnauthorizedAccessException or JsonException or ArgumentException)
        {return [];}
    }

    public async Task<IReadOnlyList<GitReference>> RefreshAsync(EnvironmentProfile profile,Action<string>? log=null,CancellationToken ct=default)
    {
        var git=new GitService(runner,network,"kernel");
        await git.FetchAsync(profile,log,ct);
        return await RefreshFromCheckoutAsync(profile,ct,fetchReleaseDates:network!=null);
    }

    public async Task<IReadOnlyList<GitReference>> RefreshFromCheckoutAsync(EnvironmentProfile profile,CancellationToken ct=default,bool fetchReleaseDates=false)
    {
        var git=new GitService(runner,network,"kernel");
        var stable=(await git.ReferencesAsync(profile,ct)).Where(IsStableReference).ToArray();
        // A successful but empty/misconfigured remote must never erase the usable offline list.
        if(stable.Length==0)return LoadCached(profile);

        var published=LoadCached(profile).Where(item=>item.PublishedAt.HasValue)
            .ToDictionary(item=>item.Name,item=>item.PublishedAt!.Value,StringComparer.Ordinal);
        if(fetchReleaseDates)await ApplyReleaseDatesAsync(published,ct);
        stable=stable.Select(item=>published.TryGetValue(item.Name,out var date)?item with{PublishedAt=date}:item).ToArray();

        var path=CachePath(profile);Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var temp=path+"."+Guid.NewGuid().ToString("N")+".tmp";
        try
        {
            var snapshot=new CacheFile(1,profile.Id,Path.GetFullPath(profile.ComfyPath),stable);
            await File.WriteAllTextAsync(temp,JsonSerializer.Serialize(snapshot,Json),ct);
            ct.ThrowIfCancellationRequested();File.Move(temp,path,true);
        }
        finally{if(File.Exists(temp))File.Delete(temp);}
        return stable;
    }

    private async Task ApplyReleaseDatesAsync(Dictionary<string,DateTimeOffset> dates,CancellationToken ct)
    {
        using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);
        // Release dates enrich the already usable Git results. Keep that extra lookup bounded.
        timeout.CancelAfter(TimeSpan.FromSeconds(5));
        using var handler=new HttpClientHandler();
        if(!string.IsNullOrWhiteSpace(network?.ProxyAddress))handler.Proxy=new WebProxy(network.ProxyAddress);
        using var http=new HttpClient(handler);
        http.DefaultRequestHeaders.UserAgent.ParseAdd("ChuangJie-Launcher");
        try
        {
            // The public Atom feed avoids GitHub API rate limits. Git commit times
            // remain available for older stable tags which have left the feed.
            using var stream=await http.GetStreamAsync(
                "https://github.com/Comfy-Org/ComfyUI/releases.atom",timeout.Token);
            await ApplyReleaseFeedAsync(stream,dates,timeout.Token);
        }
        catch(Exception ex) when(!ct.IsCancellationRequested &&
            ex is HttpRequestException or IOException or OperationCanceledException or JsonException or XmlException or InvalidOperationException or KeyNotFoundException)
        {
            // An unavailable release API does not discard Git tags or known dates.
        }
    }

    private static async Task ApplyReleaseFeedAsync(Stream stream,Dictionary<string,DateTimeOffset> dates,CancellationToken ct)
    {
        var document=await XDocument.LoadAsync(stream,LoadOptions.None,ct);
        ApplyReleaseFeed(document,dates);
    }

    internal static void ApplyReleaseFeed(XDocument document,Dictionary<string,DateTimeOffset> dates)
    {
        XNamespace atom="http://www.w3.org/2005/Atom";
        foreach(var entry in document.Root?.Elements(atom+"entry")??[])
        {
            var tag=entry.Element(atom+"title")?.Value.Trim();
            var updated=entry.Element(atom+"updated")?.Value.Trim();
            if(tag!=null&&StableTag.IsMatch(tag)&&DateTimeOffset.TryParse(updated,out var date))
                dates[tag]=date;
        }
    }

    private string CachePath(EnvironmentProfile profile)
    {
        if(string.IsNullOrWhiteSpace(profile.Id))throw new ArgumentException("环境 ID 为空，不能确定内核版本缓存。",nameof(profile));
        var key=Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(profile.Id))).ToLowerInvariant();
        return Path.Combine(cacheDirectory,key+".json");
    }

    private static bool IsStableReference(GitReference reference)
        =>reference.Kind=="稳定版"&&StableTag.IsMatch(reference.Name)&&reference.CommitHash.Length is >=40 and <=64
            &&reference.CommitHash.All(Uri.IsHexDigit)&&!reference.Name.Any(char.IsControl);

    private sealed record CacheFile(int SchemaVersion,string ProfileId,string ComfyPath,GitReference[] References);
}
