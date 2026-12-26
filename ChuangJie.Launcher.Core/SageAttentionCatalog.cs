using System.Net;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Xml.Linq;

namespace ChuangJie.Launcher.Core;

public sealed record AttentionWheel(string Name,string Url,string Sha256);

/// <summary>
/// Read-only catalog for Windows x64. Returns exactly [SageAttention, triton-windows],
/// or throws with no partial result. Does not install, downgrade Torch or own the HttpClient.
/// Uses the live Windows README table first, then the exact official Torch PyPI release's
/// unique Triton requirement. A Linux requirement is evidence of the corresponding Triton
/// series, not proof of Windows compatibility. No unknown or arithmetic version extrapolation.
/// Installation still needs an isolated import and per-GPU attention/tensor health check.
/// </summary>
public sealed class SageAttentionCatalog(HttpClient http)
{
    private const string Repo="https://github.com/woct0rdho/SageAttention/";
    private const string Readme="https://raw.githubusercontent.com/woct0rdho/triton-windows/refs/heads/readme/README.md";
    private const string PyPi="https://pypi.org/pypi/triton-windows/json";
    private static readonly TimeSpan RegexTimeout=TimeSpan.FromSeconds(3);
    private static Match Match(string text,string pattern)=>Regex.Match(text,pattern,RegexOptions.CultureInvariant,RegexTimeout);
    private static MatchCollection Matches(string text,string pattern)=>Regex.Matches(text,pattern,RegexOptions.CultureInvariant|RegexOptions.Singleline,RegexTimeout);
    private static bool Hash(string? value)=>value is not null&&Match(value,"^[a-fA-F0-9]{64}$").Success;
    private sealed record Asset(string Name,string Url,string? Hash);
    private sealed record Release(string Tag,IReadOnlyList<Asset> Assets);

    public async Task<IReadOnlyList<AttentionWheel>> GetAsync(string pythonTag,string torchVersion,string cudaRuntime,
        IReadOnlyList<string> capabilities,CancellationToken ct=default)
    {
        ct.ThrowIfCancellationRequested();ArgumentNullException.ThrowIfNull(capabilities);
        if(!Match(pythonTag??"",@"^cp3\d{2}$").Success||!int.TryParse(pythonTag![3..],out var minor)||minor<10)
            throw new NotSupportedException("SageAttention Windows wheel 需要普通 CPython >=3.10（不接受未知或自由线程 ABI）");
        if(!Match(torchVersion??"",@"^\d+\.\d+\.\d+(?:\+cu\d{2,3})?$").Success||
            !Version.TryParse(torchVersion!.Split('+')[0],out var torch)||!Version.TryParse(cudaRuntime,out var cuda)||cuda.Major is not (12 or 13))
            throw new NotSupportedException("需要已检测的正式 PyTorch 和 CUDA 12/13 配套运行时版本");
        var local=Match(torchVersion,@"\+cu(\d{2,3})$");
        if(local.Success&&int.Parse(local.Groups[1].Value[..^1])!=cuda.Major)
            throw new NotSupportedException("PyTorch 构建 CUDA 主版本与实测运行时不一致");
        // Bundled Sage kernels: sm75/80/86/87/89/90/120. sm100/121 require source
        // builds per the maintainer's README; Volta/Pascal are unsupported. Never infer.
        if(capabilities.Count==0||capabilities.Any(c=>c is not ("7.5" or "8.0" or "8.6" or "8.7" or "8.9" or "9.0" or "12.0")))
            throw new NotSupportedException("GPU 计算能力未知或 SageAttention 官方 Windows wheel 未包含所有显卡架构；不提供源码包替代");
        if(capabilities.Contains("12.0")&&(torch<new Version(2,7,0)||cuda<new Version(12,8)))
            throw new NotSupportedException("Blackwell 需要 PyTorch >=2.7 和 CUDA >=12.8");

        var tritonMinor=ParseCompatibility(await TextAsync(Readme,ct),torch)??await TorchMetadataMinorAsync(torch,ct);
        if(capabilities.Contains("7.5")&&tritonMinor>=new Version(3,3))
            throw new NotSupportedException("Turing 仅支持 Triton <=3.2，当前 PyTorch 官方映射不兼容；不会降级 PyTorch");
        if(capabilities.Contains("12.0")&&tritonMinor<new Version(3,3))
            throw new NotSupportedException("Blackwell 需要 Triton >=3.3");

        var release=await LatestReleaseAsync(ct);
        var sage=release.Assets.Where(a=>MatchesSage(a.Name,release.Tag,pythonTag!,torch,cuda)).OrderByDescending(a=>a.Name.Contains("andhigher",StringComparison.Ordinal)).ThenBy(a=>a.Name,StringComparer.Ordinal).FirstOrDefault()
            ??throw new NotSupportedException("SageAttention 最新正式发行没有匹配 Python、Torch、CUDA 主版本的 Windows wheel；不降级 PyTorch");
        if(sage.Hash is null)
        {
            var verified=await WebAssetsAsync(release.Tag,ct);
            sage=verified.SingleOrDefault(a=>a.Name==sage.Name&&new Uri(a.Url)==new Uri(sage.Url))
                ??throw new InvalidDataException("SageAttention 附件缺少官方 SHA-256");
        }
        if(!Hash(sage.Hash))throw new InvalidDataException("SageAttention 官方附件 SHA-256 无效");
        var triton=await TritonAsync(pythonTag!,new Version(3,minor),tritonMinor,ct);
        return [new(sage.Name,sage.Url,sage.Hash!.ToLowerInvariant()),triton];
    }

