using System.Net;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class PipMirrorTests
{
    public static IEnumerable<TestCase> Cases=>[
        new("mirrors/default PyPI uses official without probing",DefaultOfficial),
        new("mirrors/configured PyPI is preserved without probing",ConfiguredSource),
        new("mirrors/default CUDA uses official without probing",DefaultTorch),
        new("mirrors/default selection respects cancellation",CancelledSelection),
        new("mirrors/empty package setting explicitly uses official index",EmptyPackageIndex),
        new("mirrors/package install preserves explicit source",PackageSource),
        new("mirrors/pypi selects highest measured throughput",FastestPyPi),
        new("mirrors/torch rejects a source missing a pinned wheel",TorchCompatibility),
        new("mirrors/official pypi fallback when probes fail",OfficialFallback)
    ];

    private static async Task DefaultOfficial()
    {
        using var http=new HttpClient(new RejectRequestsHandler());
        using var selector=new PipMirrorSelector(http);
        foreach(var preferred in new string?[]{null,"","https://pypi.org/simple/"})
            Test.Equal("https://pypi.org/simple",(await selector.SelectPyPiAsync(preferred)).IndexUrl);
    }

    private static async Task ConfiguredSource()
    {
        using var http=new HttpClient(new RejectRequestsHandler());
        using var selector=new PipMirrorSelector(http);
        Test.Equal("https://custom.test/simple",(await selector.SelectPyPiAsync("https://custom.test/simple/")).IndexUrl);
        Test.Equal("https://pypi.org/simple",(await selector.SelectPyPiAsync("https://download.pytorch.org/whl/cu130/")).IndexUrl);
    }

    private static async Task DefaultTorch()
    {
        using var http=new HttpClient(new RejectRequestsHandler());
        using var selector=new PipMirrorSelector(http);
        var selected=await selector.SelectTorchAsync();
        Test.Equal("https://download.pytorch.org/whl/cu130/",selected.IndexUrl);
        Test.Equal(selected.IndexUrl,selected.FindLinksUrl);
    }

    private static async Task CancelledSelection()
    {
        using var http=new HttpClient(new RejectRequestsHandler());
        using var selector=new PipMirrorSelector(http);using var cancellation=new CancellationTokenSource();cancellation.Cancel();
        await Test.ThrowsAsync<OperationCanceledException>(()=>selector.SelectPyPiAsync(ct:cancellation.Token));
        await Test.ThrowsAsync<OperationCanceledException>(()=>selector.SelectTorchAsync(ct:cancellation.Token));
    }

    private sealed class RejectRequestsHandler:HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken ct)
            =>throw new InvalidOperationException("默认选源不应请求镜像或测速");
    }

    private static async Task EmptyPackageIndex()
    {
        var runner=new PackageRunner();
        var service=new PackageService(runner,mirrorSelectorFactory:_=>new(new HttpClient(new RejectRequestsHandler()),ownsClient:true));
        await service.InstallAsync(new(){PythonPath="python"},["pip"],new(){PipIndexUrl=""});
        var args=runner.Command!.Arguments.ToList();var index=args.IndexOf("--index-url");
        Test.True(index>=0);Test.Equal("https://pypi.org/simple",args[index+1]);
    }

    private static async Task PackageSource()
    {
        var runner=new PackageRunner();
        var service=new PackageService(runner,mirrorSelectorFactory:_=>new(new HttpClient(new RejectRequestsHandler()),ownsClient:true));
        await service.InstallAsync(new(){PythonPath="python"},["pip"],new(){PipIndexUrl="https://custom.test/simple"});
        var args=runner.Command!.Arguments.ToList();var index=args.IndexOf("--index-url");
        Test.True(index>=0);Test.Equal("https://custom.test/simple",args[index+1]);
    }

    private sealed class PackageRunner:IProcessRunner
    {
        public CommandSpec? Command;
        public Task<CommandResult> RunAsync(CommandSpec command,Action<string>? output=null,CancellationToken cancellationToken=default)
        {Command=command;return Task.FromResult(new CommandResult(0,"",""));}
    }

    private static async Task FastestPyPi()
    {
        var sources=new[]{new PipMirror("slow","https://slow.test/simple"),new PipMirror("fast","https://fast.test/simple")};
        using var http=new HttpClient(new MirrorHandler());
        var selected=await new PipMirrorSelector(http,sources,[]).SelectFastestPyPiAsync("https://pypi.org/simple");
        Test.Equal("fast",selected.Name);
    }

    private static async Task TorchCompatibility()
    {
        var mirrors=new[]{new PipTorchMirror("Aliyun","https://mirror.test/cu130/","https://mirror.test/cu130/"),
            new PipTorchMirror("official","https://official.test/whl/cu130/","https://official.test/whl/cu130/")};
        using var http=new HttpClient(new MirrorHandler());
        var selected=await new PipMirrorSelector(http,[],mirrors).SelectFastestTorchAsync([
            "torch-2.14.0+cu130-cp313-cp313-win_amd64.whl",
            "torchvision-0.29.0+cu130-cp313-cp313-win_amd64.whl",
            "torchaudio-2.11.0+cu130-cp313-cp313-win_amd64.whl"]);
        Test.Equal("official",selected.Name);
    }

    private static async Task OfficialFallback()
    {
        using var http=new HttpClient(new AlwaysMissingHandler());
        var selected=await new PipMirrorSelector(http,[],[]).SelectFastestPyPiAsync("https://custom.test/simple");
        Test.Equal("PyPI 官方",""+selected.Name);
        Test.Equal("https://pypi.org/simple",selected.IndexUrl);
    }

    private sealed class MirrorHandler : HttpMessageHandler
    {
        protected override async Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken ct)
        {
            var host=request.RequestUri!.Host;
            if(host=="mirror.test"&&request.Method==HttpMethod.Head&&request.RequestUri.AbsolutePath.Contains("torchaudio-",StringComparison.Ordinal))
                return new(HttpStatusCode.NotFound);
            await Task.Delay(host=="slow.test"?120:host=="fast.test"?5:15,ct);
            if(request.Method==HttpMethod.Get&&request.RequestUri.AbsolutePath.EndsWith("/pip/",StringComparison.Ordinal))
                return new(HttpStatusCode.OK){Content=new StringContent($"<a href=\"https://{host}/pip.whl\">pip</a>")};
            return new(request.Method==HttpMethod.Head?HttpStatusCode.OK:HttpStatusCode.PartialContent)
                {Content=new ByteArrayContent(new byte[1024*1024])};
        }
    }
    private sealed class AlwaysMissingHandler : HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken ct)
            =>Task.FromResult(new HttpResponseMessage(HttpStatusCode.NotFound));
    }
}
