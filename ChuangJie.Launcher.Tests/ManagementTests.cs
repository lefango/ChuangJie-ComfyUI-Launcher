using System.Net;
using System.Security.Cryptography;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class ManagementTests
{
    public static IEnumerable<TestCase> Cases => [new("management/git history dirty guard", Git),new("management/git remote branch creates tracking branch",RemoteBranch), new("management/plugin disable reversible traversal rejected", Plugins), new("management/pip options cannot be injected", Pip), new("management/download checksum atomic", Download),new("management/download cancellation and HTTP failure preserve target",DownloadFailure),new("management/dependency failure propagated",DependencyFailure)];
    private static async Task DownloadFailure()
    {
        var folder=Test.Fixture("download-failure");var target=Path.Combine(folder,"existing.bin");File.WriteAllText(target,"original");
        using var client=new HttpClient(new FailureHandler());var service=new DownloadService(client);
        await Test.ThrowsAsync<HttpRequestException>(()=>service.DownloadAsync(new("https://fixture.invalid/fail"),target));
        using var cancellation=new CancellationTokenSource(TimeSpan.FromMilliseconds(50));
        await Test.ThrowsAsync<OperationCanceledException>(()=>service.DownloadAsync(new("https://fixture.invalid/slow"),target,ct:cancellation.Token));
        Test.Equal("original",File.ReadAllText(target));Test.Equal(0,Directory.GetFiles(folder,"*.part").Length);
    }
    private static async Task DependencyFailure()
    {
        var service=new PackageService(new FailedRunner(),mirrorSelectorFactory:NoProbe);
        await Test.ThrowsAsync<InvalidOperationException>(()=>service.InstallAsync(new(){PythonPath="fixture"},["missing-fixture-package"],new()));
    }
    private sealed class FailureHandler : HttpMessageHandler
    {
        protected override async Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken ct)
        {if(request.RequestUri!.AbsolutePath=="/slow")await Task.Delay(10000,ct);return new(HttpStatusCode.NotFound);}
    }
    private sealed class FailedRunner : IProcessRunner
    {
        public Task<CommandResult> RunAsync(CommandSpec command,Action<string>? onOutput=null,CancellationToken cancellationToken=default)
            => Task.FromResult(new CommandResult(1,"","No matching distribution found"));
    }
    private static async Task Git()
    {
        var root = Test.Fixture("git 中文"); var runner = new ProcessRunner();
        async Task Run(params string[] a) => (await runner.RunAsync(new("git", a, root))).EnsureSuccess();
        await Run("init", "-b", "main"); await Run("config", "user.name", "Fixture"); await Run("config", "user.email", "fixture@localhost");
        File.WriteAllText(Path.Combine(root, "test.txt"), "one"); await Run("add", "."); await Run("commit", "-m", "first");
        var p = new EnvironmentProfile { ComfyPath = root }; var service = new GitService(runner);
        await Run("tag","v1.0.0");await Run("tag","-a","v1.1.0","-m","release annotation");await Run("branch","dev");
        Test.True(!(await service.StatusAsync(p)).IsDirty); Test.Equal(1, (await service.HistoryAsync(p)).Count);
        var refs=await service.ReferencesAsync(p);var stable=refs.Single(x=>x.Name=="v1.1.0");
        Test.Equal("稳定版",stable.Kind);Test.Equal("first",stable.Subject);Test.Equal("main",refs.Single(x=>x.Name=="main").Name);
        Test.True(refs.Any(x=>x.Name=="v1.0.0"&&x.Kind=="稳定版"));Test.True(refs.Any(x=>x.Name=="dev"&&x.Kind=="开发版"));
        Test.Equal(true,refs.Single(x=>x.Name=="main").IsCurrent);
        File.WriteAllText(Path.Combine(root, "test.txt"), "dirty"); Test.True((await service.StatusAsync(p)).IsDirty);
        await Test.ThrowsAsync<InvalidOperationException>(() => service.CheckoutAsync(p, "HEAD")); Test.Equal("dirty", File.ReadAllText(Path.Combine(root, "test.txt")));
    }
    private static async Task RemoteBranch()
    {
        var root=Test.Fixture("git remote branch");var remote=Test.Fixture("git remote bare");var runner=new ProcessRunner();
        async Task Run(string cwd,params string[] a)=>(await runner.RunAsync(new("git",a,cwd))).EnsureSuccess();
        await Run(root,"init","-b","main");await Run(root,"config","user.name","Fixture");await Run(root,"config","user.email","fixture@localhost");
        File.WriteAllText(Path.Combine(root,"test.txt"),"one");await Run(root,"add",".");await Run(root,"commit","-m","first");await Run(root,"branch","feature");
        await Run(remote,"init","--bare");await Run(root,"remote","add","origin",remote);await Run(root,"push","origin","main","feature");await Run(root,"branch","-D","feature");await Run(root,"fetch","origin");
        var service=new GitService(runner);var profile=new EnvironmentProfile{ComfyPath=root};
        var refs=await service.ReferencesAsync(profile);Test.True(refs.Any(x=>x.Name=="origin/feature"&&x.IsRemote&&x.Kind=="开发版"));
        await service.SwitchBranchAsync(profile,"origin/feature");
        var state=await service.StatusAsync(profile);Test.Equal("feature",state.Branch);Test.True(!state.IsDirty);
    }
    private static async Task Plugins()
    {
        var root = Test.Fixture("plugins"); Directory.CreateDirectory(Path.Combine(root, "custom_nodes", "test-node"));
        var p = new EnvironmentProfile { ComfyPath = root }; var service = new PluginService(new ProcessRunner());
        await service.SetEnabledAsync(p, "test-node", false); Test.True(Directory.Exists(Path.Combine(root, "custom_nodes", "test-node.disabled")));
        await service.SetEnabledAsync(p, "test-node.disabled", true); Test.True((await service.ListAsync(p)).Single().Enabled);
        await Test.ThrowsAsync<ArgumentException>(() => service.SetEnabledAsync(p, "../other", false));
    }
    private static async Task Pip()
    {
        var fake = new CaptureRunner(); var svc = new PackageService(fake,mirrorSelectorFactory:NoProbe); var p = new EnvironmentProfile { PythonPath = "python" };
        await svc.InstallAsync(p, ["numpy==2.0", "pillow"], new() { PipIndexUrl = "https://pypi.org/simple" });
        Test.Equal("-m", fake.Last!.Arguments[0]); Test.True(fake.Last.Arguments.Contains("numpy==2.0"));
        Test.True(fake.Last.Arguments.Contains("--index-url")&&fake.Last.Arguments.Contains("https://pypi.org/simple"));
        await Test.ThrowsAsync<ArgumentException>(() => svc.InstallAsync(p, ["--target=../outside"], new()));
    }
    private static async Task Download()
    {
        var target = Path.Combine(Test.Fixture("download"), "model.bin"); File.WriteAllText(target, "old");
        using var client = new HttpClient(new Handler()); var svc = new DownloadService(client);
        await Test.ThrowsAsync<InvalidDataException>(() => svc.DownloadAsync(new("https://fixture.invalid/model"), target, expectedSha256: new string('0', 64)));
        Test.Equal("old", File.ReadAllText(target));
        await svc.DownloadAsync(new("https://fixture.invalid/model"), target, expectedSha256: Convert.ToHexString(SHA256.HashData("new"u8.ToArray())));
        Test.Equal("new", File.ReadAllText(target));
    }
    private sealed class Handler : HttpMessageHandler
    { protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage r, CancellationToken c) => Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { Content = new StringContent("new") }); }
    private sealed class CaptureRunner : IProcessRunner
    { public CommandSpec? Last; public Task<CommandResult> RunAsync(CommandSpec c, Action<string>? o = null, CancellationToken cancellationToken = default) { Last = c; return Task.FromResult(new CommandResult(0, "[]", "")); } }
    private static PipMirrorSelector NoProbe(NetworkSettings _) => new(new HttpClient(new RejectProbeHandler()),ownsClient:true);
    private sealed class RejectProbeHandler:HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken ct)
            =>throw new InvalidOperationException("安装依赖不应自动测速并更换配置源");
    }
}