    private async Task<HttpResponseMessage> SendAsync(string url,CancellationToken ct)
    {
        using var request=new HttpRequestMessage(HttpMethod.Get,url);
        request.Headers.UserAgent.ParseAdd("ChuangJie-Launcher/SageAttentionCatalog");
        var response=await HttpRecovery.SendAsync(http,()=>{var retry=new HttpRequestMessage(request.Method,request.RequestUri);foreach(var h in request.Headers)retry.Headers.TryAddWithoutValidation(h.Key,h.Value);return retry;},ct);
        try{response.EnsureSuccessStatusCode();return response;}catch{response.Dispose();throw;}
    }
    private async Task<string> TextAsync(string url,CancellationToken ct)
    {using var response=await SendAsync(url,ct);return await response.Content.ReadAsStringAsync(ct);}

    private static Version? ParseCompatibility(string readme,Version torch)
    {
        var table=false;var foundHeader=false;Version? result=null;
        foreach(var raw in readme.Split('\n'))
        {
            var line=raw.Trim();
            if(Match(line,@"^\|\s*PyTorch\s*\|\s*Triton\s*\|$").Success){table=true;foundHeader=true;continue;}
            if(!table)continue;
            if(!line.StartsWith('|')){table=false;continue;}
            var row=Match(line,@"^\|\s*(\d+\.\d+)\s*\|\s*(\d+\.\d+)\s*\|$");
            if(!row.Success)continue;
            if(Version.Parse(row.Groups[1].Value)!=new Version(torch.Major,torch.Minor))continue;
            var triton=Version.Parse(row.Groups[2].Value);
            if(result is not null&&result!=triton)throw new InvalidDataException("Triton Windows 兼容表存在冲突");result=triton;
        }
        if(!foundHeader)throw new InvalidDataException("官方 Windows readme 分支缺少 PyTorch→Triton 兼容表，不能猜测版本");
        return result;
    }

