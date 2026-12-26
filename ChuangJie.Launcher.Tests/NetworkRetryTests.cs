using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class NetworkRetryTests
{
    public static IEnumerable<TestCase> Cases=>[
        new("mirrors/validated routes and CUDA fallback",Routes),
        new("mirrors/automatic mode compares official and fallback sources",AutomaticRoutes),
        new("mirrors/package probe samples real wheel bytes",WheelProbe),
        new("mirrors/git probe recognizes short smart-protocol response",GitProbe),
        new("resilience/routed pip changes source before repeating long retries",RoutedPipFallback),
        new("kernel/stable rollback and no unnecessary installs",Rollback),
        new("kernel/tracked local edits and untracked files survive version switch",DirtyTrackedSwitch),
        new("kernel/dependency failure restores local edits and original version",DirtyRollback),
        new("kernel/conflicting local edit safely blocks version switch",DirtyConflict),
        new("resilience/pip switches sources silently and keeps pins",PipFallback),
        new("resilience/pip does not retry dependency conflicts",PipConflict),
        new("resilience/pip retries beyond original retry budget",LongOutage),
        new("resilience/pip cancellation ends network recovery",Cancel),
        new("resilience/git retries connection reset without changing origin",GitFallback),
        new("resilience/git retries low speed interruption",GitLowSpeedFallback),
        new("resilience/git local operations are not retried",GitLocal),
        new("resilience/pip CUDA 13 fallback keeps exact CUDA pins",TorchPins),
        new("resilience/git interrupted clone cleans owned staging before recovery",Clone),
        new("resilience/git refuses existing user files before clone",ExistingClone)
        ,new("resilience/git does not delete a concurrent target",ConcurrentClone)
    ];
    private sealed class Runner(Func<int,CommandSpec,CommandResult> action):IProcessRunner
    {
        public List<CommandSpec> Commands=[];
        public Task<CommandResult> RunAsync(CommandSpec c,Action<string>? output=null,CancellationToken cancellationToken=default)
        {cancellationToken.ThrowIfCancellationRequested();Commands.Add(c);output?.Invoke("Looking in indexes: https://mirrors.aliyun.com/pypi/simple");return Task.FromResult(action(Commands.Count,c));}
    }
    private static CommandSpec Pip(params string[] packages)=>new("python",["-m","pip","install","--index-url","https://pypi.org/simple",..packages]);

    private static Task AutomaticRoutes()
    {
        MirrorRoutes.Source[] git=[..MirrorRoutes.Catalog["kernel"],new("official","官方源","https://github.com")];
        Test.True(MirrorRoutes.RankAutomatic("kernel",git,[new("proxy",340),new("jihulab",null),new("official",100)])
            .Select(x=>x.Key).Take(2).SequenceEqual(["official","proxy"]));
        Test.True(MirrorRoutes.RankAutomatic("kernel",git,[new("proxy",null),new("jihulab",null),new("official",100)])
            .Select(x=>x.Key).SequenceEqual(["official","jihulab","proxy"]));
        MirrorRoutes.Source[] pip=[..MirrorRoutes.Catalog["pip"],new("official","官方源","https://pypi.org/simple")];
        Test.True(MirrorRoutes.RankAutomatic("pip",pip,[new("tsinghua",1),new("official",100),new("ali",70)])
            .Select(x=>x.Key).SequenceEqual(["ali","official"]));
        Test.True(MirrorRoutes.RankAutomatic("pip",pip,[]).Select(x=>x.Key).SequenceEqual(["official","ali"]));
        MirrorRoutes.Source[] cuda=[..MirrorRoutes.Catalog["cuda"],new("official","PyTorch 官方","https://download.pytorch.org/whl")];
        Test.True(MirrorRoutes.RankAutomatic("cuda",cuda,[]).Select(x=>x.Key).SequenceEqual(["official","nju","ali"]));
        return Task.CompletedTask;
    }

    private sealed class ProbeHandler(Func<HttpRequestMessage,HttpContent> content):HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken ct)
            =>Task.FromResult(new HttpResponseMessage(System.Net.HttpStatusCode.OK){RequestMessage=request,Content=content(request)});
    }

    private static async Task WheelProbe()
    {
        var binary=true;
        var requests=0;
        FirstChunkThenBlockingStream? streamedListing=null;
        using var http=new HttpClient(new ProbeHandler(request=>
        {
            requests++;
            if(request.RequestUri!.AbsolutePath.EndsWith("/packaging/"))
                return new StringContent("<a href='../../wheel/packaging-25.0-py3-none-any.whl#sha256=fixture'>wheel</a>");
            if(request.RequestUri.AbsolutePath.EndsWith("/cu128/torch/"))
            {
                streamedListing=new FirstChunkThenBlockingStream(
                    "<a href='../../wheel/torch-2.9.0%2Bcu128-cp313-cp313-win_amd64.whl'>wheel</a>"u8.ToArray());
                return new StreamContent(streamedListing);
            }
            Test.Equal(65535L,request.Headers.Range!.Ranges.Single().To);
            if(!binary)return new StringContent("<html>download unavailable</html>");
            var data=new byte[65536];
            "PK\u0003\u0004"u8.CopyTo(data);
            return new ByteArrayContent(data);
        }));
        var source=new MirrorRoutes.Source("official","PyPI","https://pypi.org/simple");
        Test.True((await MirrorRoutes.Probe(http,"pip",source,null,default)).Ms>0);
        binary=false;
        Test.Equal(null,(await MirrorRoutes.Probe(http,"pip",source,null,default)).Ms);
        binary=true;
        var torch=new MirrorRoutes.Source("official","PyTorch","https://download.pytorch.org/whl");
        Test.True((await MirrorRoutes.Probe(http,"torch",torch,"cu128",default)).Ms>0);
        Test.Equal(1,streamedListing!.ReadCount);
        Test.Equal(6,requests);
    }

    private sealed class FirstChunkThenBlockingStream(byte[] data):MemoryStream(data)
    {
        public int ReadCount{get;private set;}
        public override async ValueTask<int> ReadAsync(Memory<byte> buffer,CancellationToken ct=default)
        {
            ReadCount++;
            if(ReadCount==1)return await base.ReadAsync(buffer,ct);
            await Task.Delay(Timeout.Infinite,ct);
            return 0;
        }
    }

    private static async Task GitProbe()
    {
        var protocol=true;
        string? mirrorRequest=null;
        using var http=new HttpClient(new ProbeHandler(request=>
        {
            Test.True(request.Headers.GetValues("Git-Protocol").Contains("version=2"));
            if(request.RequestUri!.Host=="jihulab.com")mirrorRequest=request.RequestUri.AbsoluteUri;
            return new StringContent(protocol?"000eversion 2\n0000":"<html>git-upload-pack</html>",
                System.Text.Encoding.UTF8,protocol?"application/x-git-upload-pack-advertisement":"text/html");
        }));
        var source=new MirrorRoutes.Source("official","GitHub","https://github.com");
        Test.True((await MirrorRoutes.Probe(http,"kernel",source,null,default)).Ms>0);
        var mirror=MirrorRoutes.Catalog["kernel"].Single(x=>x.Key=="jihulab");
        Test.True((await MirrorRoutes.Probe(http,"kernel",mirror,null,default)).Ms>0);
        Test.Equal("https://jihulab.com/hanamizuki/comfyui.git/info/refs?service=git-upload-pack",mirrorRequest);
        protocol=false;
        Test.Equal(null,(await MirrorRoutes.Probe(http,"kernel",source,null,default)).Ms);
    }

    private static async Task RoutedPipFallback()
    {
        var network=new NetworkSettings{Mirrors=new(){["pip"]="ali"}};
        var runner=new Runner((count,_)=>count==1?new(1,"","ReadTimeoutError"):new(0,"ok",""));
        Test.True((await new NetworkCommandRunner(runner).RunAsync(Pip("packaging==25.0"),network)).Success);
        Test.Equal(2,runner.Commands.Count);
        Test.Equal("15",runner.Commands[0].Environment!["PIP_TIMEOUT"]);
        Test.Equal("0",runner.Commands[0].Environment!["PIP_RETRIES"]);
        Test.True(runner.Commands[0].Arguments.Contains("https://mirrors.aliyun.com/pypi/simple"));
        Test.True(!runner.Commands[1].Arguments.Contains("https://mirrors.aliyun.com/pypi/simple"));
        Test.True(runner.Commands.All(c=>c.Arguments.Contains("packaging==25.0")));

        network.Mirrors["pip"]="official";
        runner=new Runner((_,_)=>new(1,"","ReadTimeoutError"));
        Test.True(!(await new NetworkCommandRunner(runner).RunAsync(Pip("packaging==25.0"),network)).Success);
        Test.Equal(1,runner.Commands.Count);
        Test.Equal("120",runner.Commands[0].Environment!["PIP_TIMEOUT"]);
    }

    private sealed record KernelFixture(string Root,string Current,string Target,EnvironmentProfile Profile,GitReference Version);
    private static async Task<KernelFixture> CreateKernelFixture(string name,bool conflict=false,bool missingDependency=false)
    {
        var root=Test.Fixture(name);var process=new ProcessRunner();
        async Task<string> Git(params string[] args)
        {
            var result=await process.RunAsync(new("git",args,root));result.EnsureSuccess();return result.StandardOutput.Trim();
        }
        async Task Commit(string message)
        {
            await Git("add","-A");
            await Git("-c","user.name=Fixture","-c","user.email=test@example.invalid","commit","-m",message);
        }
        try
        {
            await Git("init","-b","original");
            await Git("config","user.name","Fixture");await Git("config","user.email","test@example.invalid");
            await File.WriteAllTextAsync(Path.Combine(root,"requirements.txt"),missingDependency?"chuangjie-kernel-missing-fixture==999999\n":"# target version\n");
            await File.WriteAllTextAsync(Path.Combine(root,"local.cfg"),"base\n");
            await File.WriteAllTextAsync(Path.Combine(root,"local-unstaged.cfg"),"base\n");
            await Commit("target version");
            var target=await Git("rev-parse","HEAD");await Git("tag","v1.0.0",target);

            if(conflict)
                await File.WriteAllTextAsync(Path.Combine(root,"local.cfg"),"current version\n");
            else
                await File.WriteAllTextAsync(Path.Combine(root,"requirements.txt"),"# current version\n");
            await Commit("current version");
            var current=await Git("rev-parse","HEAD");

            if(conflict)
                await File.WriteAllTextAsync(Path.Combine(root,"local.cfg"),"user local edit\n");
            else
            {
                await File.WriteAllTextAsync(Path.Combine(root,"local.cfg"),"user staged edit\n");
                await Git("add","local.cfg");
                await File.WriteAllTextAsync(Path.Combine(root,"local-unstaged.cfg"),"user unstaged edit\n");
            }
            var customNodes=Path.Combine(root,"custom_nodes");Directory.CreateDirectory(customNodes);
            await File.WriteAllTextAsync(Path.Combine(customNodes,"user-node.py"),"USER DATA - preserve\n");

            var profile=new EnvironmentProfile{PythonPath=@"C:\Python314\python.exe",ComfyPath=root,GitPath="git"};
            return new(root,current,target,profile,new("v1.0.0",target,"fixture","2026-01-01","稳定版",false));
        }
        catch
        {
            CleanupKernelFixture(root);
            throw;
        }
    }
    private static async Task<string> FixtureGit(KernelFixture fixture,ProcessRunner process,params string[] args)
    {
        var result=await process.RunAsync(new("git",args,fixture.Root));result.EnsureSuccess();return result.StandardOutput.Trim();
    }
    private static void CleanupKernelFixture(string path)
    {
        var fixtureRoot=Path.GetFullPath(Path.Combine(AppContext.BaseDirectory,"..","..","..","..","fixtures"));
        var root=Path.GetFullPath(path);var prefix=Path.TrimEndingDirectorySeparator(fixtureRoot)+Path.DirectorySeparatorChar;
        if(!root.StartsWith(prefix,StringComparison.OrdinalIgnoreCase))throw new InvalidOperationException("Refusing to delete fixture outside the test fixtures directory.");
        if(Directory.Exists(root))
        {
            foreach(var file in Directory.EnumerateFiles(root,"*",SearchOption.AllDirectories))File.SetAttributes(file,FileAttributes.Normal);
            foreach(var directory in Directory.EnumerateDirectories(root,"*",SearchOption.AllDirectories).OrderByDescending(value=>value.Length))File.SetAttributes(directory,FileAttributes.Directory);
            File.SetAttributes(root,FileAttributes.Directory);Directory.Delete(root,true);
        }
    }
    private static async Task Routes()
    {
        var n=new NetworkSettings{Mirrors=new(){["pip"]="official",["cuda"]="ali",["kernel"]="proxy",["python"]="huawei"}};
        var uri=new Uri("https://www.python.org/ftp/python/3.13.11/python-3.13.11-amd64.exe");
        var routes=await MirrorRoutes.DownloadsAsync(n,uri,null,default);
        Test.Equal("mirrors.huaweicloud.com",routes[0].Host);Test.Equal(uri,routes[^1]);
        Test.Equal(1,(await MirrorRoutes.DownloadsAsync(n,new Uri(uri+"?token=private"),null,default)).Length);
        var withCredentials=new UriBuilder("https://example.org/"){UserName="fixture",Password="fake"};
        Test.True(!MirrorRoutes.Valid(withCredentials.Uri.AbsoluteUri));
        var runner=new Runner((count,_)=>count<3?new(1,"","No matching distribution found"):new(0,"ok",""));
        var cmd=new CommandSpec("python",["-m","pip","install","--index-url","https://download.pytorch.org/whl/cu130","torch==2.9.0+cu130"]);
        Test.True((await new NetworkCommandRunner(runner).RunAsync(cmd,n)).Success);
        Test.True(runner.Commands[0].Arguments.Contains("https://mirrors.aliyun.com/pytorch-wheels/cu130/"));
        Test.True(runner.Commands[1].Arguments.Contains("https://mirrors.nju.edu.cn/pytorch/whl/cu130/"));
        Test.True(runner.Commands[2].Arguments.Contains("https://download.pytorch.org/whl/cu130/"));
        var git=new Runner((count,_)=>count<3?new(1,"","403"):new(0,"ok",""));
        await new NetworkCommandRunner(git,channel:"kernel").RunAsync(new("git",["ls-remote","https://github.com/Comfy-Org/ComfyUI.git"]),n);
        Test.Equal(3,git.Commands.Count);
        Test.True(git.Commands[0].Arguments.Any(x=>x.Contains("gh-proxy.com")));
        Test.True(git.Commands[1].Arguments.Any(x=>x.Contains("url.https://jihulab.com/hanamizuki/comfyui.insteadOf=https://github.com/Comfy-Org/ComfyUI")));
        Test.True(!git.Commands[2].Arguments.Any(x=>x.Contains("insteadOf")));
        Test.True(git.Commands[0].Arguments.Contains("http.lowSpeedTime=15"));
        Test.True(git.Commands[2].Arguments.Contains("http.lowSpeedTime=120"));
    }
    private static async Task Rollback()
    {
        var dir=Test.Fixture("内核回退");
        var process=new ProcessRunner();
        async Task<string> Git(params string[] args)
        {
            var result=await process.RunAsync(new("git",args,dir));result.EnsureSuccess();return result.StandardOutput.Trim();
        }
        await Git("init","-b","original");
        async Task Commit(string content)
        {
            await File.WriteAllTextAsync(Path.Combine(dir,"requirements.txt"),content);
            await Git("add","requirements.txt");
            await Git("-c","user.name=Fixture","-c","user.email=test@example.invalid","commit","-m","fixture");
        }
        await Commit("# version one");
        await Commit("chuangjie-test-nonexistent-package==1.0");
        await Git("tag","v1.0.0");
        var target=await Git("rev-parse","HEAD");
        await Commit("# version three");
        var initial=await Git("rev-parse","HEAD");
        var profile=new EnvironmentProfile{PythonPath="python",ComfyPath=dir,GitPath="git"};
        var service=new KernelSwitcher(process);
        var version=new GitReference("v1.0.0",target,"","","稳定版",false);
        await Test.ThrowsAsync<ApplicationException>(()=>service.SwitchAsync(profile,version,
            missing=>throw new ApplicationException("模拟准备依赖失败"),_=>{},default));
        Test.Equal(initial,await Git("rev-parse","HEAD"));
        Test.Equal("original",await Git("rev-parse","--abbrev-ref","HEAD"));
        // A successful repair activates a different Python. Restoring the original still requires a repair.
        await service.SwitchAsync(profile,version,_=>Task.CompletedTask,_=>{},default);
        await Git("checkout","original");
        await Test.ThrowsAsync<ApplicationException>(()=>service.SwitchAsync(profile,version,
            _=>throw new ApplicationException("原环境仍缺少依赖"),_=>{},default));
        Test.Equal(initial,await Git("rev-parse","HEAD"));
        await Git("tag","v0.9.0","HEAD~2");
        var first=await Git("rev-parse","HEAD~2");
        await service.SwitchAsync(profile,version with{Name="v0.9.0",CommitHash=first},
            _=>throw new Exception("unexpected install"),_=>{},default);
        Test.Equal(first,await Git("rev-parse","HEAD"));
    }
    private static async Task DirtyTrackedSwitch()
    {
        var fixture=await CreateKernelFixture("kernel-dirty-switch");var process=new ProcessRunner();
        try
        {
            await new KernelSwitcher(process).SwitchAsync(fixture.Profile,fixture.Version,
                _=>throw new Exception("unexpected dependency install"),_=>{},default);
            Test.Equal(fixture.Target,await FixtureGit(fixture,process,"rev-parse","HEAD"));
            Test.Equal("user staged edit",(await File.ReadAllTextAsync(Path.Combine(fixture.Root,"local.cfg"))).Trim());
            Test.Equal("user unstaged edit",(await File.ReadAllTextAsync(Path.Combine(fixture.Root,"local-unstaged.cfg"))).Trim());
            Test.Equal("USER DATA - preserve",(await File.ReadAllTextAsync(Path.Combine(fixture.Root,"custom_nodes","user-node.py"))).Trim());
            var staged=await process.RunAsync(new("git",["diff","--cached","--quiet","--","local.cfg"],fixture.Root));
            var unstaged=await process.RunAsync(new("git",["diff","--quiet","--","local-unstaged.cfg"],fixture.Root));
            Test.True(!staged.Success,"The original staged edit was not restored to the index.");
            Test.True(!unstaged.Success,"The original unstaged edit was not restored to the worktree.");
            Test.True((await FixtureGit(fixture,process,"status","--porcelain=v1")).Contains("?? custom_nodes",StringComparison.Ordinal));
            Test.True((await FixtureGit(fixture,process,"stash","list")).Contains("ChuangJie kernel before kernel switch",StringComparison.Ordinal));
            Test.Equal(1,(await FixtureGit(fixture,process,"worktree","list","--porcelain")).Split('\n').Count(line=>line.StartsWith("worktree ",StringComparison.Ordinal)));
        }
        finally{CleanupKernelFixture(fixture.Root);}
    }
    private static async Task DirtyRollback()
    {
        var fixture=await CreateKernelFixture("kernel-dirty-rollback",missingDependency:true);var process=new ProcessRunner();
        try
        {
            await Test.ThrowsAsync<ApplicationException>(()=>new KernelSwitcher(process).SwitchAsync(fixture.Profile,fixture.Version,
                missing=>{Test.True(missing.Contains("chuangjie-kernel-missing-fixture==999999",StringComparer.Ordinal));throw new ApplicationException("simulated dependency failure");},_=>{},default));
            Test.Equal(fixture.Current,await FixtureGit(fixture,process,"rev-parse","HEAD"));
            Test.Equal("user staged edit",(await File.ReadAllTextAsync(Path.Combine(fixture.Root,"local.cfg"))).Trim());
            Test.Equal("user unstaged edit",(await File.ReadAllTextAsync(Path.Combine(fixture.Root,"local-unstaged.cfg"))).Trim());
            Test.Equal("USER DATA - preserve",(await File.ReadAllTextAsync(Path.Combine(fixture.Root,"custom_nodes","user-node.py"))).Trim());
            Test.True((await FixtureGit(fixture,process,"stash","list")).Split('\n',StringSplitOptions.RemoveEmptyEntries).Length>=2);
            Test.Equal(1,(await FixtureGit(fixture,process,"worktree","list","--porcelain")).Split('\n').Count(line=>line.StartsWith("worktree ",StringComparison.Ordinal)));
        }
        finally{CleanupKernelFixture(fixture.Root);}
    }
    private static async Task DirtyConflict()
    {
        var fixture=await CreateKernelFixture("kernel-dirty-conflict",conflict:true);var process=new ProcessRunner();
        try
        {
            await Test.ThrowsAsync<InvalidOperationException>(()=>new KernelSwitcher(process).SwitchAsync(fixture.Profile,fixture.Version,
                _=>throw new Exception("dependency audit must not run after a stash conflict"),_=>{},default));
            Test.Equal(fixture.Current,await FixtureGit(fixture,process,"rev-parse","HEAD"));
            Test.Equal("user local edit",(await File.ReadAllTextAsync(Path.Combine(fixture.Root,"local.cfg"))).Trim());
            var changes=(await FixtureGit(fixture,process,"status","--porcelain=v1")).Split('\n',StringSplitOptions.RemoveEmptyEntries);
            Test.True(changes.Any(line=>line.Contains("local.cfg",StringComparison.Ordinal)));
            Test.True(changes.All(line=>!line.Contains("UU",StringComparison.Ordinal)));
            Test.True((await FixtureGit(fixture,process,"stash","list")).Contains("ChuangJie kernel before kernel switch",StringComparison.Ordinal));
            Test.Equal(1,(await FixtureGit(fixture,process,"worktree","list","--porcelain")).Split('\n').Count(line=>line.StartsWith("worktree ",StringComparison.Ordinal)));
        }
        finally{CleanupKernelFixture(fixture.Root);}
    }
    private static async Task PipFallback()
    {
        var runner=new Runner((n,c)=>n<3?new(1,"","ReadTimeoutError: connection timed out"):new(0,"ok",""));var logs=new List<string>();
        var result=await new NetworkCommandRunner(runner,TimeSpan.Zero).RunAsync(Pip("numpy==2.0"),new(),logs.Add);
        Test.True(result.Success);Test.Equal(3,runner.Commands.Count);Test.True(runner.Commands.All(x=>x.Arguments.Contains("numpy==2.0")));
        Test.True(runner.Commands.Select(c=>c.Arguments[c.Arguments.ToList().IndexOf("--index-url")+1]).Distinct().Count()>1);
        Test.Equal(0,logs.Count);Test.Equal("120",runner.Commands[0].Environment!["PIP_DEFAULT_TIMEOUT"]);
    }
    private static async Task PipConflict()
    {
        var runner=new Runner((_,_)=>new(1,"","ResolutionImpossible: dependency conflicts"));
        var r=await new NetworkCommandRunner(runner,TimeSpan.Zero).RunAsync(Pip("numpy==2.0"));Test.True(!r.Success);Test.Equal(1,runner.Commands.Count);
    }
    private static async Task LongOutage()
    {
        var runner=new Runner((n,_)=>n<15?new(1,"","Connection reset by peer"):new(0,"ok",""));
        var r=await new NetworkCommandRunner(runner,TimeSpan.Zero).RunAsync(Pip("numpy==2.0"));Test.True(r.Success);Test.Equal(15,runner.Commands.Count);
    }
    private static async Task Cancel()
    {
        using var cts=new CancellationTokenSource();var runner=new Runner((_,_)=>{cts.Cancel();return new(1,"","Connection reset by peer");});
        await Test.ThrowsAsync<OperationCanceledException>(()=>new NetworkCommandRunner(runner,TimeSpan.Zero).RunAsync(Pip("numpy"),ct:cts.Token));Test.Equal(1,runner.Commands.Count);
    }
    private static async Task GitFallback()
    {
        var runner=new Runner((n,_)=>n==1?new(128,"","fatal: Recv failure: Connection was reset"):new(0,"ok",""));
        var r=await new NetworkCommandRunner(runner,TimeSpan.Zero).RunAsync(new("git",["fetch","--tags","origin"]),new());
        Test.True(r.Success);Test.Equal(2,runner.Commands.Count);Test.True(runner.Commands.All(x=>x.Arguments.Contains("origin")));
        Test.True(runner.Commands[1].Arguments.Any(x=>x.Contains("insteadOf=https://github.com/")));
    }
    private static async Task GitLocal()
    {
        var runner=new Runner((_,_)=>new(128,"","Connection reset by peer"));
        var r=await new NetworkCommandRunner(runner,TimeSpan.Zero).RunAsync(new("git",["status","--porcelain"]));Test.True(!r.Success);Test.Equal(1,runner.Commands.Count);
    }
    private static async Task GitLowSpeedFallback()
    {
        var runner=new Runner((n,_)=>n==1?new(128,"","fatal: Operation too slow. Less than 1 bytes/sec transferred the last 120 seconds"):new(0,"ok",""));
        var r=await new NetworkCommandRunner(runner,TimeSpan.Zero).RunAsync(new("git",["fetch","--tags","origin"]),new());
        Test.True(r.Success);Test.Equal(2,runner.Commands.Count);
    }
    private static async Task TorchPins()
    {
        var pins=new[]{"torch==2.14.0+cu130","torchvision==0.29.0+cu130","torchaudio==2.11.0+cu130"};
        var runner=new Runner((n,_)=>n==1?new(1,"","ReadTimeoutError"):new(0,"ok",""));
        await new NetworkCommandRunner(runner,TimeSpan.Zero).RunAsync(new("python",["-m","pip","install","--index-url","https://download.pytorch.org/whl/cu130/",..pins]));
        Test.True(runner.Commands[1].Arguments.Contains("https://mirrors.aliyun.com/pytorch-wheels/cu130/"));Test.True(pins.All(runner.Commands[1].Arguments.Contains));
    }
    private static async Task Clone()
    {
        var root=Test.Fixture("clone-recovery");var target=Path.Combine(root,"checkout");
        var runner=new Runner((n,c)=>{
            var stage=c.Arguments[^1];Test.True(!Directory.Exists(stage));Directory.CreateDirectory(stage);File.WriteAllText(Path.Combine(stage,"data"),n.ToString());
            return n==1?new(128,"","Connection reset by peer"):new(0,"ok","");
        });
        var r=await new NetworkCommandRunner(runner,TimeSpan.Zero).RunAsync(new("git",["clone","--","https://github.com/Comfy-Org/ComfyUI.git",target],root));
        Test.True(r.Success);Test.Equal("2",File.ReadAllText(Path.Combine(target,"data")));Test.Equal(1,Directory.GetDirectories(root).Length);
        Test.True(runner.Commands.All(c=>c.Arguments.Contains("https://github.com/Comfy-Org/ComfyUI.git")));
    }
    private static async Task ExistingClone()
    {
        var root=Test.Fixture("clone-existing");File.WriteAllText(Path.Combine(root,"user.txt"),"keep");var runner=new Runner((_,_)=>new(0,"",""));
        await Test.ThrowsAsync<IOException>(()=>new NetworkCommandRunner(runner,TimeSpan.Zero).RunAsync(new("git",["clone","--","https://github.com/Comfy-Org/ComfyUI.git",root])));
        Test.Equal("keep",File.ReadAllText(Path.Combine(root,"user.txt")));Test.Equal(0,runner.Commands.Count);
    }
    private static async Task ConcurrentClone()
    {
        var root=Test.Fixture("clone-concurrent");var target=Path.Combine(root,"checkout");
        var runner=new Runner((_,c)=>{var stage=c.Arguments[^1];Directory.CreateDirectory(stage);File.WriteAllText(Path.Combine(stage,"data"),"staged");Directory.CreateDirectory(target);File.WriteAllText(Path.Combine(target,"user.txt"),"keep");return new(0,"ok","");});
        await Test.ThrowsAsync<IOException>(()=>new NetworkCommandRunner(runner,TimeSpan.Zero).RunAsync(new("git",["clone","--","https://github.com/Comfy-Org/ComfyUI.git",target],root)));
        Test.Equal("keep",File.ReadAllText(Path.Combine(target,"user.txt")));
    }
}
