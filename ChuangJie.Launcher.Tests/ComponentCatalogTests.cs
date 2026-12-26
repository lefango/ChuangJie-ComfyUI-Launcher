using System.Net;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class ComponentCatalogTests
{
    public static IEnumerable<TestCase> Cases =>
    [
        new("component catalog detection uses selected interpreter and real resolved Git", Detection),
        new("component catalog main Python failure throws and cancellation propagates", DetectionFailure),
        new("component catalog optional probes warn without inventing installed values", OptionalFailure),
        new("component catalog Python stable x64 range and official SHA512", PythonOptions),
        new("component catalog Torch exact triples wheels platform and driver filtering", TorchOptions),
        new("component catalog valid empty differs from HTTP and malformed failure", Failures),
        new("component catalog Git pagination digest and body checksum", GitOptions),
        new("component catalog Git official web fallback on rate limit only", GitFallback),
        new("component catalog Git partial page survives failed fallback with explicit limit", GitPartial),
        new("component catalog NVIDIA KMD UMD header detection", NvidiaHeader),
        new("component catalog detects all GPU compute capabilities with the same smi path", GpuDetection),
        new("component catalog unknown GPU capability warns and keeps CPU only", UnknownGpu),
        new("component catalog Blackwell excludes old Torch and CUDA builds", Blackwell),
        new("component catalog Volta and Pascal removed architecture boundaries", LegacyGpu),
        new("component catalog all GPUs must support a CUDA combination", MultipleGpu),
        new("component catalog GPU minimum toolkit and Torch boundaries", MinimumGpu),
        new("component catalog rate limit fallback rejects mismatched official digests", GitDigestMismatch),
        new("component catalog cancellation and timeout remain failures", Cancellation),
        new("component catalog injected HttpClient remains owned by caller", ClientOwnership)
    ];

    private const string PythonJson = """
        {"executable":"D:\\private\\venv\\Scripts\\python.exe","version":"3.13.11","base_executable":"D:\\private\\python\\python.exe","is_venv":true,"python_tag":"cp313","platform":"win-amd64","packages":[{"name":"torch","version":"2.9.1+cu130"},{"name":"torchvision","version":"0.24.1+cu130"},{"name":"torchaudio","version":"2.9.1+cu130"},{"name":"example","version":"1.0"}],"torch_version":"2.9.1+cu130","torchvision_version":"0.24.1+cu130","torchaudio_version":"2.9.1+cu130","cuda_runtime":"13.0","cuda_available":true,"warnings":[]}
        """;
    private sealed class Runner(Func<CommandSpec,CommandResult> run) : IProcessRunner
    {
        public List<CommandSpec> Commands { get; }=[];
        public Task<CommandResult> RunAsync(CommandSpec command,Action<string>? onOutput=null,CancellationToken cancellationToken=default)
        { cancellationToken.ThrowIfCancellationRequested();Commands.Add(command);return Task.FromResult(run(command)); }
    }
    private sealed class Handler(Func<HttpRequestMessage,HttpResponseMessage> respond) : HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken cancellationToken)
        { cancellationToken.ThrowIfCancellationRequested();return Task.FromResult(respond(request)); }
    }
    private static HttpResponseMessage Ok(string body)=>new(HttpStatusCode.OK){Content=new StringContent(body)};
    private static HttpClient Client(Func<HttpRequestMessage,HttpResponseMessage> respond)=>new(new Handler(respond));
    private static Runner Unused()=>new(_=>throw new Exception("Unexpected process"));
    private static ComponentDetection Win(string tag="cp313",string cuda="")=>new(){Platform="win-amd64",PythonTag=tag,DriverCuda=cuda,GpuComputeCapabilities=["8.6"],GpuNames=["Fixture Ampere"]};
    private static async Task Detection()
    {
        var runner=new Runner(c=>c.FileName switch
        {
            "selected-python"=>new(0,PythonJson,""),
            "D:\\tools\\git.exe"=>new(0,"git version 2.50.1.windows.1",""),
            "nvidia-smi"=>c.Arguments.Count>0?new(0,"Fixture GPU, 8.6",""):new(0,"Driver Version: 580.88 CUDA Version: 13.0",""),
            "nvcc"=>new(0,"Cuda compilation tools, release 12.6, V12.6.85",""),
            _=>new(0,"D:\\tools\\git.exe\nD:\\system\\git.exe","")
        });
        using var service=new ComponentCatalogService(runner);
        var p=new EnvironmentProfile{PythonPath="selected-python",GitPath="git"};
        var d=await service.DetectAsync(p);
        Test.Equal("selected-python",runner.Commands[0].FileName);Test.Equal("cp313",d.PythonTag);
        Test.Equal("D:\\private\\venv\\Scripts\\python.exe",d.PythonPath);
        Test.True(d.IsVenv);Test.Equal(4,d.Packages.Count);Test.Equal("2.9.1+cu130",d.TorchVersion);
        Test.Equal("D:\\tools\\git.exe",d.GitPath);Test.Equal("2.50.1.windows.1",d.GitVersion);
        Test.Equal("13.0",d.CudaRuntime);Test.Equal("13.0",d.DriverCuda);Test.Equal("12.6",d.ToolkitVersion);
        Test.True(d.CudaAvailable);Test.Equal(0,d.Warnings.Length);
        Test.True(d.GpuComputeCapabilities.SequenceEqual(["8.6"]));Test.True(d.GpuNames.SequenceEqual(["Fixture GPU"]));
    }
    private static async Task DetectionFailure()
    {
        using var service=new ComponentCatalogService(new Runner(_=>new(1,"","broken python")));
        await Test.ThrowsAsync<InvalidOperationException>(()=>service.DetectAsync(new(){PythonPath="bad"}));
        using var cancelled=new CancellationTokenSource();cancelled.Cancel();
        await Test.ThrowsAsync<OperationCanceledException>(()=>service.DetectAsync(new(){PythonPath="bad"},cancelled.Token));
    }
    private static async Task OptionalFailure()
    {
        var empty=PythonJson.Replace("\"warnings\":[]","\"warnings\":[\"torch: missing CUDA DLL\"]")
            .Replace("\"cuda_runtime\":\"13.0\"","\"cuda_runtime\":\"\"");
        using var service=new ComponentCatalogService(new Runner(c=>c.FileName=="selected"?new(0,empty,""):new(1,"","missing tool")));
        var d=await service.DetectAsync(new(){PythonPath="selected"});
        Test.True(d.Warnings.Length>=4);Test.Equal("",d.GitPath);Test.Equal("",d.DriverCuda);Test.Equal("",d.ToolkitVersion);
        Test.Equal("",d.CudaRuntime);Test.Equal("2.9.1+cu130",d.TorchVersion);
    }
    private static async Task PythonOptions()
    {
        var hash=Convert.ToBase64String(Enumerable.Repeat((byte)17,64).ToArray());
        var requests=0;
        using var client=Client(r=>
        {
            Interlocked.Increment(ref requests);
            if(r.RequestUri!.AbsolutePath.EndsWith("index.json"))return Ok("{\"versions\":[\"3.9.13\",\"3.10.11\",\"3.13.11\",\"3.13.12-rc1\",\"3.14.0\"]}");
            Test.Equal(HttpMethod.Head,r.Method);var response=Ok("");response.Headers.Add("x-ms-meta-SHA512",hash);return response;
        });
        using var service=new ComponentCatalogService(Unused(),client);
        var options=await service.GetOptionsAsync("python",Win());
        Test.True(options.Select(x=>x.Version).SequenceEqual(["3.13.11","3.10.11"]));
        Test.Equal(hash,options[0].Sha512);Test.True(options.All(x=>x.DownloadUrl!.StartsWith("https://api.nuget.org/v3-flatcontainer/python/")));
        await service.GetOptionsAsync("python",Win());Test.Equal(3,requests);
        Test.Equal(0,(await service.GetOptionsAsync("python",new(){Platform="win-arm64"})).Count);
    }
    private static string Command(string channel,string version="2.9.1")=>
        $"pip install torch=={version} torchvision==0.24.1 torchaudio==2.9.1 --index-url https://download.pytorch.org/whl/{channel}";
    private static HttpResponseMessage TorchFixture(HttpRequestMessage request,bool audio=true)
    {
        var u=request.RequestUri!;
        if(u.Host=="pytorch.org")return Ok($"<pre><code># Linux and Windows\n{Command("cpu")}\n{Command("cu130")}\n{Command("rocm6.4")}\n</code></pre><pre><code># Linux only\n{Command("cu126")}\n</code></pre>");
        var pkg=u.Segments[^1].Trim('/');var version=pkg=="torchvision"?"0.24.1":"2.9.1";
        if(pkg=="torchaudio"&&!audio)return Ok("<html><h1>Links for torchaudio</h1></html>");
        var channel=u.Segments[2].Trim('/');
        return Ok($"<a href=\"https://download.pytorch.org/whl/{channel}/{pkg}-{version}%2B{channel}-cp313-cp313-win_amd64.whl#sha256={new string('a',64)}\">wheel</a>"+
            $"<a href=\"{pkg}-{version}-cp312-cp312-linux_x86_64.whl\">wrong platform</a>");
    }
    private static async Task TorchOptions()
    {
        using var client=Client(r=>TorchFixture(r));using var service=new ComponentCatalogService(Unused(),client);
        var cpu=await service.GetOptionsAsync("torch",Win());Test.Equal(1,cpu.Count);Test.Equal("cpu",cpu[0].Cuda);
        Test.True(cpu[0].Packages.SequenceEqual(["torch==2.9.1+cpu","torchvision==0.24.1+cpu","torchaudio==2.9.1+cpu"]));
        var gpu=await service.GetOptionsAsync("torch",Win(cuda:"13.0"));Test.Equal(2,gpu.Count);Test.True(gpu.Any(x=>x.Cuda=="13.0"));
        Test.Equal(1,(await service.GetOptionsAsync("torch",Win(cuda:"12.6"))).Count);
        Test.Equal(0,(await service.GetOptionsAsync("torch",Win("cp314"))).Count);
        Test.Equal(0,(await service.GetOptionsAsync("torch",new(){Platform="linux-x86_64",PythonTag="cp313"})).Count);
        using var incomplete=Client(r=>TorchFixture(r,false));using var s2=new ComponentCatalogService(Unused(),incomplete);
        Test.Equal(0,(await s2.GetOptionsAsync("torch",Win())).Count);
    }
    private static async Task Failures()
    {
        using var client=Client(_=>new(HttpStatusCode.ServiceUnavailable));using var service=new ComponentCatalogService(Unused(),client);
        foreach(var component in new[]{"python","torch","git"})await Test.ThrowsAsync<HttpRequestException>(()=>service.GetOptionsAsync(component,Win()));
        using var malformed=Client(_=>Ok("upstream login page"));using var s2=new ComponentCatalogService(Unused(),malformed);
        await Test.ThrowsAsync<JsonException>(()=>s2.GetOptionsAsync("python",Win()));
        await Test.ThrowsAsync<InvalidDataException>(()=>s2.GetOptionsAsync("torch",Win()));
        using var missingHash=Client(r=>r.Method==HttpMethod.Head?Ok(""):Ok("{\"versions\":[\"3.13.11\"]}"));
        using var s3=new ComponentCatalogService(Unused(),missingHash);
        await Test.ThrowsAsync<InvalidDataException>(()=>s3.GetOptionsAsync("python",Win()));
    }
    private static async Task GitOptions()
    {
        var hash=new string('b',64);var requests=0;
        using var client=Client(r=>
        {
            requests++;Test.True(r.Headers.UserAgent.Any());
            if(r.RequestUri!.Query.EndsWith("&page=2"))return Ok("[]");
            return Ok(JsonSerializer.Serialize(new[]{new{tag_name="v2.50.1.windows.1",draft=false,prerelease=false,
                body=$"{hash} *MinGit-2.50.1-64-bit.zip",assets=new[]{
                new{name="MinGit-2.50.1-64-bit.zip",digest=(string?)null,browser_download_url="https://github.com/git-for-windows/git/releases/download/v2.50.1.windows.1/MinGit-2.50.1-64-bit.zip"},
                new{name="MinGit-2.50.1-32-bit.zip",digest=(string?)null,browser_download_url="https://example.invalid/wrong"}}}}));
        });
        using var service=new ComponentCatalogService(Unused(),client);var options=await service.GetOptionsAsync("git",Win());
        Test.Equal(1,options.Count);Test.Equal(hash,options[0].Sha256);Test.Equal(2,requests);
    }
    private static async Task ClientOwnership()
    {
        using var client=Client(_=>Ok("[]"));new ComponentCatalogService(Unused(),client).Dispose();
        using var response=await client.GetAsync("https://example.invalid/");Test.True(response.IsSuccessStatusCode);
    }
    private static async Task NvidiaHeader()
    {
        using var service=new ComponentCatalogService(new Runner(c=>c.FileName switch
        {
            "selected"=>new(0,PythonJson,""),
            "nvidia-smi"=>c.Arguments.Count>0?new(0,"Fixture Blackwell, 12.0",""):new(0,"| NVIDIA-SMI 621.24 KMD Version: 621.24 CUDA UMD Version: 13.5 |",""),
            _=>new(1,"","optional unavailable")
        }));
        var d=await service.DetectAsync(new(){PythonPath="selected"});
        Test.Equal("621.24",d.DriverVersion);Test.Equal("13.5",d.DriverCuda);
    }
    private static async Task GitFallback()
    {
        var hash=new string('c',64);var pages=new List<string>();
        using var client=Client(r=>
        {
            var u=r.RequestUri!;pages.Add(u.AbsolutePath);
            if(u.Host=="api.github.com")return new(HttpStatusCode.Forbidden);
            if(u.AbsolutePath.EndsWith("releases.atom"))return Ok("""
                <feed xmlns="http://www.w3.org/2005/Atom"><entry><link rel="alternate" href="https://github.com/git-for-windows/git/releases/tag/v2.56.1.windows.2" /></entry><entry><link rel="alternate" href="https://github.com/git-for-windows/git/releases/tag/v2.98.0-rc0.windows.1" /></entry></feed>
                """);
            if(u.AbsolutePath.Contains("expanded_assets"))return Ok("<a href=\"/git-for-windows/git/releases/download/v2.56.1.windows.2/MinGit-2.56.1.2-64-bit.zip\">MinGit</a>");
            return Ok($"<table><tr>\n<td>MinGit-2.56.1.2-64-bit.zip</td>\n<td>{hash}</td>\n</tr><tr><td>MinGit-2.56.1.2-32-bit.zip</td><td>{new string('d',64)}</td></tr></table>");
        });
        using var service=new ComponentCatalogService(Unused(),client);var options=await service.GetOptionsAsync("git",Win());
        Test.Equal(1,options.Count);Test.Equal(hash,options[0].Sha256);Test.Equal("2.56.1.windows.2",options[0].Version);
        Test.True(options[0].Detail.Contains("有限"));Test.Equal(4,pages.Count);
        using var bad=Client(_=>new(HttpStatusCode.BadGateway));using var s2=new ComponentCatalogService(Unused(),bad);
        await Test.ThrowsAsync<HttpRequestException>(()=>s2.GetOptionsAsync("git",Win()));
    }
    private static async Task GitPartial()
    {
        var hash=new string('f',64);
        using var client=Client(r=>
        {
            if(r.RequestUri!.Host!="api.github.com")return new(HttpStatusCode.BadGateway);
            if(r.RequestUri.Query.EndsWith("&page=2"))return new(HttpStatusCode.TooManyRequests);
            return Ok(JsonSerializer.Serialize(new[]{new{tag_name="v2.50.1.windows.1",draft=false,prerelease=false,body="",assets=new[]{
                new{name="MinGit-2.50.1-64-bit.zip",digest="sha256:"+hash,browser_download_url="https://github.com/git-for-windows/git/releases/download/v2.50.1.windows.1/MinGit-2.50.1-64-bit.zip"}}}}));
        });
        using var service=new ComponentCatalogService(Unused(),client);var options=await service.GetOptionsAsync("git",Win());
        Test.Equal(1,options.Count);Test.Equal(hash,options[0].Sha256);Test.True(options[0].Detail.Contains("有限"));
    }
    private static async Task GitDigestMismatch()
    {
        using var client=Client(r=>
        {
            if(r.RequestUri!.Host=="api.github.com")return new(HttpStatusCode.TooManyRequests);
            if(r.RequestUri.AbsolutePath.EndsWith("releases.atom"))return Ok("<feed xmlns=\"http://www.w3.org/2005/Atom\"><entry><link rel=\"alternate\" href=\"https://github.com/git-for-windows/git/releases/tag/v2.56.1.windows.2\" /></entry></feed>");
            if(r.RequestUri.AbsolutePath.Contains("expanded_assets"))return Ok($"<a href=\"/git-for-windows/git/releases/download/v2.56.1.windows.2/MinGit-2.56.1.2-64-bit.zip\">MinGit</a><clipboard-copy aria-label=\"Copy to clipboard digest for MinGit-2.56.1.2-64-bit.zip\" value=\"sha256:{new string('b',64)}\">");
            return Ok($"<tr><td>MinGit-2.56.1.2-64-bit.zip</td><td>{new string('a',64)}</td></tr>");
        });
        using var service=new ComponentCatalogService(Unused(),client);
        await Test.ThrowsAsync<InvalidDataException>(()=>service.GetOptionsAsync("git",Win()));
    }
    private static async Task Cancellation()
    {
        using var timeout=Client(_=>throw new TaskCanceledException("simulated HTTP timeout"));
        using var service=new ComponentCatalogService(Unused(),timeout);
        await Test.ThrowsAsync<TaskCanceledException>(()=>service.GetOptionsAsync("torch",Win()));
        using var ct=new CancellationTokenSource();ct.Cancel();
        await Test.ThrowsAsync<OperationCanceledException>(()=>service.GetOptionsAsync("python",Win(),ct.Token));
    }

    private static async Task GpuDetection()
    {
        var directory=Path.Combine(Path.GetTempPath(),"chuangjie-smi-fixture-"+Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);var smiExecutable=Path.Combine(directory,"nvidia-smi.exe");
        await File.WriteAllTextAsync(smiExecutable,"");
        try
        {
        var runner=new Runner(c=>c.FileName=="selected"?new(0,PythonJson,""):
            c.Arguments.SequenceEqual(["nvidia-smi"])?new(0,smiExecutable,""):
            c.FileName==smiExecutable?(c.Arguments.Count==0?new(0,"Driver Version: 621.24 CUDA Version: 13.5",""):
            new(0,"\"Fixture, Blackwell\", 12.0\nFixture Volta, 7.0", "")):new(1,"","not installed"));
        using var service=new ComponentCatalogService(runner);var d=await service.DetectAsync(new(){PythonPath="selected"});
        Test.True(d.GpuComputeCapabilities.SequenceEqual(["12.0","7.0"]));
        Test.True(d.GpuNames.SequenceEqual(["Fixture, Blackwell","Fixture Volta"]));
        var smi=runner.Commands.Where(c=>c.FileName==smiExecutable).ToArray();Test.Equal(2,smi.Length);
        Test.True(!runner.Commands.Any(c=>c.FileName=="nvidia-smi"),"两次调用必须复用解析后的绝对路径");
        Test.True(smi[1].Arguments.SequenceEqual(["--query-gpu=name,compute_cap","--format=csv,noheader"]));
        }
        finally{File.Delete(smiExecutable);Directory.Delete(directory);}
    }
    private static async Task UnknownGpu()
    {
        foreach(var output in new[]{"Fixture Unknown, N/A","Fixture Future, 99.0","Fixture GPU, 12.0\nFixture Unknown, N/A",""})
        {
            using var service=new ComponentCatalogService(new Runner(c=>c.FileName=="selected"?new(0,PythonJson,""):
                c.FileName=="nvidia-smi"?(c.Arguments.Count==0?new(0,"Driver Version: 621.24 CUDA Version: 13.5",""):new(0,output,"")):new(1,"","missing")));
            var d=await service.DetectAsync(new(){PythonPath="selected"});
            Test.True(d.Warnings.Any(x=>x.Contains("计算能力")&&x.Contains("CPU")),"未知/缺失计算能力必须明确警告且不猜测");
            using var client=Client(r=>TorchFixture(r));using var optionsService=new ComponentCatalogService(Unused(),client);
            var options=await optionsService.GetOptionsAsync("torch",d);Test.Equal(1,options.Count);Test.Equal("cpu",options[0].Cuda);
        }
        using var failed=new ComponentCatalogService(new Runner(c=>c.FileName=="selected"?new(0,PythonJson,""):
            c.FileName=="nvidia-smi"&&c.Arguments.Count==0?new(0,"Driver Version: 621.24 CUDA Version: 13.5",""):new(1,"","unsupported query")));
        var detection=await failed.DetectAsync(new(){PythonPath="selected"});
        Test.Equal(0,detection.GpuComputeCapabilities.Length);Test.Equal("13.5",detection.DriverCuda);
        Test.True(detection.Warnings.Any(x=>x.Contains("计算能力")&&x.Contains("CPU")));
    }

    // Synthetic complete wheel indexes isolate hardware policy from the live catalog, which
    // independently verifies that a real official triple and all Windows wheels actually exist.
    private static readonly string[] PolicyVersions=["1.13.1","2.0.0","2.6.0","2.7.0","2.8.0","2.10.0","2.11.0"];
    private static readonly string[] PolicyChannels=["cpu","cu100","cu110","cu111","cu118","cu126","cu128","cu129","cu130"];
    private static HttpResponseMessage HardwareFixture(HttpRequestMessage r)
    {
        if(r.RequestUri!.Host=="pytorch.org")return Ok("<pre><code>"+string.Join("\n",PolicyVersions.SelectMany(v=>PolicyChannels.Select(c=>
            $"pip install torch=={v} torchvision=={v} torchaudio=={v} --index-url https://download.pytorch.org/whl/{c}")))+"</code></pre>");
        var pkg=r.RequestUri.Segments[^1].Trim('/');var channel=r.RequestUri.Segments[2].Trim('/');
        return Ok(string.Join("\n",PolicyVersions.Select(v=>$"<a href=\"https://download.pytorch.org/whl/{channel}/{pkg}-{v}%2B{channel}-cp313-cp313-win_amd64.whl\">wheel</a>")));
    }
    private static async Task<IReadOnlyList<ComponentOption>> HardwareOptions(params string[] caps)
    {
        using var client=Client(HardwareFixture);using var service=new ComponentCatalogService(Unused(),client);
        return await service.GetOptionsAsync("torch",Win(cuda:"13.5") with{GpuComputeCapabilities=caps,GpuNames=caps.Select(c=>"Fixture sm"+c).ToArray()});
    }
    private static bool Has(IReadOnlyList<ComponentOption> options,string version,string channel)=>options.Any(x=>x.Version==version+"+"+channel);
    private static async Task Blackwell()
    {
        foreach(var cap in new[]{"10.0","12.0"})
        {
            var options=await HardwareOptions(cap);Test.True(Has(options,"2.7.0","cu128"));Test.True(Has(options,"2.11.0","cu130"));
            Test.True(!Has(options,"2.6.0","cu128"));Test.True(!Has(options,"2.7.0","cu126"));
            Test.True(options.Where(x=>x.Cuda!="cpu").All(x=>Version.Parse(x.Cuda!)>=new Version(12,8)));
            Test.True(options.Where(x=>x.Cuda!="cpu").All(x=>x.Detail.Contains("保守")&&x.Detail.Contains("张量")));
        }
    }
    private static async Task LegacyGpu()
    {
        var volta=await HardwareOptions("7.0");Test.True(Has(volta,"2.10.0","cu128"));Test.True(Has(volta,"2.11.0","cu126"));
        Test.True(!Has(volta,"2.11.0","cu128"));Test.True(!Has(volta,"2.11.0","cu129"));Test.True(!volta.Any(x=>x.Cuda=="13.0"));
        foreach(var cap in new[]{"5.0","5.2","5.3","6.0","6.1","6.2"})
        {
            var options=await HardwareOptions(cap);Test.True(Has(options,"2.7.0","cu128"));Test.True(Has(options,"2.8.0","cu126"));
            Test.True(!Has(options,"2.8.0","cu128"));Test.True(!Has(options,"2.8.0","cu129"));Test.True(!options.Any(x=>x.Cuda=="13.0"));
        }
        var turing=await HardwareOptions("7.5");Test.True(Has(turing,"2.11.0","cu130"));
    }
    private static async Task MultipleGpu()
    {
        var incompatible=await HardwareOptions("12.0","7.0");
        Test.True(incompatible.Any(x=>x.Cuda=="cpu"));Test.True(Has(incompatible,"2.10.0","cu128"));
        Test.True(!Has(incompatible,"2.11.0","cu128"));Test.True(!incompatible.Any(x=>x.Cuda=="13.0"));
        Test.True((await HardwareOptions("12.0","N/A")).All(x=>x.Cuda=="cpu"));
        Test.True((await HardwareOptions("12.0","99.0")).All(x=>x.Cuda=="cpu"));
        Test.True((await HardwareOptions()).All(x=>x.Cuda=="cpu"));
        Test.True(Has(await HardwareOptions("12.0","8.6"),"2.11.0","cu130"));
    }
    private static async Task MinimumGpu()
    {
        foreach(var (cap,min) in new[]{("8.0","11.0"),("8.6","11.1"),("8.9","11.8"),("9.0","11.8")})
        {
            var options=await HardwareOptions(cap);Test.True(options.Where(x=>x.Cuda!="cpu").All(x=>Version.Parse(x.Cuda!)>=Version.Parse(min)));
            Test.True(Has(options,"2.0.0",min=="11.0"?"cu110":min=="11.1"?"cu111":"cu118"));
            if(cap=="9.0")Test.True(!Has(options,"1.13.1","cu118"));
        }
    }
}