    private async Task<Version> TorchMetadataMinorAsync(Version torch,CancellationToken ct)
    {
        // Use the installed Torch's exact public version, never PyPI /latest or a nearby
        // release. Markers identify Linux packaging; they do not certify Windows execution.
        var version=torch.ToString(3);
        using var document=JsonDocument.Parse(await TextAsync("https://pypi.org/pypi/torch/"+version+"/json",ct));
        if(!document.RootElement.TryGetProperty("info",out var info)||info.ValueKind!=JsonValueKind.Object||
            !info.TryGetProperty("version",out var actual)||actual.ValueKind!=JsonValueKind.String||actual.GetString()!=version)
            throw new InvalidDataException("官方 PyPI Torch 元数据版本缺失或与当前实际 PyTorch 不一致");
        // Missing/ambiguous metadata is uncertainty, not an official unsupported verdict.
        // Keep these errors retryable instead of letting bootstrap skip Sage permanently.
        if(!info.TryGetProperty("requires_dist",out var requirements)||requirements.ValueKind!=JsonValueKind.Array||
            requirements.EnumerateArray().Any(x=>x.ValueKind!=JsonValueKind.String))
            throw new InvalidDataException("官方 PyPI Torch 没有明确的 Triton 依赖，拒绝推算版本");
        var triton=requirements.EnumerateArray().Select(x=>x.GetString()??"")
            .Select(x=>x.Split(';')[0].Trim()).Where(x=>Match(x,@"^triton(?=\s|[=~<>!(]|$)").Success).ToArray();
        if(triton.Length!=1)throw new InvalidDataException("官方 PyPI Torch Triton 依赖缺失或存在多个条件分支，不能确定唯一系列");
        var pin=Match(triton[0],@"^triton\s*(?:\(\s*)?(==|~=)\s*(\d+\.\d+\.\d+)\s*\)?$");
        if(!pin.Success||!Version.TryParse(pin.Groups[2].Value,out var required))
            throw new InvalidDataException("官方 PyPI Torch Triton 依赖不是唯一的 ==x.y.z 或 ~=x.y.z，拒绝猜测版本");
        return new(required.Major,required.Minor);
    }

