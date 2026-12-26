using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class SageAttentionServiceTests
{
    public static IEnumerable<TestCase> Cases=>[
        new("sage service state string defaults are empty",Defaults),
        new("sage service checks actual versions and GPU math even when already installed",Installed),
        new("sage service reuses installed overlay without probing Python or downloading",Cached),
        new("sage service preserves import error and attempts overlay repair after GPU failure",Repair),
        new("sage service cancels without changing the source profile",Cancel),
        new("sage service rejects CPU environment without downloads",Cpu),
        new("sage service removes inherited pip and Python injection",Pollution),
        new("sage service rejects forged overlay outside its managed layout",Forged),
        new("sage service never trusts successful import without GPU proof",NoGpuProof),
        new("sage service downloads exact wheels installs no dependencies and atomically activates",Install),
        new("sage service failed or cancelled repair preserves previous overlay metadata",Preserve),
        new("sage service rejects changed fingerprint and repairs damaged metadata",Metadata),
        new("sage service validates wheel checksum before pip",Checksum),
        new("sage service leaves managed caches untouched in launch environment",ManagedCaches),
        new("sage service repairs importable but GPU broken Sage using a new overlay",GpuRepair),
        new("sage service rejects pointer traversal without probing outside overlay",Traversal),
        new("sage service rejects protected torch files without activating candidate",Protected),
        new("sage service refuses occupied managed cache before running Python",CacheBoundary),
        new("sage service logs nested network failure without expanding friendly state",NetworkDiagnostics),
        new("sage service launch clears safe path for sibling imports while probes stay isolated",LaunchSafePath)
    ];
    private static string Root()=>Path.GetFullPath(Path.Combine(AppContext.BaseDirectory,"..","..","..","..","sage-tests",Guid.NewGuid().ToString("N")));
    private sealed class Fixture
    {
        public string RootPath=Root();public EnvironmentProfile Profile;public FakeRunner Runner;public Handler Handler=new();public HttpClient Http;
        public Fixture(){Directory.CreateDirectory(RootPath);var python=Path.Combine(RootPath,"python.exe");File.WriteAllText(python,"unchanged interpreter");Profile=new(){PythonPath=python,ComfyPath=RootPath};Runner=new(python);Http=new(Handler);}
        public SageAttentionService Service=>new(Runner,RootPath,Http);
        public void Unchanged(){Test.Equal("unchanged interpreter",File.ReadAllText(Profile.PythonPath));Test.True(!Directory.Exists(Path.Combine(RootPath,"Lib","site-packages")));}
    }
    private sealed class Handler:HttpMessageHandler
    {
        public int Requests;public bool Online,Corrupt,SslFailure;public CancellationTokenSource? CancelDownload;
        public const string Sage="sageattention-2.2.0+cu130torch2.10.0andhigher.post6-cp310-abi3-win_amd64.whl",Triton="triton_windows-3.4.0-cp313-cp313-win_amd64.whl",Tag="v2.2.0-windows.post6";
        private static byte[] Data(string name)=>Encoding.UTF8.GetBytes("verified fixture wheel: "+name);
        private static string Hash(string name)=>Convert.ToHexString(SHA256.HashData(Data(name))).ToLowerInvariant();
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken ct)
        {
            ct.ThrowIfCancellationRequested();Requests++;
            if(SslFailure)throw new HttpRequestException("SSL connection failed",new System.Security.Authentication.AuthenticationException("fixture inner TLS handshake failure"));
            if(!Online)return Task.FromResult(new HttpResponseMessage(HttpStatusCode.ServiceUnavailable){Content=new StringContent("offline fixture")});
            var u=request.RequestUri!;string text;
            if(u.Host=="raw.githubusercontent.com")text="| PyTorch | Triton |\n| --- | --- |\n| 2.11 | 3.4 |\n";
            else if(u.Host=="api.github.com")text=JsonSerializer.Serialize(new{tag_name=Tag,draft=false,prerelease=false,assets=new[]{new{name=Sage,browser_download_url="https://github.com/woct0rdho/SageAttention/releases/download/"+Tag+"/"+Sage,digest="sha256:"+Hash(Sage)}}});
            else if(u.Host=="pypi.org")text=JsonSerializer.Serialize(new{releases=new Dictionary<string,object>{["3.4.0"]=new[]{new{filename=Triton,packagetype="bdist_wheel",yanked=false,requires_python=">=3.10",url="https://files.pythonhosted.org/packages/test/"+Triton,digests=new{sha256=Hash(Triton)}}}}});
            else
            {
                CancelDownload?.Cancel();ct.ThrowIfCancellationRequested();var name=Uri.UnescapeDataString(u.Segments.Last());
                return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK){Content=new ByteArrayContent(Corrupt?[1,2,3]:Data(name))});
            }
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK){Content=new StringContent(text)});
        }
    }
    private sealed class FakeRunner(string python):IProcessRunner
    {
        public List<CommandSpec> Commands=[];public bool Imported=true,Gpu=true,HasGpu=true,Proof=true,CandidateGpu=true,PipFails,ProtectedFile;public string TorchVersion="2.11.0+cu130";public CancellationTokenSource? CancelOnProbe;
        public Task<CommandResult> RunAsync(CommandSpec command,Action<string>? output=null,CancellationToken ct=default)
        {
            ct.ThrowIfCancellationRequested();Commands.Add(command);var script=command.Arguments.FirstOrDefault(x=>x.Contains("CJ_SAGE_"))??"";
            if(script.Contains("CJ_SAGE_DETECT:"))return Task.FromResult(new CommandResult(0,"CJ_SAGE_DETECT:"+JsonSerializer.Serialize(new
                {python_path=python,real_python_path=python,prefix=Path.GetDirectoryName(python),python_tag="cp313",platform="win-amd64",torch_version=TorchVersion,cuda_runtime=HasGpu?"13.0":"",caps=HasGpu?new[]{"8.9","8.9"}:Array.Empty<string>()}),""));
            if(command.Arguments.Contains("--target"))
            {
                if(PipFails)return Task.FromResult(new CommandResult(1,"","pip fixture failed"));
                var args=command.Arguments.ToList();var target=args[args.IndexOf("--target")+1];
                foreach(var module in new[]{"sageattention","triton"}){Directory.CreateDirectory(Path.Combine(target,module));File.WriteAllText(Path.Combine(target,module,"__init__.py"),"fixture source");}
                if(ProtectedFile){Directory.CreateDirectory(Path.Combine(target,"torch"));File.WriteAllText(Path.Combine(target,"torch","__init__.py"),"must not activate");}
                return Task.FromResult(new CommandResult(0,"installed fixture",""));
            }
            if(script.Contains("CJ_SAGE_PROBE:"))
            {
                if(CancelOnProbe!=null){CancelOnProbe.Cancel();ct.ThrowIfCancellationRequested();}
                var overlay=command.Arguments[command.Arguments.ToList().IndexOf("-c")+2];
                var imported=overlay!=""||Imported;var gpu=overlay!=""?CandidateGpu:Gpu;
                return Task.FromResult(new CommandResult(0,"CJ_SAGE_PROBE:"+JsonSerializer.Serialize(new
                {available=imported&&gpu,version=imported?"2.2.0":"",triton_version=imported?"3.4.0":"",error=!imported?"ModuleNotFoundError: sageattention":!gpu?"no kernel image is available":"",gpu_tested=Proof&&gpu,tested_devices=Proof&&gpu?2:0,
                 max_error=0.01,torch_version=TorchVersion,sage_path=overlay==""?Path.Combine(Path.GetDirectoryName(python)!,"sageattention","__init__.py"):Path.Combine(overlay,"sageattention","__init__.py"),
                 triton_path=overlay==""?Path.Combine(Path.GetDirectoryName(python)!,"triton","__init__.py"):Path.Combine(overlay,"triton","__init__.py")}),""));
            }
            throw new Exception("Unexpected command: "+string.Join(" ",command.Arguments));
        }
    }
    private static Task Defaults(){var state=new SageAttentionState();Test.Equal("",state.ProfileId);Test.Equal("",state.PythonPath);Test.Equal("",state.Version);Test.Equal("",state.TritonVersion);Test.Equal("",state.Error);Test.Equal("",state.Message);return Task.CompletedTask;}
    private static async Task Installed()
    {
        var f=new Fixture();var a=await f.Service.CheckAsync(f.Profile);var b=await f.Service.EnsureAsync(f.Profile,new());
        Test.True(a.Available&&b.Available);Test.Equal("2.2.0",b.Version);Test.Equal("3.4.0",b.TritonVersion);Test.Equal(0,f.Handler.Requests);
        Test.Equal(2,f.Runner.Commands.Count(c=>c.Arguments.Any(x=>x.Contains("CJ_SAGE_PROBE:"))));
        var probe=f.Runner.Commands.First(c=>c.Arguments.Any(x=>x.Contains("CJ_SAGE_PROBE:")));var script=string.Join("\n",probe.Arguments);
        Test.True(script.Contains("sageattn(")&&script.Contains("tensor_layout=\"HND\"")&&script.Contains("scaled_dot_product_attention")&&script.Contains("isfinite")&&script.Contains("device_count()"));
        Test.True(script.IndexOf("md.version('sageattention')",StringComparison.Ordinal)<script.IndexOf("import sageattention, triton",StringComparison.Ordinal));
        Test.True(f.Runner.Commands.All(c=>c.Arguments.Contains("-I")&&c.Arguments.Contains("-B")));f.Unchanged();
    }
    private static async Task Cached()
    {
        var f=new Fixture();var installed=await InstalledOverlay(f);var commands=f.Runner.Commands.Count;var requests=f.Handler.Requests;
        var cached=f.Service.GetCached(f.Profile);
        Test.True(cached is{Available:true},cached?.Error??"no cached state");
        Test.Equal(installed.OverlayPath,cached!.OverlayPath);
        Test.Equal(commands,f.Runner.Commands.Count);
        Test.Equal(requests,f.Handler.Requests);
        Test.Equal(installed.OverlayPath,SageAttentionService.EnvironmentFor(cached)["PYTHONPATH"]);
        var empty=new Fixture();
        Test.True(empty.Service.GetCached(empty.Profile)==null);
        Test.Equal(0,empty.Runner.Commands.Count);
        Test.Equal(0,empty.Handler.Requests);
    }
    private static async Task Repair()
    {
        var f=new Fixture();f.Runner.Gpu=false;f.Runner.CandidateGpu=false;f.Handler.Online=true;var state=await f.Service.EnsureAsync(f.Profile,new());Test.True(!state.Available);Test.True(f.Handler.Requests>0);Test.True(state.Error.Contains("no kernel image"));f.Unchanged();
        f=new();f.Runner.Imported=false;state=await f.Service.CheckAsync(f.Profile);Test.True(!state.Available&&state.Error.Contains("ModuleNotFoundError"));
    }
    private static async Task Cancel()
    {
        var f=new Fixture();using var cts=new CancellationTokenSource();f.Runner.CancelOnProbe=cts;
        await Test.ThrowsAsync<OperationCanceledException>(()=>f.Service.EnsureAsync(f.Profile,new(),ct:cts.Token));Test.Equal(0,f.Handler.Requests);f.Unchanged();
    }
    private static async Task Cpu(){var f=new Fixture();f.Runner.HasGpu=false;var state=await f.Service.EnsureAsync(f.Profile,new());Test.True(!state.Available&&state.Error.Length>0);Test.Equal(0,f.Handler.Requests);f.Unchanged();}
    private static async Task Pollution()
    {
        var keys=new[]{"PIP_TARGET","PIP_PREFIX","PIP_INDEX_URL","PYTHONPATH","PYTHONHOME"};var old=keys.ToDictionary(x=>x,Environment.GetEnvironmentVariable);
        try
        {
            foreach(var key in keys)Environment.SetEnvironmentVariable(key,"poison");var f=new Fixture();await f.Service.CheckAsync(f.Profile);
            Test.True(f.Runner.Commands.All(c=>keys.All(k=>c.Environment!.ContainsKey(k)&&c.Environment[k]==null)));
            var child=SageAttentionService.EnvironmentFor(new(){Available=true});Test.True(keys.All(k=>child.ContainsKey(k)&&child[k]==null));f.Unchanged();
        }
        finally{foreach(var (key,value) in old)Environment.SetEnvironmentVariable(key,value);}
    }
    private static Task Forged()
    {
        var path=Root();Directory.CreateDirectory(path);
        try{SageAttentionService.EnvironmentFor(new(){Available=true,OverlayPath=path});throw new Exception("Forged overlay accepted");}catch(InvalidDataException){}
        try{SageAttentionService.EnvironmentFor(new(){Available=false,OverlayPath=path});throw new Exception("Unavailable state accepted");}catch(InvalidOperationException){}return Task.CompletedTask;
    }
    private static async Task NoGpuProof(){var f=new Fixture();f.Runner.Proof=false;var state=await f.Service.CheckAsync(f.Profile);Test.True(!state.Available&&state.Error.Length>0);}
    private static async Task<SageAttentionState> InstalledOverlay(Fixture f)
    {f.Handler.Online=true;f.Runner.Imported=false;var state=await f.Service.EnsureAsync(f.Profile,new());Test.True(state.Available,state.Error);Test.True(state.OverlayPath!=null);return state;}
    private static string Pointer(SageAttentionState state)=>Path.Combine(Directory.GetParent(Directory.GetParent(state.OverlayPath!)!.FullName)!.FullName,"current.json");
    private static async Task Install()
    {
        var f=new Fixture();var state=await InstalledOverlay(f);var pointer=Pointer(state);Test.True(File.Exists(pointer));f.Unchanged();
        var pip=f.Runner.Commands.Single(c=>c.Arguments.Contains("--target"));Test.True(pip.Arguments.Contains("--no-deps")&&pip.Arguments.Contains("--no-index")&&pip.Arguments.Count(x=>x.EndsWith(".whl"))==2);
        Test.True(!f.Runner.Commands.Any(c=>c.Arguments.Contains("check")));var after=await f.Service.CheckAsync(f.Profile);Test.True(after.Available);Test.Equal(state.OverlayPath,after.OverlayPath);
        Test.Equal(state.OverlayPath,SageAttentionService.EnvironmentFor(after)["PYTHONPATH"]);
        var targetCommands=f.Runner.Commands.Count(c=>c.Arguments.Contains("--target"));await f.Service.EnsureAsync(f.Profile,new());Test.Equal(targetCommands,f.Runner.Commands.Count(c=>c.Arguments.Contains("--target")));
    }
    private static async Task Preserve()
    {
        var f=new Fixture();var old=await InstalledOverlay(f);var pointer=Pointer(old);var before=File.ReadAllBytes(pointer);f.Runner.TorchVersion="2.11.1+cu130";f.Runner.PipFails=true;
        var failed=await f.Service.EnsureAsync(f.Profile,new());Test.True(!failed.Available&&failed.Error.Contains("pip fixture failed"));Test.True(before.SequenceEqual(File.ReadAllBytes(pointer)));f.Unchanged();
        f.Runner.PipFails=false;using var cts=new CancellationTokenSource();f.Handler.CancelDownload=cts;
        await Test.ThrowsAsync<OperationCanceledException>(()=>f.Service.EnsureAsync(f.Profile,new(),ct:cts.Token));Test.True(before.SequenceEqual(File.ReadAllBytes(pointer)));Test.True(Directory.Exists(old.OverlayPath));
    }
    private static async Task Metadata()
    {
        var f=new Fixture();var old=await InstalledOverlay(f);var pointer=Pointer(old);f.Runner.TorchVersion="2.11.1+cu130";
        var changed=await f.Service.CheckAsync(f.Profile);Test.True(!changed.Available&&changed.OverlayPath==null&&changed.Error.Contains("指纹"));
        await File.WriteAllTextAsync(pointer,"{ broken JSON");var repaired=await f.Service.EnsureAsync(f.Profile,new());Test.True(repaired.Available&&repaired.OverlayPath!=old.OverlayPath,repaired.Error);
        File.AppendAllText(Path.Combine(repaired.OverlayPath!,"sageattention","__init__.py"),"tampered");var tampered=await f.Service.CheckAsync(f.Profile);Test.True(!tampered.Available&&tampered.OverlayPath==null);
    }
    private static async Task Checksum(){var f=new Fixture();f.Handler.Online=true;f.Handler.Corrupt=true;f.Runner.Imported=false;var state=await f.Service.EnsureAsync(f.Profile,new());Test.True(!state.Available&&state.Error.Contains("SHA-256"));Test.True(!f.Runner.Commands.Any(c=>c.Arguments.Contains("--target")));}
    private static Task ManagedCaches()
    {
        var before=Environment.GetEnvironmentVariable("PIP_CACHE_DIR");try{Environment.SetEnvironmentVariable("PIP_CACHE_DIR","foreign cache");var env=SageAttentionService.EnvironmentFor(new(){Available=true});Test.True(!env.ContainsKey("PIP_CACHE_DIR"));Test.True(!env.ContainsKey("TRITON_CACHE_DIR")&&!env.ContainsKey("TORCH_HOME"));}finally{Environment.SetEnvironmentVariable("PIP_CACHE_DIR",before);}return Task.CompletedTask;
    }
    private static async Task GpuRepair(){var f=new Fixture();f.Runner.Gpu=false;f.Handler.Online=true;var state=await f.Service.EnsureAsync(f.Profile,new());Test.True(state.Available,state.Error);Test.True(state.OverlayPath!=null);f.Unchanged();}
    private static async Task Traversal()
    {
        var f=new Fixture();var old=await InstalledOverlay(f);var pointer=Pointer(old);
        var data=System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(pointer))!;data["Directory"]="../../outside";File.WriteAllText(pointer,data.ToJsonString());
        f.Runner.Commands.Clear();var state=await f.Service.CheckAsync(f.Profile);Test.True(!state.Available&&state.OverlayPath==null);
        foreach(var c in f.Runner.Commands.Where(c=>c.Arguments.Any(x=>x.Contains("CJ_SAGE_PROBE:"))))Test.Equal("",c.Arguments[c.Arguments.ToList().IndexOf("-c")+2]);f.Unchanged();
    }
    private static async Task Protected()
    {
        var f=new Fixture();f.Runner.Imported=false;f.Runner.ProtectedFile=true;f.Handler.Online=true;var state=await f.Service.EnsureAsync(f.Profile,new());
        Test.True(!state.Available&&state.Error.Contains("受保护"));Test.True(!Directory.EnumerateFiles(f.RootPath,"current.json",SearchOption.AllDirectories).Any());f.Unchanged();
    }
    private static async Task CacheBoundary()
    {
        var f=new Fixture();var cache=Path.Combine(f.RootPath,"tools","cache");Directory.CreateDirectory(cache);
        var triton=Path.Combine(cache,"triton");File.WriteAllText(triton,"preserve existing file");
        var state=await f.Service.EnsureAsync(f.Profile,new());Test.True(!state.Available&&state.Error.Length>0);
        Test.Equal(0,f.Runner.Commands.Count);Test.Equal(0,f.Handler.Requests);Test.Equal("preserve existing file",File.ReadAllText(triton));f.Unchanged();
    }
    private static async Task NetworkDiagnostics()
    {
        var f=new Fixture();f.Runner.Imported=false;f.Handler.SslFailure=true;var logs=new List<string>();
        var state=await f.Service.EnsureAsync(f.Profile,new(),logs.Add);Test.True(!state.Available&&state.Error.Contains("SSL connection failed"));
        Test.True(logs.Any(x=>x.Contains("fixture inner TLS handshake failure")));Test.True(!state.Error.Contains("fixture inner TLS handshake failure"));f.Unchanged();
    }
    private static async Task LaunchSafePath()
    {
        var keys=new[]{"PYTHONSAFEPATH","PYTHONPATH","PYTHONHOME"};var before=keys.ToDictionary(x=>x,Environment.GetEnvironmentVariable);
        try
        {
            Environment.SetEnvironmentVariable("PYTHONSAFEPATH","1");Environment.SetEnvironmentVariable("PYTHONPATH","foreign Python modules");Environment.SetEnvironmentVariable("PYTHONHOME","foreign interpreter");
            var f=new Fixture();var installed=await f.Service.CheckAsync(f.Profile);Test.True(installed.Available);
            var overlay=await InstalledOverlay(f);
            foreach(var state in new[]{installed,overlay})
            {
                var child=SageAttentionService.EnvironmentFor(state);
                Test.True(child.ContainsKey("PYTHONSAFEPATH")&&child["PYTHONSAFEPATH"]==null,"Launch must clear inherited safe path so ComfyUI can import sibling modules");
                Test.Equal(state.OverlayPath,child["PYTHONPATH"]);Test.Equal<string?>(null,child["PYTHONHOME"]);Test.Equal("1",child["PYTHONNOUSERSITE"]);
                Test.True(!child.ContainsKey("PIP_CACHE_DIR")&&!child.ContainsKey("TRITON_CACHE_DIR"));
            }
            var probes=f.Runner.Commands.Where(c=>c.Arguments.Any(x=>x.Contains("CJ_SAGE_"))).ToArray();Test.True(probes.Length>0);
            Test.True(probes.All(c=>c.Arguments.Contains("-I")&&c.Environment!["PYTHONSAFEPATH"]=="1"&&c.Environment["PYTHONHOME"]==null&&c.Environment["PYTHONPATH"]==null));
            Test.Equal("1",Environment.GetEnvironmentVariable("PYTHONSAFEPATH"));Test.Equal("foreign Python modules",Environment.GetEnvironmentVariable("PYTHONPATH"));f.Unchanged();
        }
        finally{foreach(var (key,value) in before)Environment.SetEnvironmentVariable(key,value);}
    }
}
