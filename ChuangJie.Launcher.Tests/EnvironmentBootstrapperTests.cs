using ChuangJie.Launcher.Core;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace ChuangJie.Launcher.Tests;

public static class EnvironmentBootstrapperTests
{
    public static IEnumerable<TestCase> Cases=>[
        new("bootstrap Sage prepares verified overlay and preserves receipt identity on retry",SageReady),
        new("bootstrap Sage skips only explicitly unsupported CPU or architecture",SageUnsupported),
        new("bootstrap Sage waits for network until cancelled and rejects invalid GPU or data",SageFailures),
        new("bootstrap Sage cancellation propagates without selecting Sage",SageCancel),
        new("bootstrap first profile identity is stable per interpreter and distinct across environments",SageIdentity),
        new("bootstrap refuses to delete unknown staging files",UnknownStaging),
        new("bootstrap retries only its marked staging directory",OwnedStaging),
        new("bootstrap clones into a clean directory beside its ownership marker",CloneDestination),
        new("bootstrap download progress shows percentage when known and indeterminate otherwise",ProgressPercent),
        new("bootstrap Python repairs a registered empty private runtime",PythonRepair),
        new("bootstrap Python installs a new runtime with an explicit log",PythonInstall),
        new("bootstrap Python preserves an installation registered elsewhere",PythonOtherDirectory),
        new("bootstrap Python preserves unknown target contents",PythonUnknownContents),
        new("bootstrap Python reports installer log when files remain missing",PythonMissingFiles),
        new("bootstrap Python reports installer log on repair failure",PythonRepairFailure),
        new("bootstrap Python protects a machine installation registered elsewhere",PythonMachineDirectory),
        new("bootstrap Python does not modify a machine-owned missing runtime",PythonMachineOwned),
        new("bootstrap Python repairs known remaining runtime files",PythonPartialRuntime),
        new("bootstrap Python repairs an executable with missing runtime dependencies",PythonBrokenExecutable),
        new("bootstrap Python reports verification failure with installer log",PythonVerificationFailure),
        new("bootstrap Python accepts installer success requiring reboot",PythonRestartRequired)
    ];
    private static async Task UnknownStaging()
    {
        var root=Test.Fixture("bootstrap-unknown");var staging=Path.Combine(LauncherPaths.TempRoot(root),"comfyui-staging");
        Directory.CreateDirectory(staging);File.WriteAllText(Path.Combine(staging,"keep.txt"),"user file");
        await Test.ThrowsAsync<IOException>(()=>Task.Run(()=>EnvironmentBootstrapper.PrepareStaging(root,"comfyui-staging")));
        Test.Equal("user file",File.ReadAllText(Path.Combine(staging,"keep.txt")));
    }
    private static Task OwnedStaging()
    {
        var root=Test.Fixture("bootstrap-owned");var staging=Path.Combine(LauncherPaths.TempRoot(root),"comfyui-staging");
        Directory.CreateDirectory(staging);File.WriteAllText(Path.Combine(staging,".chuangjie-owned"),"ChuangJie Launcher managed staging");
        File.WriteAllText(Path.Combine(staging,"partial.bin"),"partial");
        var result=EnvironmentBootstrapper.PrepareStaging(root,"comfyui-staging");
        Test.Equal(Path.GetFullPath(staging),Path.GetFullPath(result));
        Test.Equal(1,Directory.GetFileSystemEntries(staging).Length);
        Test.True(File.Exists(Path.Combine(staging,".chuangjie-owned")));
        return Task.CompletedTask;
    }
    private static async Task CloneDestination()
    {
        var root=Test.Fixture("bootstrap-clone");var origin=Path.Combine(root,"origin.git");Directory.CreateDirectory(origin);
        var runner=new ProcessRunner();(await runner.RunAsync(new("git",["init","--bare",origin],root))).EnsureSuccess();
        var target=EnvironmentBootstrapper.PrepareCloneStaging(root,"comfyui-staging");
        (await runner.RunAsync(new("git",["clone","--",origin,target],root))).EnsureSuccess();
        var stagingRoot=Path.GetDirectoryName(target)!;
        Test.True(File.Exists(Path.Combine(stagingRoot,".chuangjie-owned")));
        Test.True(Directory.Exists(Path.Combine(target,".git")));
    }
    private static Task ProgressPercent()
    {
        Test.Equal(42d,EnvironmentBootstrapper.DownloadPercent(new DownloadProgress(42,100)));
        Test.True(EnvironmentBootstrapper.DownloadPercent(new DownloadProgress(42,null)) is null);
        Test.Equal(100d,EnvironmentBootstrapper.DownloadPercent(new DownloadProgress(120,100)));
        return Task.CompletedTask;
    }
    private static async Task PythonRepair()
    {
        var root=Test.Fixture("python-repair 中文 空格");var directory=Path.Combine(root,"tools","python-3.13.11");
        Directory.CreateDirectory(directory);
        var runner=new PythonInstallerRunner(directory){RequireRepair=true};using var http=new HttpClient();
        await new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),null,default,directory+Path.DirectorySeparatorChar);
        Test.True(File.Exists(Path.Combine(directory,"python.exe")),"registered runtime must restore the missing executable");
        Test.True(runner.InstallerCommand!.Arguments.Contains("/repair"));
        Test.Equal(1,runner.Verifications);
    }
    private static async Task PythonInstall()
    {
        var root=Test.Fixture("python-install 中文 空格");var directory=Path.Combine(root,"tools","python-3.13.11");
        var runner=new PythonInstallerRunner(directory);using var http=new HttpClient();
        await new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),null,default);
        Test.True(File.Exists(Path.Combine(directory,"python.exe")));
        var args=runner.InstallerCommand!.Arguments.ToArray();var index=Array.IndexOf(args,"/log");
        Test.True(index>=0&&index+1<args.Length,"installer must write a diagnostic log");
        Test.True(Path.GetFullPath(args[index+1]).StartsWith(Path.Combine(root,"data","logs")+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase));
        Test.True(args.Contains("/norestart"));Test.True(!args.Contains("/repair"));
        Test.True(args.Contains("TargetDir="+directory));Test.True(args.Contains("AssociateFiles=0"));
        Test.Equal(1,runner.Verifications);
    }
    private static async Task PythonOtherDirectory()
    {
        var root=Test.Fixture("python-other");var directory=Path.Combine(root,"tools","python-3.13.11");
        var other=Path.Combine(root,"other-python");Directory.CreateDirectory(other);File.WriteAllText(Path.Combine(other,"keep.txt"),"keep");
        var runner=new PythonInstallerRunner(directory);using var http=new HttpClient();
        await Test.ThrowsAsync<IOException>(()=>new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),null,default,other));
        Test.True(runner.InstallerCommand==null);Test.Equal("keep",File.ReadAllText(Path.Combine(other,"keep.txt")));
    }
    private static async Task PythonUnknownContents()
    {
        var root=Test.Fixture("python-unknown");var directory=Path.Combine(root,"tools","python-3.13.11");
        Directory.CreateDirectory(directory);File.WriteAllText(Path.Combine(directory,"keep.txt"),"keep");
        var runner=new PythonInstallerRunner(directory);using var http=new HttpClient();
        await Test.ThrowsAsync<IOException>(()=>new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),null,default,directory));
        Test.True(runner.InstallerCommand==null);Test.Equal("keep",File.ReadAllText(Path.Combine(directory,"keep.txt")));
    }
    private static async Task PythonMissingFiles()
    {
        var root=Test.Fixture("python-missing");var directory=Path.Combine(root,"tools","python-3.13.11");
        var runner=new PythonInstallerRunner(directory){CreateExecutable=false};using var http=new HttpClient();
        try{await new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),null,default,directory);throw new Exception("Expected missing file failure");}
        catch(InvalidDataException ex){Test.True(ex.Message.Contains(Path.Combine(root,"data","logs")),"missing file failure must identify the installer log");}
        Test.Equal(0,runner.Verifications);
    }
    private static async Task PythonRepairFailure()
    {
        var root=Test.Fixture("python-failure");var directory=Path.Combine(root,"tools","python-3.13.11");
        var runner=new PythonInstallerRunner(directory){InstallerExitCode=1603,CreateExecutable=false};using var http=new HttpClient();
        try{await new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),null,default,directory);throw new Exception("Expected installer failure");}
        catch(InvalidOperationException ex){Test.True(ex.Message.Contains("1603")&&ex.Message.Contains(Path.Combine(root,"data","logs")),"failure must identify exit code and installer log");}
        Test.Equal(0,runner.Verifications);
    }
    private static async Task PythonMachineDirectory()
    {
        var root=Test.Fixture("python-machine");var directory=Path.Combine(root,"tools","python-3.13.11");
        var runner=new PythonInstallerRunner(directory);using var http=new HttpClient();
        await Test.ThrowsAsync<IOException>(()=>new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),null,default,null,Path.Combine(root,"machine-python")));
        Test.True(runner.InstallerCommand==null);
    }
    private static async Task PythonPartialRuntime()
    {
        var root=Test.Fixture("python-partial");var directory=Path.Combine(root,"tools","python-3.13.11");
        Directory.CreateDirectory(Path.Combine(directory,"Lib"));File.WriteAllText(Path.Combine(directory,"python313.dll"),"installed DLL");
        var runner=new PythonInstallerRunner(directory){RequireRepair=true};using var http=new HttpClient();
        await new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),null,default,directory);
        Test.True(File.Exists(Path.Combine(directory,"python.exe")));Test.Equal("installed DLL",File.ReadAllText(Path.Combine(directory,"python313.dll")));
    }
    private static async Task PythonMachineOwned()
    {
        var root=Test.Fixture("python-machine-owned");var directory=Path.Combine(root,"tools","python-3.13.11");
        var runner=new PythonInstallerRunner(directory);using var http=new HttpClient();
        try{await new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),null,default,null,directory);throw new Exception("Expected machine-owned runtime protection");}
        catch(IOException ex){Test.True(ex.Message.Contains("系统级"));}
        Test.True(runner.InstallerCommand==null);
    }
    private static async Task PythonBrokenExecutable()
    {
        var root=Test.Fixture("python-broken");var directory=Path.Combine(root,"tools","python-3.13.11");Directory.CreateDirectory(directory);
        File.WriteAllText(Path.Combine(directory,"python.exe"),"broken runtime");
        var runner=new PythonInstallerRunner(directory){RequireRepair=true,FailFirstVerification=true};using var http=new HttpClient();
        await new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),null,default,directory);
        Test.True(runner.InstallerCommand!=null&&runner.InstallerCommand.Arguments.Contains("/repair"));Test.Equal(2,runner.Verifications);
    }
    private static async Task PythonVerificationFailure()
    {
        var root=Test.Fixture("python-verify-failure");var directory=Path.Combine(root,"tools","python-3.13.11");
        var runner=new PythonInstallerRunner(directory){PythonVersion="3.13.10"};using var http=new HttpClient();
        try{await new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),null,default);throw new Exception("Expected verification failure");}
        catch(InvalidDataException ex){Test.True(ex.Message.Contains(Path.Combine(root,"data","logs"))&&ex.Message.Contains("3.13.10"));}
    }
    private static async Task PythonRestartRequired()
    {
        var root=Test.Fixture("python-reboot");var directory=Path.Combine(root,"tools","python-3.13.11");
        var runner=new PythonInstallerRunner(directory){InstallerExitCode=3010};using var http=new HttpClient();var messages=new List<string>();
        await new EnvironmentBootstrapper(runner,http).EnsurePython(directory,"installer.exe",root,new(),messages.Add,default);
        Test.Equal(1,runner.Verifications);Test.True(messages.Any(x=>x.Contains("重启")));
    }
    private static Task SageIdentity()
    {
        var root=Test.Fixture("bootstrap-sage-identity");var python=Path.Combine(root,"Scripts","python.exe");
        Test.Equal(EnvironmentBootstrapper.FirstProfileId(python),EnvironmentBootstrapper.FirstProfileId(Path.Combine(root,"Scripts","..","Scripts","python.exe")));
        Test.True(EnvironmentBootstrapper.FirstProfileId(python)!=EnvironmentBootstrapper.FirstProfileId(Path.Combine(root,"other","python.exe")));
        return Task.CompletedTask;
    }
    private static async Task SageReady()
    {
        using var f=new SageFixture();var id=f.Profile.Id;var source=File.ReadAllText(f.Profile.PythonPath);
        var env=await f.Bootstrap.PrepareSageAsync(f.Profile,f.Root,new(),f.Log.Add);
        Test.Equal(id,f.Profile.Id);Test.Equal("sage",f.Profile.Launch.Attention);Test.True(!string.IsNullOrWhiteSpace(env["PYTHONPATH"]));
        var overlay=env["PYTHONPATH"]!;Test.True(File.Exists(Path.Combine(overlay,"sageattention","__init__.py")));
        using(var receipt=JsonDocument.Parse(File.ReadAllText(Path.Combine(Path.GetDirectoryName(overlay)!,"receipt.json"))))
            Test.Equal(id,receipt.RootElement.GetProperty("ProfileId").GetString());
        var command=EnvironmentBootstrapper.HealthCheckCommand(f.Profile,18777,env);
        Test.Equal(f.Profile.PythonPath,command.FileName);Test.Equal(f.Profile.ComfyPath,command.WorkingDirectory);
        Test.True(command.Arguments.Contains("--use-sage-attention")&&!command.Arguments.Contains("--cpu"));
        Test.Equal(overlay,command.Environment!["PYTHONPATH"]);Test.True(command.Environment.ContainsKey("PIP_CACHE_DIR"));
        var requests=f.Handler.Requests;var installs=f.Runner.Installs;f.Profile=f.NewProfile();
        var retry=await f.Bootstrap.PrepareSageAsync(f.Profile,f.Root,new(),f.Log.Add);
        Test.Equal(id,f.Profile.Id);Test.Equal(overlay,retry["PYTHONPATH"]);Test.Equal(requests,f.Handler.Requests);Test.Equal(installs,f.Runner.Installs);
        Test.Equal(source,File.ReadAllText(f.Profile.PythonPath));Test.Equal("sage",f.Profile.Launch.Attention);
    }
    private static async Task SageUnsupported()
    {
        foreach(var caps in new[]{Array.Empty<string>(),new[]{"7.0"},new[]{"99.0"}})
        {
            using var f=new SageFixture();f.Runner.Caps=caps;
            var env=await f.Bootstrap.PrepareSageAsync(f.Profile,f.Root,new(),f.Log.Add);
            Test.Equal("auto",f.Profile.Launch.Attention);Test.Equal(0,f.Runner.Installs);
            Test.True(f.Log.Any(x=>x.Contains("跳过并保留 auto")));
            Test.True(!env.TryGetValue("PYTHONPATH",out var path)||string.IsNullOrEmpty(path));
            Test.True(EnvironmentBootstrapper.HealthCheckCommand(f.Profile,18778,env).Arguments.Contains("--cpu"));
        }
    }
    private static async Task SageFailures()
    {
        using(var offline=new SageFixture())
        {
            offline.Handler.Offline=true;using var stop=new CancellationTokenSource();
            var pending=offline.Bootstrap.PrepareSageAsync(offline.Profile,offline.Root,new(),offline.Log.Add,stop.Token);
            await offline.Handler.FirstRequest.WaitAsync(TimeSpan.FromSeconds(10));
            stop.Cancel();
            await Test.ThrowsAsync<OperationCanceledException>(()=>pending);
            Test.Equal("auto",offline.Profile.Launch.Attention);Test.True(offline.Handler.Requests>0);
        }
        foreach(var failure in new[]{"gpu","detection","checksum","metadata"})
        {
            using var f=new SageFixture();f.Handler.Offline=failure=="network";f.Handler.Corrupt=failure=="checksum";
            f.Handler.UncertainMetadata=failure=="metadata";
            f.Runner.CandidateGpu=failure!="gpu";f.Runner.DetectionFails=failure=="detection";
            await Test.ThrowsAsync<InvalidOperationException>(()=>f.Bootstrap.PrepareSageAsync(f.Profile,f.Root,new(),f.Log.Add));
            Test.Equal("auto",f.Profile.Launch.Attention);Test.True(f.Log.Any(x=>x.Contains("初始化停止")));
            Test.True(!Directory.EnumerateFiles(f.Root,"current.json",SearchOption.AllDirectories).Any());
        }
    }
    private static async Task SageCancel()
    {
        using var f=new SageFixture();using var cancel=new CancellationTokenSource();f.Handler.CancelDownload=cancel;
        await Test.ThrowsAsync<OperationCanceledException>(()=>f.Bootstrap.PrepareSageAsync(f.Profile,f.Root,new(),f.Log.Add,cancel.Token));
        Test.Equal("auto",f.Profile.Launch.Attention);Test.Equal(0,f.Runner.Installs);
        Test.True(!Directory.EnumerateFiles(f.Root,"current.json",SearchOption.AllDirectories).Any());
    }
    private sealed class SageFixture:IDisposable
    {
        public string Root=Test.Fixture("bootstrap-sage");public EnvironmentProfile Profile;public SageRunner Runner;public SageHandler Handler=new();
        public HttpClient Http;public List<string> Log=[];
        public SageFixture()
        {
            File.WriteAllText(Path.Combine(Root,"python.exe"),"untouched interpreter");Profile=NewProfile();Runner=new(Profile.PythonPath);Http=new(Handler);
        }
        public EnvironmentProfile NewProfile()=>new(){Id=EnvironmentBootstrapper.FirstProfileId(Path.Combine(Root,"python.exe")),PythonPath=Path.Combine(Root,"python.exe"),RootPath=Root,ComfyPath=Root};
        public EnvironmentBootstrapper Bootstrap=>new(Runner,Http);
        public void Dispose()=>Http.Dispose();
    }
    private sealed class SageHandler:HttpMessageHandler
    {
        private readonly TaskCompletionSource<bool> firstRequest=new(TaskCreationOptions.RunContinuationsAsynchronously);
        public Task FirstRequest=>firstRequest.Task;
        public int Requests;public bool Offline,Corrupt,UncertainMetadata;public CancellationTokenSource? CancelDownload;
        private const string Sage="sageattention-2.2.0+cu130torch2.10.0andhigher.post6-cp310-abi3-win_amd64.whl",Triton="triton_windows-3.8.0.post29-cp313-cp313-win_amd64.whl",Tag="v2.2.0-windows.post6";
        private static byte[] Data(string name)=>Encoding.UTF8.GetBytes("bootstrap test wheel: "+name);
        private static string Hash(string name)=>Convert.ToHexString(SHA256.HashData(Data(name)));
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken ct)
        {
            ct.ThrowIfCancellationRequested();Requests++;firstRequest.TrySetResult(true);
            if(Offline)return Task.FromResult(new HttpResponseMessage(HttpStatusCode.ServiceUnavailable){Content=new StringContent("bootstrap network unavailable")});
            var u=request.RequestUri!;string text;
            if(u.Host=="raw.githubusercontent.com")text=UncertainMetadata?"| PyTorch | Triton |\n| --- | --- |\n| 2.10 | 3.6 |\n":"| PyTorch | Triton |\n| --- | --- |\n| 2.14 | 3.8 |\n";
            else if(u.Host=="api.github.com")text=JsonSerializer.Serialize(new{tag_name=Tag,draft=false,prerelease=false,assets=new[]{new{name=Sage,browser_download_url="https://github.com/woct0rdho/SageAttention/releases/download/"+Tag+"/"+Sage,digest="sha256:"+Hash(Sage)}}});
            else if(u.Host=="pypi.org"&&u.AbsolutePath.StartsWith("/pypi/torch/"))text="{\"info\":{\"version\":\"2.14.0\",\"requires_dist\":[]}}";
            else if(u.Host=="pypi.org")text=JsonSerializer.Serialize(new{releases=new Dictionary<string,object>{["3.8.0.post29"]=new[]{new{filename=Triton,packagetype="bdist_wheel",yanked=false,requires_python=">=3.10",url="https://files.pythonhosted.org/packages/test/"+Triton,digests=new{sha256=Hash(Triton)}}}}});
            else
            {
                CancelDownload?.Cancel();ct.ThrowIfCancellationRequested();var name=Uri.UnescapeDataString(u.Segments.Last());
                return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK){Content=new ByteArrayContent(Corrupt?[1,2,3]:Data(name))});
            }
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK){Content=new StringContent(text)});
        }
    }
    private sealed class SageRunner(string python):IProcessRunner
    {
        public string[] Caps=["12.0"];public bool CandidateGpu=true,DetectionFails;public int Installs;
        public Task<CommandResult> RunAsync(CommandSpec command,Action<string>? output=null,CancellationToken ct=default)
        {
            ct.ThrowIfCancellationRequested();Test.Equal(python,command.FileName);
            var script=command.Arguments.FirstOrDefault(x=>x.Contains("CJ_SAGE_"))??"";
            if(script.Contains("CJ_SAGE_DETECT:"))
            {
                if(DetectionFails)return Task.FromResult(new CommandResult(1,"","torch detection failed"));
                return Task.FromResult(new CommandResult(0,"CJ_SAGE_DETECT:"+JsonSerializer.Serialize(new{python_path=python,real_python_path=python,prefix=Path.GetDirectoryName(python),python_tag="cp313",platform="win-amd64",torch_version="2.14.0+cu130",cuda_runtime=Caps.Length>0?"13.0":"",caps=Caps}),""));
            }
            var args=command.Arguments.ToList();
            if(args.Contains("--target"))
            {
                Installs++;var target=args[args.IndexOf("--target")+1];Test.True(args.Contains("--no-deps")&&args.Contains("--no-index"));
                foreach(var module in new[]{"sageattention","triton"}){Directory.CreateDirectory(Path.Combine(target,module));File.WriteAllText(Path.Combine(target,module,"__init__.py"),"isolated fixture");}
                return Task.FromResult(new CommandResult(0,"installed",""));
            }
            if(script.Contains("CJ_SAGE_PROBE:"))
            {
                var overlay=args[args.IndexOf("-c")+2];var available=overlay.Length>0&&CandidateGpu;
                return Task.FromResult(new CommandResult(0,"CJ_SAGE_PROBE:"+JsonSerializer.Serialize(new{available,version=available?"2.2.0":"",triton_version=available?"3.8.0.post29":"",error=available?"":"fixture Sage GPU unavailable",gpu_tested=available,tested_devices=available?Caps.Length:0,max_error=0.01,torch_version="2.14.0+cu130",sage_path=Path.Combine(overlay,"sageattention","__init__.py"),triton_path=Path.Combine(overlay,"triton","__init__.py")}),""));
            }
            throw new Exception("Unexpected bootstrap Sage command");
        }
    }
    private sealed class PythonInstallerRunner(string directory):IProcessRunner
    {
        public bool RequireRepair;public bool CreateExecutable=true;public bool FailFirstVerification;public string PythonVersion="3.13.11";public int InstallerExitCode;public CommandSpec? InstallerCommand;public int Verifications;
        public Task<CommandResult> RunAsync(CommandSpec command,Action<string>? output=null,CancellationToken cancellationToken=default)
        {
            if(command.FileName=="installer.exe")
            {
                InstallerCommand=command;
                if(InstallerExitCode is 0 or 3010&&CreateExecutable&&(!RequireRepair||command.Arguments.Contains("/repair")))
                    File.WriteAllText(Path.Combine(directory,"python.exe"),"restored by installer");
                return Task.FromResult(new CommandResult(InstallerExitCode,"",""));
            }
            Test.Equal(Path.Combine(directory,"python.exe"),command.FileName);Verifications++;
            if(FailFirstVerification&&Verifications==1)return Task.FromResult(new CommandResult(-1073741515,"","missing python313.dll"));
            return Task.FromResult(new CommandResult(0,PythonVersion+"\n",""));
        }
    }
}