    private async Task<Release> LatestReleaseAsync(CancellationToken ct)
    {
        string json;
        try{json=await TextAsync("https://api.github.com/repos/woct0rdho/SageAttention/releases/latest",ct);}
        catch(HttpRequestException ex) when(ex.StatusCode is HttpStatusCode.Forbidden or HttpStatusCode.TooManyRequests)
        {return await WebReleaseAsync(ct);}
        using var doc=JsonDocument.Parse(json);var r=doc.RootElement;
        if(r.GetProperty("prerelease").GetBoolean()||r.GetProperty("draft").GetBoolean())throw new InvalidDataException("GitHub latest 返回预发布或草稿，拒绝安装");
        var tag=r.GetProperty("tag_name").GetString()??"";CheckTag(tag);
        var assets=new List<Asset>();
        foreach(var item in r.GetProperty("assets").EnumerateArray())
        {
            var name=item.GetProperty("name").GetString()??"";
            if(!name.EndsWith("-win_amd64.whl",StringComparison.Ordinal))continue;
            var url=item.GetProperty("browser_download_url").GetString()??"";CheckSageUrl(url,tag,name);
            var digest=item.TryGetProperty("digest",out var d)?d.GetString():null;
            string? hash=null;
            if(!string.IsNullOrEmpty(digest))
            {
                if(!digest.StartsWith("sha256:",StringComparison.Ordinal)||!Hash(digest[7..]))throw new InvalidDataException("GitHub 官方附件 digest 不是有效 SHA-256");
                hash=digest[7..];
            }
            assets.Add(new(name,url,hash));
        }
        return new(tag,assets);
    }
    private static void CheckTag(string tag)
    {if(!Match(tag,@"^v\d+\.\d+\.\d+-windows\.post\d+$").Success)throw new InvalidDataException("未知 SageAttention Windows 正式发行标签格式");}
    private static void CheckSageUrl(string url,string tag,string name)
    {
        if(!Uri.TryCreate(url,UriKind.Absolute,out var uri)||uri.Scheme!="https"||uri.Host!="github.com"||
            uri.UserInfo!=""||Uri.UnescapeDataString(uri.AbsolutePath)!="/woct0rdho/SageAttention/releases/download/"+tag+"/"+name||uri.Query!=""||uri.Fragment!="")
            throw new InvalidDataException("SageAttention 下载地址不是该官方 release 的对应附件");
    }
    private async Task<Release> WebReleaseAsync(CancellationToken ct)
    {
        // Atom can list a newer postN marked pre-release. Its ordering is not evidence of
        // stable status: only GitHub's /latest redirect authorizes the stable tag.
        var atom=XDocument.Parse(await TextAsync(Repo+"releases.atom",ct));XNamespace ns="http://www.w3.org/2005/Atom";
        if(atom.Root?.Name!=ns+"feed")throw new InvalidDataException("GitHub Atom 格式无效");
        using var latest=await SendAsync(Repo+"releases/latest",ct);
        var final=latest.RequestMessage?.RequestUri;
        if(final is null||final.Scheme!="https"||final.Host!="github.com"||!final.AbsolutePath.StartsWith("/woct0rdho/SageAttention/releases/tag/",StringComparison.Ordinal))
            throw new InvalidDataException("无法从 GitHub latest 官方重定向确认正式版标签");
        var tag=final.Segments[^1];CheckTag(tag);
        var entries=atom.Root.Elements(ns+"entry").SelectMany(x=>x.Elements(ns+"link")).Select(x=>(string?)x.Attribute("href"));
        if(!entries.Contains(Repo+"releases/tag/"+tag))throw new InvalidDataException("latest 正式标签与官方 Atom 目录不一致，拒绝猜测");
        var html=await latest.Content.ReadAsStringAsync(ct);
        if(Match(html,@">\s*Pre-release\s*<").Success)throw new InvalidDataException("官方发行页标记为预发布");
        return new(tag,await WebAssetsAsync(tag,ct));
    }
    private async Task<IReadOnlyList<Asset>> WebAssetsAsync(string tag,CancellationToken ct)
    {
        var html=await TextAsync(Repo+"releases/expanded_assets/"+tag,ct);var assets=new List<Asset>();
        if(!Match(html,@"<a\s").Success)throw new InvalidDataException("GitHub expanded_assets 页面格式无效");
        foreach(Match link in Matches(html,"href\\s*=\\s*[\"']([^\"']+)[\"']"))
        {
            if(!Uri.TryCreate(new Uri("https://github.com"),WebUtility.HtmlDecode(link.Groups[1].Value),out var uri))continue;
            var name=Uri.UnescapeDataString(uri.Segments[^1]);if(!name.EndsWith("-win_amd64.whl",StringComparison.Ordinal))continue;
            CheckSageUrl(uri.AbsoluteUri,tag,name);string? hash=null;
            foreach(Match copy in Matches(html,@"<clipboard-copy\b[^>]*>"))
            {
                var label=Match(copy.Value,"aria-label=[\"']([^\"']*)[\"']").Groups[1].Value;
                if(WebUtility.HtmlDecode(label)!="Copy to clipboard digest for "+name)continue;
                var value=Match(copy.Value,"\\bvalue=[\"']sha256:([a-fA-F0-9]{64})[\"']");
                if(!value.Success)throw new InvalidDataException("GitHub wheel 摘要格式无效");
                if(hash is not null&&!hash.Equals(value.Groups[1].Value,StringComparison.OrdinalIgnoreCase))throw new InvalidDataException("GitHub wheel 摘要冲突");
                hash=value.Groups[1].Value;
            }
            // Missing checksum on an actual candidate must remain an error, not an empty
            // successful directory or a digest calculated from an untrusted download.
            assets.Add(new(name,uri.AbsoluteUri,hash));
        }
        return assets.DistinctBy(a=>a.Name).ToArray();
    }
    private static bool MatchesSage(string name,string tag,string pythonTag,Version torch,Version cuda)
    {
        var release=Match(tag,@"^v(\d+\.\d+\.\d+)-windows\.post(\d+)$");
        if(!name.StartsWith("sageattention-"+release.Groups[1].Value+"+",StringComparison.Ordinal)||
            !name.Contains(".post"+release.Groups[2].Value+"-cp",StringComparison.Ordinal))return false;
        var m=Match(name,@"^sageattention-\d+\.\d+\.\d+\+cu(\d{2,3})torch(\d+\.\d+\.\d+)(andhigher)?\.post\d+-cp(3\d{2})-abi3-win_amd64\.whl$");
        if(!m.Success||int.Parse(m.Groups[1].Value[..^1])!=cuda.Major||int.Parse(m.Groups[4].Value[1..])>int.Parse(pythonTag[3..]))return false;
        var floor=Version.Parse(m.Groups[2].Value);
        return m.Groups[3].Success?floor>=new Version(2,10,0)&&torch>=floor:torch==floor;
    }

