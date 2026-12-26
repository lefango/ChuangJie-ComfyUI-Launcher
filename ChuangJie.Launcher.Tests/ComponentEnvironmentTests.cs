using System.IO.Compression;
using System.Net;
using System.Security.Cryptography;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class ComponentEnvironmentTests
{
    public static IEnumerable<TestCase> Cases => [
        new("component transaction preserves source and migrates exact editable and URL dependencies", Migration),
        new("component transaction pip check failure never activates candidate", CheckFailure),
        new("component transaction cancellation preserves source", Cancellation),
        new("component transaction rejects protected packages and argument injection", Protected),
        new("component transaction restores CUDA wheels from official extra index", CudaRestore),
        new("component transaction preserves CPU launch policy while validating CUDA activation", CpuPolicy),
        new("component transaction validates torch combination and imports runtime", Torch),
        new("component transaction requires download digest before network", DigestRequired),
        new("component transaction rejects ZIP traversal and symbolic links", UnsafeZip),
        new("component transaction installs verifies and reuses private Git receipt", Git),
        new("component transaction rejects bad SHA512 and empty executable", BadDownload),
        new("component transaction uses Nuget Python and never renames venv", Python),
        new("component transaction fails if exact migration loses a dependency", LostDependency),
        new("component transaction requirements constrain all three torch packages", Requirements),
        new("component transaction requirements reject missing torch or foreign path", RequirementsProtection),
        new("component transaction protects existing torch against transitive package replacement", TorchReplacement),
        new("component transaction isolates inherited pip and Python settings", Pollution),
        new("component transaction accepts Nuget base64 SHA512 and verifies content", Base64Digest),
        new("component transaction rejects CUDA activation without real tensor execution", CudaRuntimeFailure),
        new("component transaction reads Chinese base interpreter using ASCII JSON", UnicodeBase),
        new("component transaction private Git PATH is isolated per concurrent preparation", PrivateGit),
        new("component transaction escapes frozen direct URL spaces without dropping provenance", DirectUrlSpaces),
        new("kernel dependency repair layers a venv over existing packages and pins torch", KernelOverlay),
        new("kernel dependency repair reuses source-only torch across two real offline venvs", RealKernelOverlay),
        new("component transaction real isolated venv install update uninstall and failed install", RealVenv),
        new("component transaction real Chinese interpreter path survives venv recreation", RealUnicodeVenv),
        new("component transaction real local VCS migration uses configured Git without inherited Git PATH", RealVcs)
    ];

    private static Task<EnvironmentProfile> Prepare(IProcessRunner runner,string root,EnvironmentProfile source,string component,
        ComponentOption? option=null,string? package=null,string? action=null,HttpClient? http=null,CancellationToken ct=default)
    {
        var type=typeof(EnvironmentProfile).Assembly.GetType("ChuangJie.Launcher.Core.ComponentEnvironmentService");
        Test.True(type!=null,"ComponentEnvironmentService has not been implemented");
        var service=Activator.CreateInstance(type!,runner,root,http)!;
        return (Task<EnvironmentProfile>)type!.GetMethod("PrepareAsync")!.Invoke(service,
            [source,component,option,new NetworkSettings(),package,action,null,null,ct])!;
    }
    private sealed class Fixture
    {
        public string Root=Path.GetFullPath(Path.Combine(AppContext.BaseDirectory,"..","..","..","..",".runtime","component-transactions",Guid.NewGuid().ToString("N")));
        public EnvironmentProfile Source;
        public MockRunner Runner;
        public Fixture(bool shortPath=false)
        {
            if(shortPath)Root=Path.GetFullPath(Path.Combine(AppContext.BaseDirectory,"..","..","..","..","cv",Guid.NewGuid().ToString("N")[..8]));
            Directory.CreateDirectory(Root);
            var python=Path.Combine(Root,"original","python.exe");Directory.CreateDirectory(Path.GetDirectoryName(python)!);File.WriteAllText(python,"original");
            Source=new(){PythonPath=python,GitPath="git",ComfyPath=Root,RootPath=Root};Runner=new(python);
        }
        public void Unchanged(){Test.Equal(Path.Combine(Root,"original","python.exe"),Source.PythonPath);Test.Equal("original",File.ReadAllText(Source.PythonPath));Test.Equal("git",Source.GitPath);}
    }
    private sealed class MockRunner(string source):IProcessRunner
    {
        public List<CommandSpec> Commands=[];
        public string Freeze="pip==25.0\nwidget==1.2\ncustom @ https://example.org/custom.whl\n-e C:/local/editable\n";
        public bool FailCheck,CancelCheck,LoseDependency,ReplaceTorch,FailCuda;
        private int freezeCount;
        public Task<CommandResult> RunAsync(CommandSpec c,Action<string>? onOutput=null,CancellationToken cancellationToken=default)
        {
            cancellationToken.ThrowIfCancellationRequested();lock(Commands)Commands.Add(c);
            var a=c.Arguments;
            if(a.Contains("venv")){var target=a.Last();Directory.CreateDirectory(Path.Combine(target,"Scripts"));File.WriteAllText(Path.Combine(target,"Scripts","python.exe"),"candidate");}
            if(a.Contains("check")&&CancelCheck)throw new OperationCanceledException(cancellationToken);
            if(a.Contains("check")&&FailCheck)return Task.FromResult(new CommandResult(1,"","dependency conflict"));
            if(FailCuda&&a.Any(x=>x.Contains("device='cuda'")))return Task.FromResult(new CommandResult(1,"","CUDA unavailable or unsupported GPU architecture"));
            if(a.Contains("freeze"))freezeCount++;
            var output=a.Contains("--version")?"git version 2.50.0.windows.1":a.Contains("freeze")?(LoseDependency&&c.FileName!=source?"pip==25.0\n":ReplaceTorch&&freezeCount>=3?Freeze.Replace("torch==2.6.0","torch==2.7.0"):Freeze):
                a.Any(x=>x.Contains("inspect(root)",StringComparison.Ordinal))?"[]":
                a.Any(x=>x.Contains("sys._base_executable"))?(a.Any(x=>x.Contains("ensure_ascii=True"))?JsonSerializer.Serialize(source):"corrupt-\uFFFD-path"):a.Any(x=>x.Contains("platform.python_version"))?"3.13.5":"";
            return Task.FromResult(new CommandResult(0,output,""));
        }
    }
    private static async Task Migration()
    {
        var f=new Fixture();var result=await Prepare(f.Runner,f.Root,f.Source,"package",package:"sample==2.0",action:"install");f.Unchanged();
        Test.True(result.PythonPath!=f.Source.PythonPath&&File.Exists(result.PythonPath));Test.Equal(f.Source.Id,result.Id);
        Test.True(!ReferenceEquals(f.Source.Launch,result.Launch));
        var restore=f.Runner.Commands.Single(c=>c.Arguments.Contains("-r"));
        var file=restore.Arguments[restore.Arguments.ToList().IndexOf("-r")+1];Test.Equal(f.Runner.Freeze,await File.ReadAllTextAsync(file));
        Test.True(f.Runner.Commands.Where(c=>c.Arguments.Contains("install")||c.Arguments.Contains("check")).All(c=>c.FileName!=f.Source.PythonPath));
        Test.True(f.Runner.Commands.All(c=>c.Environment?.GetValueOrDefault("PYTHONNOUSERSITE")=="1"));
        Test.Equal("NUL",restore.Environment!["PIP_CONFIG_FILE"]);
        Test.True(f.Runner.Commands.Any(c=>c.Arguments.Contains("check")));
    }
    private static async Task CheckFailure(){var f=new Fixture();f.Runner.FailCheck=true;await Test.ThrowsAsync<InvalidOperationException>(()=>Prepare(f.Runner,f.Root,f.Source,"package",package:"sample",action:"update"));f.Unchanged();}
    private static async Task Cancellation(){var f=new Fixture();f.Runner.CancelCheck=true;await Test.ThrowsAsync<OperationCanceledException>(()=>Prepare(f.Runner,f.Root,f.Source,"package",package:"sample",action:"install"));f.Unchanged();using var cts=new CancellationTokenSource();cts.Cancel();await Test.ThrowsAsync<OperationCanceledException>(()=>Prepare(f.Runner,f.Root,f.Source,"git",ct:cts.Token));}
    private static async Task Protected()
    {
        foreach(var input in new[]{"torch","TorchVision==1.0","torchaudio","pip","setuptools","wheel","--target=x","x --user","https://example.org/x.whl","x.whl","x>=1","x\n--user"})
        {var f=new Fixture();await Test.ThrowsAsync<ArgumentException>(()=>Prepare(f.Runner,f.Root,f.Source,"package",package:input,action:"install"));Test.Equal(0,f.Runner.Commands.Count);f.Unchanged();}
    }
    private static async Task CudaRestore()
    {
        var f=new Fixture();f.Runner.Freeze="torch==2.6.0+cu124\ntorchvision==0.21.0+cu124\ntorchaudio==2.6.0+cu124\n";
        await Prepare(f.Runner,f.Root,f.Source,"package",package:"sample",action:"install");
        var restore=f.Runner.Commands.Single(c=>c.Arguments.Contains("-r"));Test.True(restore.Arguments.Contains("https://download.pytorch.org/whl/cu124"));
        Test.True(f.Runner.Commands.Any(c=>c.Arguments.Any(x=>x.Contains("import torch"))));
    }
    private static ComponentOption TorchOption=>new("torch-test","2.6.0","test","official")
        {Packages=["torch==2.6.0","torchvision==0.21.0","torchaudio==2.6.0"],IndexUrl="https://download.pytorch.org/whl/cpu",Cuda="cpu"};
    private static async Task CpuPolicy()
    {
        var f=new Fixture();f.Source.Launch.Device="cpu";f.Runner.Freeze=ThreePins;
        await Prepare(f.Runner,f.Root,f.Source,"package",package:"sample",action:"install");
        Test.True(f.Runner.Commands.Any(c=>c.Arguments.Any(x=>x.Contains("import torch"))&&c.Arguments.Contains("cpu")));
        f.Runner.Commands.Clear();await Prepare(f.Runner,f.Root,f.Source,"torch",TorchOption);
        Test.True(f.Runner.Commands.Any(c=>c.Arguments.Any(x=>x.Contains("import torch"))&&c.Arguments.Contains("auto")));
        f.Unchanged();
    }
    private static async Task Torch()
    {
        foreach(var option in new[]{TorchOption with{Packages=["torch==2.6.0"]},TorchOption with{IndexUrl="https://evil.example/whl/cpu"},TorchOption with{Packages=["torch","torchvision==0.21.0","torchaudio==2.6.0"]}})
        {var bad=new Fixture();await Test.ThrowsAsync<ArgumentException>(()=>Prepare(bad.Runner,bad.Root,bad.Source,"torch",option));Test.Equal(0,bad.Runner.Commands.Count);}
        var f=new Fixture();await Prepare(f.Runner,f.Root,f.Source,"torch",TorchOption);f.Unchanged();
        var install=f.Runner.Commands.Single(c=>TorchOption.Packages.All(c.Arguments.Contains));Test.True(install.Arguments.Contains(TorchOption.IndexUrl!));
        Test.True(f.Runner.Commands.Any(c=>c.Arguments.Any(x=>x.Contains("import torch"))));
    }
    private sealed class Handler(byte[] content):HttpMessageHandler
    {
        public int Requests;
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken ct)
        {Requests++;return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK){Content=new ByteArrayContent(content)});}
    }
    private static byte[] Zip(string path,string content="executable",bool symlink=false)
    {
        using var stream=new MemoryStream();using(var zip=new ZipArchive(stream,ZipArchiveMode.Create,true))
        {var e=zip.CreateEntry(path);if(symlink)e.ExternalAttributes=unchecked((int)0xA1FF0000);using var w=new StreamWriter(e.Open());w.Write(content);}return stream.ToArray();
    }
    private static ComponentOption Download(byte[] zip,string component="git")=>new("test","2.50.0.windows.1","test","official")
        {DownloadUrl="https://example.org/"+component+".zip",Sha256=Convert.ToHexString(SHA256.HashData(zip))};
    private static async Task DigestRequired(){var f=new Fixture();var h=new Handler([]);using var http=new HttpClient(h);await Test.ThrowsAsync<ArgumentException>(()=>Prepare(f.Runner,f.Root,f.Source,"git",new("x","1",""," "){DownloadUrl="https://example.org/a.zip"},http:http));Test.Equal(0,h.Requests);}
    private static async Task UnsafeZip()
    {
        foreach(var bytes in new[]{Zip("../escaped.exe"),Zip("cmd/git.exe","target",true),Zip("C:/escaped.exe"),Zip("cmd/git.exe:stream")})
        {var f=new Fixture();using var http=new HttpClient(new Handler(bytes));await Test.ThrowsAsync<InvalidDataException>(()=>Prepare(f.Runner,f.Root,f.Source,"git",Download(bytes),http:http));f.Unchanged();Test.Equal(0,f.Runner.Commands.Count);}
    }
    private static async Task Git()
    {
        var f=new Fixture();var bytes=Zip("cmd/git.exe");var h=new Handler(bytes);using var http=new HttpClient(h);
        var option=Download(bytes) with{Sha256=null,Sha512=Convert.ToHexString(SHA512.HashData(bytes))};
        var a=await Prepare(f.Runner,f.Root,f.Source,"git",option,http:http);var b=await Prepare(f.Runner,f.Root,f.Source,"git",option,http:http);
        Test.Equal(a.GitPath,b.GitPath);Test.Equal(1,h.Requests);Test.True(File.Exists(a.GitPath));f.Unchanged();
        File.WriteAllText(a.GitPath,"tampered");var c=await Prepare(f.Runner,f.Root,f.Source,"git",option,http:http);Test.True(c.GitPath!=a.GitPath);Test.Equal(2,h.Requests);
    }
    private static async Task BadDownload()
    {
        var bytes=Zip("cmd/git.exe");var f=new Fixture();using var http=new HttpClient(new Handler(bytes));
        await Test.ThrowsAsync<InvalidDataException>(()=>Prepare(f.Runner,f.Root,f.Source,"git",Download(bytes) with{Sha512=new string('0',128)},http:http));Test.Equal(0,f.Runner.Commands.Count);
        var empty=Zip("cmd/git.exe","");using var emptyHttp=new HttpClient(new Handler(empty));await Test.ThrowsAsync<InvalidDataException>(()=>Prepare(f.Runner,f.Root,f.Source,"git",Download(empty),http:emptyHttp));
    }
    private static async Task Python()
    {
        var f=new Fixture();byte[] bytes;using(var stream=new MemoryStream())
        {using(var zip=new ZipArchive(stream,ZipArchiveMode.Create,true)){using(var w=new StreamWriter(zip.CreateEntry("tools/python.exe").Open()))w.Write("python");using(var w=new StreamWriter(zip.CreateEntry("tools/Lib/venv/__init__.py").Open()))w.Write("venv");}bytes=stream.ToArray();}
        using var http=new HttpClient(new Handler(bytes));var result=await Prepare(f.Runner,f.Root,f.Source,"python",Download(bytes,"python") with{Version="3.13.5"},http:http);
        var venv=f.Runner.Commands.Single(c=>c.Arguments.Contains("venv"));Test.True(venv.FileName.EndsWith(Path.Combine("tools","python.exe")));Test.Equal(Path.GetDirectoryName(Path.GetDirectoryName(result.PythonPath)),venv.Arguments.Last());f.Unchanged();
    }
    private static async Task LostDependency(){var f=new Fixture();f.Runner.LoseDependency=true;await Test.ThrowsAsync<InvalidDataException>(()=>Prepare(f.Runner,f.Root,f.Source,"package",package:"sample",action:"install"));f.Unchanged();}
    private const string ThreePins="torch==2.6.0+cu124\ntorchvision==0.21.0+cu124\ntorchaudio==2.6.0+cu124\n";
    private static async Task Requirements()
    {
        var f=new Fixture();f.Runner.Freeze=ThreePins;var path=Path.Combine(f.Root,"requirements.txt");await File.WriteAllTextAsync(path,"torch\nsample\n");
        await Prepare(f.Runner,f.Root,f.Source,"packages",package:path,action:"requirements");f.Unchanged();
        var install=f.Runner.Commands.Single(c=>c.Arguments.Contains(path));var args=install.Arguments.ToList();
        Test.True(args.Contains("-c"));var constraints=await File.ReadAllLinesAsync(args[args.IndexOf("-c")+1]);
        Test.True(constraints.ToHashSet().SetEquals(ThreePins.Split('\n',StringSplitOptions.RemoveEmptyEntries)));
        Test.True(args.Contains("https://download.pytorch.org/whl/cu124"));Test.Equal("torch\nsample\n",await File.ReadAllTextAsync(path));
    }
    private static async Task RequirementsProtection()
    {
        var f=new Fixture();var path=Path.Combine(f.Root,"requirements.txt");await File.WriteAllTextAsync(path,"sample\n");
        await Test.ThrowsAsync<InvalidDataException>(()=>Prepare(f.Runner,f.Root,f.Source,"packages",package:path,action:"requirements"));f.Unchanged();
        Test.True(!f.Runner.Commands.Any(c=>c.Arguments.Contains("venv")));
        var other=Path.Combine(f.Root,"other.txt");await File.WriteAllTextAsync(other,"sample\n");
        await Test.ThrowsAsync<ArgumentException>(()=>Prepare(f.Runner,f.Root,f.Source,"packages",package:other,action:"requirements"));
    }
    private static async Task TorchReplacement()
    {
        var f=new Fixture();f.Runner.Freeze=ThreePins;f.Runner.ReplaceTorch=true;
        await Test.ThrowsAsync<InvalidDataException>(()=>Prepare(f.Runner,f.Root,f.Source,"package",package:"sample",action:"install"));f.Unchanged();
    }
    private static async Task Pollution()
    {
        var old=Environment.GetEnvironmentVariable("PIP_TARGET");var home=Environment.GetEnvironmentVariable("PYTHONHOME");
        try
        {
            Environment.SetEnvironmentVariable("PIP_TARGET","do-not-write");Environment.SetEnvironmentVariable("PYTHONHOME","foreign-python");
            var f=new Fixture();await Prepare(f.Runner,f.Root,f.Source,"package",package:"sample",action:"install");
            Test.True(f.Runner.Commands.All(c=>c.Environment!.ContainsKey("PIP_TARGET")&&c.Environment["PIP_TARGET"]==null&&c.Environment["PYTHONHOME"]==null));
        }
        finally{Environment.SetEnvironmentVariable("PIP_TARGET",old);Environment.SetEnvironmentVariable("PYTHONHOME",home);}
    }
    private static async Task Base64Digest()
    {
        var bytes=Zip("cmd/git.exe");var f=new Fixture();using var http=new HttpClient(new Handler(bytes));
        var option=Download(bytes) with{Sha256=null,Sha512=Convert.ToBase64String(SHA512.HashData(bytes))};
        var result=await Prepare(f.Runner,f.Root,f.Source,"git",option,http:http);Test.True(File.Exists(result.GitPath));f.Unchanged();
        await Test.ThrowsAsync<InvalidDataException>(()=>Prepare(f.Runner,f.Root,f.Source,"git",option with{Sha512=Convert.ToBase64String(new byte[64])},http:http));
    }
    private static async Task CudaRuntimeFailure()
    {
        var f=new Fixture();f.Runner.FailCuda=true;
        await Test.ThrowsAsync<InvalidOperationException>(()=>Prepare(f.Runner,f.Root,f.Source,"torch",TorchOption with{IndexUrl="https://download.pytorch.org/whl/cu124",Cuda="cu124"}));f.Unchanged();
        Test.True(f.Runner.Commands.Any(c=>c.Arguments.Any(x=>x.Contains("cuda.synchronize")&&x.Contains("device='cuda'"))));
    }
    private static async Task UnicodeBase()
    {
        var f=new Fixture();await Prepare(f.Runner,f.Root,f.Source,"package",package:"sample",action:"install");
        Test.True(f.Runner.Commands.Single(c=>c.Arguments.Any(x=>x.Contains("sys._base_executable"))).Arguments.Any(x=>x.Contains("ensure_ascii=True")));
        Test.Equal(f.Source.PythonPath,f.Runner.Commands.Single(c=>c.Arguments.Contains("venv")).FileName);f.Unchanged();
    }
    private static async Task PrivateGit()
    {
        var a=new Fixture();var b=new Fixture();
        string GitExe(Fixture f){var path=Path.Combine(f.Root,"private-MinGit","cmd","git.exe");Directory.CreateDirectory(Path.GetDirectoryName(path)!);File.WriteAllText(path,"git");return path;}
        a.Source.GitPath=GitExe(a);b.Source.GitPath=GitExe(b);
        var service=new ComponentEnvironmentService(a.Runner,a.Root);
        await Task.WhenAll(service.PrepareAsync(a.Source,"package",null,new(),package:"sample"),service.PrepareAsync(b.Source,"package",null,new(),package:"sample"));
        var paths=a.Runner.Commands.Select(c=>c.Environment!["PATH"]!).ToHashSet();
        foreach(var f in new[]{a,b})Test.True(paths.Any(x=>x.StartsWith(Path.GetDirectoryName(f.Source.GitPath)+Path.PathSeparator,StringComparison.OrdinalIgnoreCase)));
        Test.True(a.Runner.Commands.All(c=>c.Environment!.ContainsKey("GIT_EXEC_PATH")&&c.Environment["GIT_EXEC_PATH"]==null));
        foreach(var group in a.Runner.Commands.Where(c=>c.FileName!=a.Source.PythonPath&&c.FileName!=b.Source.PythonPath).GroupBy(c=>c.FileName))
            Test.Equal(1,group.Select(c=>c.Environment!["PATH"]).Distinct().Count());
    }
    private static async Task DirectUrlSpaces()
    {
        var f=new Fixture();f.Runner.Freeze="pip==25.0\ncustom @ git+file:///D:/中文 路径/repo@0123456789\n";
        await Prepare(f.Runner,f.Root,f.Source,"package",package:"sample",action:"install");
        var restore=f.Runner.Commands.Single(c=>c.Arguments.Contains("-r"));var args=restore.Arguments.ToList();var text=await File.ReadAllTextAsync(args[args.IndexOf("-r")+1]);
        Test.True(text.Contains("%20")&&text.Contains("@0123456789"));f.Unchanged();
    }
    private static async Task KernelOverlay()
    {
        var f=new Fixture();f.Runner.Freeze="torch==2.6.0+cu124\ntorchvision==0.21.0+cu124\ntorchaudio==2.6.0+cu124\nwidget==1.2\n";
        var requirements=Path.Combine(f.Root,"requirements.txt");await File.WriteAllTextAsync(requirements,"torch>=2.6\nwidget>=1\n");
        var candidate=await new ComponentEnvironmentService(f.Runner,f.Root)
            .PrepareKernelEnvironmentAsync(f.Source,new());
        f.Unchanged();Test.Equal(f.Source.Id,candidate.Id);Test.True(candidate.PythonPath!=f.Source.PythonPath);
        var create=f.Runner.Commands.Single(command=>command.Arguments.Contains("venv"));
        Test.True(!create.Arguments.Contains("--system-site-packages"));Test.Equal(f.Source.PythonPath,create.FileName);
        var inherit=f.Runner.Commands.Single(command=>command.Arguments[^1].EndsWith("chuangjie-kernel.pth",StringComparison.Ordinal));
        Test.Equal(f.Source.PythonPath,inherit.FileName);
        Test.Equal(Path.Combine(create.Arguments[^1],"Lib","site-packages","chuangjie-kernel.pth"),inherit.Arguments[^1]);
        var install=f.Runner.Commands.Single(command=>command.Arguments.Contains("install"));var args=install.Arguments.ToList();
        Test.Equal(requirements,args[args.IndexOf("-r")+1]);
        var constraints=await File.ReadAllLinesAsync(args[args.IndexOf("--constraint")+1]);
        Test.True(constraints.ToHashSet().SetEquals(f.Runner.Freeze.Split('\n',StringSplitOptions.RemoveEmptyEntries)
            .Where(line=>line.StartsWith("torch==",StringComparison.Ordinal)||line.StartsWith("torchvision==",StringComparison.Ordinal)||line.StartsWith("torchaudio==",StringComparison.Ordinal))));
        Test.True(args.Contains("https://download.pytorch.org/whl/cu124"));
        Test.True(f.Runner.Commands.Any(command=>command.Arguments.Contains("check")));
        Test.True(f.Runner.Commands.Any(command=>command.Arguments.Any(argument=>argument.Contains("inspect(root)",StringComparison.Ordinal))));
        Test.True(!f.Runner.Commands.Any(command=>command.Arguments.Any(argument=>argument.Contains("source-requirements.txt",StringComparison.Ordinal))));
    }
    private static async Task RealVenv()
    {
        // Explicit opt-in: no global packages or ordinary launcher environment are touched.
        var python=Environment.GetEnvironmentVariable("CHUANGJIE_COMPONENT_TEST_PYTHON");
        if(string.IsNullOrWhiteSpace(python)){Console.WriteLine("SKIP real component venv (CHUANGJIE_COMPONENT_TEST_PYTHON unset)");return;}
        await RunRealVenv(python);
    }
    private static async Task RealUnicodeVenv()
    {
        var python=Environment.GetEnvironmentVariable("CHUANGJIE_COMPONENT_TEST_UNICODE_PYTHON");
        if(string.IsNullOrWhiteSpace(python)){Console.WriteLine("SKIP real Chinese interpreter (CHUANGJIE_COMPONENT_TEST_UNICODE_PYTHON unset)");return;}
        Test.True(python.Any(c=>c>127),"This regression requires a non-ASCII base interpreter path");
        await RunRealVenv(python);
    }
    private static string CreateWheelhouse(string root)
    {
        var wheelDir=Path.Combine(root,"wheelhouse");Directory.CreateDirectory(wheelDir);
        foreach(var version in new[]{"1.0","2.0"})
        {
            using var zip=ZipFile.Open(Path.Combine(wheelDir,$"cj_transaction_fixture-{version}-py3-none-any.whl"),ZipArchiveMode.Create);
            void Entry(string name,string text){using var w=new StreamWriter(zip.CreateEntry(name).Open());w.Write(text);}
            var info=$"cj_transaction_fixture-{version}.dist-info";
            Entry("cj_transaction_fixture.py",$"VERSION = '{version}'\n");Entry(info+"/METADATA",$"Metadata-Version: 2.1\nName: cj-transaction-fixture\nVersion: {version}\n");
            Entry(info+"/WHEEL","Wheel-Version: 1.0\nGenerator: fixture\nRoot-Is-Purelib: true\nTag: py3-none-any\n");Entry(info+"/RECORD","");
        }
        return wheelDir;
    }

    private static async Task RealKernelOverlay()
    {
        var python=Environment.GetEnvironmentVariable("CHUANGJIE_COMPONENT_TEST_PYTHON");
        if(string.IsNullOrWhiteSpace(python)){Console.WriteLine("SKIP real kernel venv (CHUANGJIE_COMPONENT_TEST_PYTHON unset)");return;}
        var f=new Fixture(shortPath:true);
        var runner=new ProcessRunner();
        var original=Path.Combine(f.Root,"原环境 3.13");
        (await runner.RunAsync(new(python,["-I","-m","venv",original],f.Root))).EnsureSuccess();
        f.Source.PythonPath=Path.Combine(original,"Scripts","python.exe");
        var packages=Path.Combine(original,"Lib","site-packages");
        var info=Directory.CreateDirectory(Path.Combine(packages,"torch-2.11.0+cu130.dist-info"));
        await File.WriteAllTextAsync(Path.Combine(info.FullName,"METADATA"),"Metadata-Version: 2.1\nName: torch\nVersion: 2.11.0+cu130\n");
        await File.WriteAllTextAsync(Path.Combine(packages,"torch.py"),"SOURCE_ONLY = True\n");
        var editable=Path.Combine(f.Root,"可编辑依赖","editable package");
        Directory.CreateDirectory(editable);
        await File.WriteAllTextAsync(Path.Combine(editable,"cj_editable_fixture.py"),"VALUE = 'source editable'\n");
        await File.WriteAllTextAsync(Path.Combine(packages,"cj-editable-fixture.pth"),editable+Environment.NewLine);

        // The local wheelhouse has both patch versions but deliberately contains no torch wheel.
        var service=new ComponentEnvironmentService(new LocalRunner(runner,CreateWheelhouse(f.Root)),f.Root);
        async Task<EnvironmentProfile> Patch(EnvironmentProfile source,string version)
        {
            await File.WriteAllTextAsync(Path.Combine(f.Root,"requirements.txt"),$"torch\ncj-transaction-fixture=={version}\n");
            return await service.PrepareKernelEnvironmentAsync(source,new());
        }
        var first=await Patch(f.Source,"1.0");
        var second=await Patch(first,"2.0");
        const string probe="""
            import importlib.metadata as md, pathlib, sys, torch, cj_editable_fixture
            assert torch.SOURCE_ONLY and md.version('torch') == '2.11.0+cu130'
            assert pathlib.Path(torch.__file__).parent == pathlib.Path(sys.argv[1])
            assert cj_editable_fixture.VALUE == 'source editable'
            try:
                import cj_transaction_fixture as patch
            except ModuleNotFoundError:
                print('original')
            else:
                print(patch.VERSION)
            """;
        foreach(var (profile,expected) in new[]{(f.Source,"original"),(first,"1.0"),(second,"2.0")})
        {
            var result=await runner.RunAsync(new(profile.PythonPath,["-I","-B","-c",probe,packages],f.Root));
            result.EnsureSuccess();
            Test.Equal(expected,result.StandardOutput.Trim());
        }
    }

    private static async Task RunRealVenv(string python)
    {
        var f=new Fixture();var runner=new ProcessRunner();var original=Path.Combine(f.Root,"real-source");
        (await runner.RunAsync(new(python,["-I","-m","venv",original],f.Root))).EnsureSuccess();
        f.Source.PythonPath=Path.Combine(original,"Scripts","python.exe");
        var wheelDir=CreateWheelhouse(f.Root);
        // The wrapper supplies a local wheelhouse and disables indexes only for this isolated fixture.
        var local=new LocalRunner(runner,wheelDir);var installed=await Prepare(local,f.Root,f.Source,"package",package:"cj-transaction-fixture==1.0",action:"install");
        var updated=await Prepare(local,f.Root,installed,"package",package:"cj-transaction-fixture==2.0",action:"install");
        var value=await runner.RunAsync(new(updated.PythonPath,["-I","-c","import cj_transaction_fixture as p; print(p.VERSION)"],f.Root));value.EnsureSuccess();Test.Equal("2.0",value.StandardOutput.Trim());
        var removed=await Prepare(local,f.Root,updated,"package",package:"cj-transaction-fixture",action:"uninstall");
        Test.True(!(await runner.RunAsync(new(removed.PythonPath,["-I","-c","import cj_transaction_fixture"],f.Root))).Success);
        await Test.ThrowsAsync<InvalidOperationException>(()=>Prepare(local,f.Root,updated,"package",package:"cj-nonexistent-transaction-fixture==0.0",action:"install"));
        var previous=await runner.RunAsync(new(updated.PythonPath,["-I","-c","import cj_transaction_fixture as p; print(p.VERSION)"],f.Root));previous.EnsureSuccess();Test.Equal("2.0",previous.StandardOutput.Trim());
        Test.True(!(await runner.RunAsync(new(f.Source.PythonPath,["-I","-c","import cj_transaction_fixture"],f.Root))).Success);
        await File.WriteAllTextAsync(Path.Combine(f.Root,"real-verification.json"),JsonSerializer.Serialize(new
            {Passed=true,BaseInterpreter=python,Source=f.Source.PythonPath,Installed=installed.PythonPath,Updated=updated.PythonPath,Removed=removed.PythonPath,
             Checks=new[]{"install local wheel 1.0","replace with exact version 2.0","uninstall","failed install preserves previous import","source stays unchanged"},VerifiedAt=DateTimeOffset.Now}));
        Console.WriteLine("REAL VERIFIED "+Path.Combine(f.Root,"real-verification.json"));
    }
    private sealed class LocalRunner(IProcessRunner runner,string wheelDir):IProcessRunner
    {
        public Task<CommandResult> RunAsync(CommandSpec c,Action<string>? output=null,CancellationToken ct=default)
        {
            if(c.Arguments.Contains("install"))
            {
                // Seed pip itself is already in every venv; let the exact restore resolve it locally.
                var args=c.Arguments.ToList();args.AddRange(["--no-index","--find-links",wheelDir]);c=c with{Arguments=args};
            }
            return runner.RunAsync(c,output,ct);
        }
    }
    private static async Task RealVcs()
    {
        var python=Environment.GetEnvironmentVariable("CHUANGJIE_COMPONENT_TEST_PYTHON");var git=Environment.GetEnvironmentVariable("CHUANGJIE_COMPONENT_TEST_VCS_GIT");
        if(string.IsNullOrWhiteSpace(python)||string.IsNullOrWhiteSpace(git)){Console.WriteLine("SKIP local VCS fixture (explicit Python/Git unset)");return;}
        var f=new Fixture(shortPath:true);var runner=new ProcessRunner();var repository=Path.Combine(f.Root,"本地 VCS 来源");Directory.CreateDirectory(repository);
        await File.WriteAllTextAsync(Path.Combine(repository,"pyproject.toml"),"[build-system]\nrequires = []\nbuild-backend = 'backend'\nbackend-path = ['.']\n");
        await File.WriteAllTextAsync(Path.Combine(repository,"backend.py"),"""
            import os, zipfile
            def build_wheel(wheel_directory, config_settings=None, metadata_directory=None):
                name = 'cj_vcs_fixture-1.0-py3-none-any.whl'
                with zipfile.ZipFile(os.path.join(wheel_directory, name), 'w') as w:
                    w.writestr('cj_vcs_fixture.py', 'VALUE = 42\n')
                    w.writestr('cj_vcs_fixture-1.0.dist-info/METADATA', 'Metadata-Version: 2.1\nName: cj-vcs-fixture\nVersion: 1.0\n')
                    w.writestr('cj_vcs_fixture-1.0.dist-info/WHEEL', 'Wheel-Version: 1.0\nRoot-Is-Purelib: true\nTag: py3-none-any\n')
                    w.writestr('cj_vcs_fixture-1.0.dist-info/RECORD', '')
                return name
            """);
        foreach(var args in new string[][]{["init"],["add","."],["-c","user.name=Fixture","-c","user.email=fixture@example.invalid","commit","-m","local fixture"]})
            (await runner.RunAsync(new(git,args,repository))).EnsureSuccess();
        var revision=await runner.RunAsync(new(git,["rev-parse","HEAD"],repository));revision.EnsureSuccess();
        var original=Path.Combine(f.Root,"original-venv");(await runner.RunAsync(new(python,["-I","-m","venv",original],f.Root))).EnsureSuccess();
        f.Source.PythonPath=Path.Combine(original,"Scripts","python.exe");f.Source.GitPath=git;
        var source="cj-vcs-fixture @ git+"+new Uri(repository).AbsoluteUri+"@"+revision.StandardOutput.Trim();
        var env=LauncherPaths.ManagedProcessEnvironment(f.Root);env["PATH"]=Path.GetDirectoryName(git)+Path.PathSeparator+Environment.GetFolderPath(Environment.SpecialFolder.System);env["GIT_EXEC_PATH"]=null;
        (await runner.RunAsync(new(f.Source.PythonPath,["-m","pip","install","--no-index",source],f.Root,env))).EnsureSuccess();
        var inherited=Environment.GetEnvironmentVariable("PATH");Environment.SetEnvironmentVariable("PATH",Environment.GetFolderPath(Environment.SpecialFolder.System));
        EnvironmentProfile result;
        try{result=await Prepare(new LocalRunner(runner,f.Root),f.Root,f.Source,"package",package:"cj-vcs-fixture==1.0",action:"install");}
        finally{Environment.SetEnvironmentVariable("PATH",inherited);}
        var imported=await runner.RunAsync(new(result.PythonPath,["-I","-c","import cj_vcs_fixture; assert cj_vcs_fixture.VALUE == 42"],f.Root));imported.EnsureSuccess();
        Test.Equal(Path.Combine(original,"Scripts","python.exe"),f.Source.PythonPath);Test.True(result.PythonPath!=f.Source.PythonPath);
        await File.WriteAllTextAsync(Path.Combine(f.Root,"vcs-verification.json"),JsonSerializer.Serialize(new
            {Passed=true,ConfiguredGit=git,InheritedGitPathRemoved=true,SourceRequirement=source,SourcePython=f.Source.PythonPath,CandidatePython=result.PythonPath,VerifiedAt=DateTimeOffset.Now}));
        Console.WriteLine("REAL VCS VERIFIED "+Path.Combine(f.Root,"vcs-verification.json"));
    }
}
