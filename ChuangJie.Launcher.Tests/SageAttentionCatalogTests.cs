using System.Net;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class SageAttentionCatalogTests
{
    public static IEnumerable<TestCase> Cases =>
    [
        new("sage catalog returns official SHA256 Sage ABI3 and exact compatible Triton", Complete),
        new("sage catalog rejects missing Torch compatibility mapping without guessing", UnknownTorch),
        new("sage catalog CUDA major and exact Torch matching", Compatibility),
        new("sage catalog hardware unknown and unsupported devices rejected", Hardware),
        new("sage catalog rejects source Linux wrong ABI yanked and prerelease wheels", RejectWheels),
        new("sage catalog rate limit uses latest stable not newer Atom prerelease", WebFallback),
        new("sage catalog missing or mismatched SHA256 rejects incomplete set", Checksums),
        new("sage catalog HTTP failure malformed data and cancellation propagate", Failures),
        new("sage catalog reads future mapping from official table rather than arithmetic", FutureMapping)
        ,new("sage catalog missing readme row uses exact official Torch PyPI Triton pin", TorchMetadata)
        ,new("sage catalog rejects wrong version absent ambiguous and loose Torch metadata pins", RejectTorchMetadata)
    ];
    private const string Readme="""
        # Triton fork for Windows support
        | PyTorch | Triton |
        | --- | --- |
        | 2.9 | 3.5 |
        | 2.10 | 3.6 |
        """;
    private const string Tag="v2.2.0-windows.post6";
    private static readonly string SageHash=new('a',64),TritonHash=new('b',64);
    private const string SageName="sageattention-2.2.0+cu130torch2.10.0andhigher.post6-cp310-abi3-win_amd64.whl";
    private const string TritonName="triton_windows-3.6.0.post26-cp313-cp313-win_amd64.whl";
    private static string SageUrl(string name)=>"https://github.com/woct0rdho/SageAttention/releases/download/"+Tag+"/"+name;
    private sealed class Handler(Func<HttpRequestMessage,HttpResponseMessage> handle):HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken cancellationToken)
        {cancellationToken.ThrowIfCancellationRequested();return Task.FromResult(handle(request));}
    }
    private static HttpResponseMessage Ok(string text)=>new(HttpStatusCode.OK){Content=new StringContent(text)};
    private static string Release(string name=SageName,string? hash=null,bool prerelease=false)=>JsonSerializer.Serialize(new
    {tag_name=Tag,draft=false,prerelease,assets=new[]{new{name,browser_download_url=SageUrl(name),digest="sha256:"+(hash??SageHash)}}});
    private static string PyPi(string name=TritonName,bool yanked=false,string? hash=null,string version="3.6.0.post26",string requires=">=3.10,<3.15")=>JsonSerializer.Serialize(new
    {releases=new Dictionary<string,object>{[version]=new[]{new{filename=name,packagetype=name.EndsWith(".whl")?"bdist_wheel":"sdist",yanked,
        requires_python=requires,url="https://files.pythonhosted.org/packages/test/"+name,digests=new{sha256=hash??TritonHash}}}}});
    private static HttpClient Client(Func<HttpRequestMessage,HttpResponseMessage>? other=null,string readme=Readme,string? release=null,string? pypi=null,string? torchMetadata=null)=>new(new Handler(r=>
    {
        var u=r.RequestUri!;
        if(u.Host=="raw.githubusercontent.com")
        {Test.True(u.AbsolutePath.Contains("/readme/README.md"),"必须读取 Windows readme 分支");return Ok(readme);}
        if(u.Host=="api.github.com")return Ok(release??Release());
        if(u.Host=="pypi.org"&&u.AbsolutePath.StartsWith("/pypi/torch/",StringComparison.Ordinal))return Ok(torchMetadata??Metadata(u.Segments[^2].Trim('/'),[]));
        if(u.Host=="pypi.org")return Ok(pypi??PyPi());
        return other?.Invoke(r)??throw new Exception("Unexpected URL "+u);
    }));
    private static Task<IReadOnlyList<AttentionWheel>> Get(HttpClient c,string torch="2.10.0+cu130",string cuda="13.0",string python="cp313",string[]? caps=null)=>
        new SageAttentionCatalog(c).GetAsync(python,torch,cuda,caps??["12.0"]);
    private static async Task Complete()
    {
        using var c=Client();var wheels=await Get(c);Test.Equal(2,wheels.Count);
        Test.Equal(SageName,wheels[0].Name);Test.Equal(SageHash,wheels[0].Sha256);
        Test.Equal(TritonName,wheels[1].Name);Test.Equal(TritonHash,wheels[1].Sha256);
    }
    private static async Task UnknownTorch()
    {
        using var c=Client();await Test.ThrowsAsync<InvalidDataException>(()=>Get(c,torch:"2.14.0+cu130"));
        await Test.ThrowsAsync<NotSupportedException>(()=>Get(c,torch:"2.10.0.dev20260101+cu130"));
        await Test.ThrowsAsync<NotSupportedException>(()=>Get(c,python:"cp313t"));
        await Test.ThrowsAsync<NotSupportedException>(()=>Get(c,python:"cp39"));
    }
    private static async Task Compatibility()
    {
        using var c=Client();await Test.ThrowsAsync<NotSupportedException>(()=>Get(c,cuda:"12.8"));
        await Test.ThrowsAsync<NotSupportedException>(()=>Get(c,torch:"2.9.1+cu130"));
        using var cu12=Client(release:Release(SageName.Replace("cu130","cu128")));
        Test.Equal(2,(await Get(cu12,torch:"2.10.0+cu129",cuda:"12.9")).Count);
        using var exact=Client(release:Release(SageName.Replace("2.10.0andhigher","2.9.1")),pypi:PyPi(
            TritonName.Replace("3.6.0.post26","3.5.1.post24"),version:"3.5.1.post24"));
        Test.Equal(2,(await Get(exact,torch:"2.9.1+cu130")).Count);
    }
    private static async Task Hardware()
    {
        using var c=Client();
        foreach(var caps in new string[][]{[],["N/A"],["10.0"],["12.1"],["7.0"],["6.1"],["7.5"],["12.0","N/A"],["12.0","7.5"]})
            await Test.ThrowsAsync<NotSupportedException>(()=>Get(c,caps:caps));
        Test.Equal(2,(await Get(c,caps:["12.0","8.6"])).Count);
    }
    private static async Task RejectWheels()
    {
        foreach(var name in new[]{TritonName.Replace("win_amd64","manylinux_x86_64"),TritonName.Replace("cp313-cp313","cp312-cp312"),
            "triton_windows-3.6.0.post26.tar.gz",TritonName.Replace("win_amd64","win_arm64")})
        {using var c=Client(pypi:PyPi(name));await Test.ThrowsAsync<NotSupportedException>(()=>Get(c));}
        using var yanked=Client(pypi:PyPi(yanked:true));await Test.ThrowsAsync<NotSupportedException>(()=>Get(yanked));
        using var pre=Client(pypi:PyPi(TritonName.Replace("3.6.0.post26","3.6.0rc1"),version:"3.6.0rc1"));
        await Test.ThrowsAsync<NotSupportedException>(()=>Get(pre));
        using var requires=Client(pypi:PyPi(requires:">=3.14"));await Test.ThrowsAsync<NotSupportedException>(()=>Get(requires));
        using var wrongSage=Client(release:Release(SageName.Replace("win_amd64","linux_x86_64")));
        await Test.ThrowsAsync<NotSupportedException>(()=>Get(wrongSage));
    }
    private static async Task WebFallback()
    {
        var urls=new List<string>();
        using var c=new HttpClient(new Handler(r=>
        {
            var u=r.RequestUri!;urls.Add(u.ToString());
            if(u.Host=="raw.githubusercontent.com")return Ok(Readme);
            if(u.Host=="api.github.com")return new(HttpStatusCode.Forbidden);
            if(u.Host=="pypi.org")return Ok(PyPi());
            if(u.AbsolutePath.EndsWith(".atom"))return Ok($"<feed xmlns=\"http://www.w3.org/2005/Atom\"><entry><link rel=\"alternate\" href=\"https://github.com/woct0rdho/SageAttention/releases/tag/v2.2.0-windows.post7\" /></entry><entry><link rel=\"alternate\" href=\"https://github.com/woct0rdho/SageAttention/releases/tag/{Tag}\" /></entry></feed>");
            if(u.AbsolutePath.EndsWith("/latest"))return new(HttpStatusCode.OK){Content=new StringContent("<html><a>Latest</a></html>"),
                RequestMessage=new HttpRequestMessage(HttpMethod.Get,"https://github.com/woct0rdho/SageAttention/releases/tag/"+Tag)};
            return Ok($"<a href=\"/woct0rdho/SageAttention/releases/download/{Tag}/{SageName}\">wheel</a><clipboard-copy aria-label=\"Copy to clipboard digest for {SageName}\" value=\"sha256:{SageHash}\">");
        }));
        Test.Equal(2,(await Get(c)).Count);Test.True(!urls.Any(x=>x.Contains("expanded_assets/v2.2.0-windows.post7")));
    }
    private static async Task Checksums()
    {
        using var bad=Client(release:Release(hash:"bad"));await Test.ThrowsAsync<InvalidDataException>(()=>Get(bad));
        using var badTriton=Client(pypi:PyPi(hash:""));await Test.ThrowsAsync<InvalidDataException>(()=>Get(badTriton));
        using var prerelease=Client(release:Release(prerelease:true));await Test.ThrowsAsync<InvalidDataException>(()=>Get(prerelease));
    }
    private static async Task Failures()
    {
        using var down=new HttpClient(new Handler(_=>new(HttpStatusCode.BadGateway)));
        using var recovery=new CancellationTokenSource(50);
        await Test.ThrowsAsync<OperationCanceledException>(()=>new SageAttentionCatalog(down).GetAsync("cp313","2.10.0+cu130","13.0",["12.0"],recovery.Token));
        using var malformed=Client(readme:"# wrong main branch readme");await Test.ThrowsAsync<InvalidDataException>(()=>Get(malformed));
        using var ct=new CancellationTokenSource();ct.Cancel();using var c=Client();
        await Test.ThrowsAsync<OperationCanceledException>(()=>new SageAttentionCatalog(c).GetAsync("cp313","2.10.0+cu130","13.0",["12.0"],ct.Token));
    }
    private static async Task FutureMapping()
    {
        // This synthetic mapping is intentionally unlike a guessed arithmetic progression.
        using var c=Client(readme:Readme+"\n| 2.14 | 3.6 |\n");
        Test.Equal(2,(await Get(c,torch:"2.14.0+cu130")).Count);
        using var abi3=Client(pypi:PyPi(TritonName.Replace("cp313-cp313","cp312-abi3")));
        Test.Equal(2,(await Get(abi3)).Count);
    }
    private static string Metadata(string version,string[] requirements)=>JsonSerializer.Serialize(new{info=new{version,requires_dist=requirements}});
    private static async Task TorchMetadata()
    {
        using var exact=Client(torchMetadata:Metadata("2.11.0",["triton==3.6.0; platform_system == \"Linux\""]));
        var first=await Get(exact,torch:"2.11.0+cu130");Test.Equal(TritonName,first[1].Name);
        using var compatible=Client(torchMetadata:Metadata("2.14.0",["triton~=3.8.0; platform_system == \"Linux\" and python_version < \"3.15\""]),
            pypi:PyPi(TritonName.Replace("3.6.0.post26","3.8.0.post29"),version:"3.8.0.post29"));
        var second=await Get(compatible,torch:"2.14.0+cu130");Test.Equal("triton_windows-3.8.0.post29-cp313-cp313-win_amd64.whl",second[1].Name);
    }
    private static async Task RejectTorchMetadata()
    {
        using var wrong=Client(torchMetadata:Metadata("2.13.0",["triton~=3.8.0"]));
        await Test.ThrowsAsync<InvalidDataException>(()=>Get(wrong,torch:"2.14.0+cu130"));
        foreach(var requirements in new string[][]{[],["triton>=3.8"],["triton~=3.8"],["triton==3.8.0.dev1"],
            ["triton==3.8.0; python_version < '3.15'","triton==3.9.0; python_version >= '3.15'"]})
        {
            using var c=Client(torchMetadata:Metadata("2.14.0",requirements));
            await Test.ThrowsAsync<InvalidDataException>(()=>Get(c,torch:"2.14.0+cu130"));
        }
    }
}