    private async Task<AttentionWheel> TritonAsync(string pythonTag,Version python,Version minor,CancellationToken ct)
    {
        using var doc=JsonDocument.Parse(await TextAsync(PyPi,ct));var versions=new List<(string Name,Version Version,int Post,JsonElement Files)>();
        foreach(var property in doc.RootElement.GetProperty("releases").EnumerateObject())
        {
            var version=Match(property.Name,@"^(\d+\.\d+\.\d+)(?:\.post(\d+))?$");if(!version.Success)continue;
            var v=Version.Parse(version.Groups[1].Value);if(v.Major!=minor.Major||v.Minor!=minor.Minor)continue;
            versions.Add((property.Name,v,version.Groups[2].Success?int.Parse(version.Groups[2].Value):0,property.Value));
        }
        foreach(var version in versions.OrderByDescending(x=>x.Version).ThenByDescending(x=>x.Post))
        foreach(var file in version.Files.EnumerateArray())
        {
            if(file.GetProperty("packagetype").GetString()!="bdist_wheel"||file.GetProperty("yanked").GetBoolean())continue;
            var name=file.GetProperty("filename").GetString()??"";
            var wheel=Match(name,@"^triton_windows-(\d+\.\d+\.\d+(?:\.post\d+)?)-(cp3\d{2})-(cp3\d{2}|abi3)-win_amd64\.whl$");
            if(!wheel.Success||wheel.Groups[1].Value!=version.Name)continue;
            if(wheel.Groups[3].Value=="abi3")
            {if(int.Parse(wheel.Groups[2].Value[3..])>python.Minor)continue;}
            else if(wheel.Groups[2].Value!=pythonTag||wheel.Groups[3].Value!=pythonTag)continue;
            var requires=file.TryGetProperty("requires_python",out var rp)?rp.GetString():null;
            if(!AllowsPython(requires,python))continue;
            var url=file.GetProperty("url").GetString()??"";
            if(!Uri.TryCreate(url,UriKind.Absolute,out var uri)||uri.Scheme!="https"||uri.Host!="files.pythonhosted.org"||
                uri.UserInfo!=""||Uri.UnescapeDataString(uri.Segments[^1])!=name||uri.Query!=""||uri.Fragment!="")throw new InvalidDataException("Triton wheel 不是官方 PyPI 对应下载地址");
            var hash=file.GetProperty("digests").GetProperty("sha256").GetString();
            if(!Hash(hash))throw new InvalidDataException("PyPI Triton wheel 缺少有效 SHA-256");
            return new(name,url,hash!.ToLowerInvariant());
        }
        throw new NotSupportedException($"PyPI 没有适配 {pythonTag}/Windows x64 的稳定 Triton {minor} wheel（不接受源码包、其他平台、撤回或预发布版本）");
    }
    private static bool AllowsPython(string? spec,Version python)
    {
        if(string.IsNullOrWhiteSpace(spec))return true;
        foreach(var clause in spec.Split(','))
        {
            var m=Match(clause.Trim(),@"^(>=|<=|==|!=|>|<)\s*(\d+\.\d+(?:\.\d+)?)$");if(!m.Success)return false;
            var bound=Version.Parse(m.Groups[2].Value);var actual=new Version(python.Major,python.Minor,0);
            bound=new Version(bound.Major,bound.Minor,Math.Max(0,bound.Build));var comparison=actual.CompareTo(bound);
            if(!(m.Groups[1].Value switch{">="=>comparison>=0,"<="=>comparison<=0,">"=>comparison>0,"<"=>comparison<0,"=="=>comparison==0,"!="=>comparison!=0,_=>false}))return false;
        }
        return true;
    }
}
