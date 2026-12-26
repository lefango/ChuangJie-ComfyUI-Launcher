using System.Net;
using System.Net.Sockets;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class CoreTests
{
    public static IEnumerable<TestCase> Cases => [
        new("core/four themes have stable identifiers, default and legacy aliases", ThemeConfiguration),
        new("core/process arguments remain literal", ProcessArguments),
        new("core/python subprocess does not write bytecode", NoBytecode),
        new("core/pip install requests raw download progress", PipProgressArguments),
        new("core/pip raw byte progress is formatted", PipProgressFormatting),
        new("core/pip progress logs are throttled and preserve other output", PipProgressReporting),
        new("core/pip byte telemetry reaches caller before log formatting",PipTelemetry),
        new("core/process cancellation kills owned process", ProcessCancellation),
        new("core/detect aki and portable without writes", Detect),
        new("core/config roundtrip and corrupt preservation", Config),
        new("core/arguments precise and bad port rejected", Arguments),
        new("core/mods folder generates shared extra model paths", Mods),
        new("core/launch ready logs duplicate stop", Launch),
        new("core/occupied port is not adopted", PortOccupied),
        new("core/smart memory deterministic and component precision", PerformanceOptions),
        new("core/create isolated environment preserves seed", CreateEnvironment)
    ];
    private static Task ThemeConfiguration()
    {
        Test.Equal("Gold",LauncherTheme.Default);
        Test.True(LauncherTheme.TryParse("Gold",out var gold));
        Test.Equal("Gold",gold);
        Test.True(LauncherTheme.TryParse("Aurora",out var aurora));
        Test.Equal("Aurora",aurora);
        Test.True(LauncherTheme.TryParse("NEBULA",out var nebula));
        Test.Equal("Nebula",nebula);
        Test.True(LauncherTheme.TryParse("Light",out var light));
        Test.Equal("Light",light);
        foreach(var legacy in new[] { "Dark", "graphite", "ink" })
        {
            Test.True(LauncherTheme.TryParse(legacy,out var migrated),legacy);
            Test.Equal("Gold",migrated);
            Test.Equal("gold",LauncherTheme.UiName(legacy));
        }
        Test.True(!LauncherTheme.TryParse("unknown",out var invalid));
        Test.Equal("",invalid);
        return Task.CompletedTask;
    }
    private static string Python => @"C:\Python314\python.exe";
    private static async Task NoBytecode()
    {
        var result=await new ProcessRunner().RunAsync(new(Python,["-c","import sys; print(sys.dont_write_bytecode)"]));
        result.EnsureSuccess();Test.Equal("True",result.StandardOutput.Trim());
    }
    private static Task PipProgressArguments()
    {
        var info=ProcessRunner.StartInfo(new("python",["-m","pip","install","torch"]));
        var args=info.ArgumentList.ToArray();var index=Array.IndexOf(args,"--progress-bar");
        Test.True(index>=0&&index+1<args.Length&&args[index+1]=="raw","pip install must request its raw byte progress format");
        return Task.CompletedTask;
    }
    private static Task PipProgressFormatting()
    {
        Test.Equal("下载进度：1.0 MiB / 2.0 MiB（50%）",PipProgressFormatter.TryFormat("Progress 1048576 of 2097152"));
        Test.Equal("下载进度：完成 2.0 MiB",PipProgressFormatter.TryFormat("Progress 2097152 of 2097152"));
        Test.Equal<string?>(null,PipProgressFormatter.TryFormat("Downloading torch.whl (2 GB)"));
        return Task.CompletedTask;
    }
    private static Task PipProgressReporting()
    {
        var output=new List<string>();var reporter=new PipProgressReporter(output.Add);
        Test.True(reporter.TryReport("Progress 0 of 2097152"));Test.Equal(0,output.Count);
        Test.True(reporter.TryReport("Progress 1048576 of 2097152"));Test.Equal(1,output.Count);
        Test.Equal("下载进度：1.0 MiB / 2.0 MiB（50%）",output[0]);
        Test.True(reporter.TryReport("Progress 1100000 of 2097152"));Test.Equal(1,output.Count);
        Test.True(reporter.TryReport("Progress 2097152 of 2097152"));Test.Equal(2,output.Count);
        Test.True(!reporter.TryReport("Downloading torch.whl (2 GB)"));
        return Task.CompletedTask;
    }
    private static async Task PipTelemetry()
    {
        var folder=Test.Fixture("pip-telemetry");
        await File.WriteAllTextAsync(Path.Combine(folder,"pip.py"),"print('Progress 0 of 1000', flush=True)\nprint('Progress 500 of 1000', flush=True)\nprint('Progress 1000 of 1000', flush=True)\nprint('Successfully installed fixture', flush=True)\n");
        var bytes=new List<DownloadProgress>();var logs=new List<string>();
        var result=await new ProcessRunner().RunAsync(new(Python,["-m","pip","install","fixture"],folder){OnDownloadProgress=bytes.Add},logs.Add);
        result.EnsureSuccess();Test.Equal(3,bytes.Count);Test.Equal(500L,bytes[1].Received);Test.Equal<long?>(1000,bytes[1].Total);
        Test.True(result.StandardOutput.Contains("Progress 500 of 1000"));
        Test.True(logs.Any(x=>x.StartsWith("下载进度：")));Test.True(logs.Contains("Successfully installed fixture"));
        Test.True(!logs.Any(x=>x.StartsWith("Progress ")));
    }
    private static Task PerformanceOptions()
    {
        var p = new EnvironmentProfile();
        foreach (var name in new[] { "DisableSmartMemory", "Deterministic" })
        {
            var property = typeof(LaunchOptions).GetProperty(name);
            Test.True(property != null, "Missing launch option: " + name);
            property!.SetValue(p.Launch, true);
        }
        typeof(LaunchOptions).GetProperty("VaePrecision")!.SetValue(p.Launch, "fp32");
        typeof(LaunchOptions).GetProperty("UnetPrecision")!.SetValue(p.Launch, "fp16");
        var args = LaunchService.BuildArguments(p);
        foreach (var flag in new[] { "--disable-smart-memory", "--deterministic", "--fp32-vae", "--fp16-unet" })
            Test.True(args.Contains(flag), "Missing flag " + flag);
        var defaults = LaunchService.BuildArguments(new());
        Test.True(!defaults.Contains("--disable-smart-memory") && !defaults.Contains("--deterministic"));
        return Task.CompletedTask;
    }
    private static async Task CreateEnvironment()
    {
        var root = Test.Fixture("全新环境 中文 空格");
        var seed = Path.Combine(root, "seed"); Directory.CreateDirectory(seed);
        var runner = new ProcessRunner();
        async Task Git(params string[] args) => (await runner.RunAsync(new("git", args, seed))).EnsureSuccess();
        await Git("init", "-b", "main");
        await Git("config", "user.name", "Fixture"); await Git("config", "user.email", "fixture@localhost");
        File.WriteAllText(Path.Combine(seed, "main.py"), "print('fixture')");
        await Git("add", "main.py"); await Git("commit", "-m", "fixture");
        var service = new EnvironmentService(runner);
        var p = await service.CreateAsync(Path.Combine(root, "新环境"), "独立测试", Python, "git", seed);
        Test.True(File.Exists(p.PythonPath) && p.PythonPath.StartsWith(root));
        var result = await runner.RunAsync(new(p.PythonPath, ["-c", "import sys; print(sys.prefix); print(sys.base_prefix)"]));
        result.EnsureSuccess(); Test.True(result.StandardOutput.Contains("新环境"));
        Test.True(!(await new GitService(runner).StatusAsync(new() { ComfyPath = seed })).IsDirty);
        await Test.ThrowsAsync<IOException>(() => service.CreateAsync(p.RootPath, "重复", Python, "git", seed));
    }
    private static async Task ProcessArguments()
    {
        var input = "中文 空格 & $(echo no) \"引号\"";
        var result = await new ProcessRunner().RunAsync(new(Python, ["-c", "import sys; print(sys.argv[1])", input]));
        Test.Equal(0, result.ExitCode); Test.Equal(input, result.StandardOutput.Trim());
    }
    private static async Task ProcessCancellation()
    {
        using var cts = new CancellationTokenSource(TimeSpan.FromMilliseconds(300));
        await Test.ThrowsAsync<OperationCanceledException>(() => new ProcessRunner().RunAsync(new(Python, ["-c", "import time; time.sleep(60)"]), cancellationToken: cts.Token));
    }
    private static Task Detect()
    {
        var root = Test.Fixture("中文 aki");
        Directory.CreateDirectory(Path.Combine(root, "ComfyUI")); Directory.CreateDirectory(Path.Combine(root, "python"));
        File.WriteAllText(Path.Combine(root, "ComfyUI", "main.py"), ""); File.WriteAllText(Path.Combine(root, "python", "python.exe"), "");
        var before = Directory.GetFiles(root, "*", SearchOption.AllDirectories);
        var env = new EnvironmentService(new ProcessRunner()).Detect(root);
        Test.Equal(Path.Combine(root, "ComfyUI"), env.ComfyPath); Test.Equal(Path.Combine(root, "python", "python.exe"), env.PythonPath);
        Test.Equal(before.Length, Directory.GetFiles(root, "*", SearchOption.AllDirectories).Length);
        Directory.Move(Path.Combine(root, "python"), Path.Combine(root, "python_embeded"));
        Test.True(new EnvironmentService(new ProcessRunner()).Detect(root).PythonPath.Contains("python_embeded"));
        return Task.CompletedTask;
    }
    private static async Task Config()
    {
        var path = Path.Combine(Test.Fixture("config"), "settings.json"); var store = new ConfigStore(path);
        var settings = new AppSettings { Profiles = [new() { Name = "中文测试", RootPath = "D:\\有 空格" }], LaunchDestination = "browser" };
        await store.SaveAsync(settings); var loaded = await store.LoadAsync(); Test.Equal("中文测试", loaded.Profiles[0].Name); Test.Equal("browser", loaded.LaunchDestination);
        File.WriteAllText(path, "{\"schemaVersion\":1,\"profiles\":[]}");
        Test.Equal("canvas", (await store.LoadAsync()).LaunchDestination);
        File.WriteAllText(path, "{ broken"); await Test.ThrowsAsync<InvalidDataException>(() => store.LoadAsync()); Test.Equal("{ broken", File.ReadAllText(path));
    }
    private static Task Arguments()
    {
        var p = new EnvironmentProfile { Launch = new() { Port = 8471, Device = "cpu", VramMode = "lowvram", ExtraModelPaths = "D:\\中文 路径\\models.yaml", ExtraArguments = ["--deterministic"] } };
        var args = LaunchService.BuildArguments(p);
        Test.True(args.Contains("--cpu") && args.Contains("8471") && args.Contains("D:\\中文 路径\\models.yaml"));
        Test.True(args.Count(x => x == "--disable-auto-launch") == 1);
        p.Launch.Port = 0;
        try { LaunchService.BuildArguments(p); throw new Exception("bad port accepted"); } catch (ArgumentOutOfRangeException) { }
        return Task.CompletedTask;
    }
    private static Task Mods()
    {
        var root = Test.Fixture("启动器 mods 中文 空格");
        var mods = ModsLibrary.Root(root);
        var config = ModsLibrary.Prepare(root);
        Test.Equal(Path.Combine(mods, ModsLibrary.ConfigFileName), config);
        var incoming = Path.Combine(root,"drop.safetensors");
        File.WriteAllText(incoming,"fixture");
        Directory.CreateDirectory(Path.Combine(mods,"diffusion_models","krea2"));
        var moved = ModelFileMover.Move(root,"model",["krea2"],incoming);
        Test.True(!File.Exists(incoming) && File.ReadAllText(moved)=="fixture");
        File.WriteAllText(incoming,"conflict");
        try { ModelFileMover.Move(root,"model",["krea2"],incoming); throw new Exception("overwrite"); } catch(IOException) {}
        try { ModelFileMover.Move(root,"model",[".."],incoming); throw new Exception("escape"); } catch(InvalidDataException) {}
        Test.True(File.ReadAllText(incoming)=="conflict" && File.ReadAllText(moved)=="fixture");
        Test.True(File.Exists(config));
        var userConfig = Path.Combine(mods, "extra_model_paths.yaml");
        File.WriteAllText(userConfig, "user_models:\n  base_path: D:/用户模型\n");
        ModsLibrary.Prepare(root);
        Test.Equal("user_models:\n  base_path: D:/用户模型\n", File.ReadAllText(userConfig));
        foreach (var folder in ModsLibrary.Folders) Test.True(Directory.Exists(Path.Combine(mods, folder)), "Missing mods folder " + folder);
        Test.Equal(mods, ModsLibrary.ResolveShortcut(root, "mods"));
        foreach (var folder in new[] { "loras", "diffusion_models", "text_encoders", "vae" })
            Test.Equal(Path.Combine(mods, folder), ModsLibrary.ResolveShortcut(root, "mods\\" + folder));
        Test.True(ModsLibrary.ResolveShortcut(root, "mods\\..\\data") is null);
        Test.True(ModsLibrary.ResolveShortcut(root, "mods\\unlisted") is null);
        var yaml = File.ReadAllText(config);
        Test.True(!yaml.Contains("custom_nodes:"), "Uninstalled node directory must not be added");
        Test.True(yaml.Contains("base_path: \"" + Path.GetFullPath(mods).Replace('\\', '/') + "\""));
        foreach (var folder in new[] { "checkpoints", "diffusion_models", "loras", "vae", "text_encoders", "controlnet", "upscale_models" })
            Test.True(yaml.Contains("  " + folder + ": " + folder));
        var bundledNodes = Path.Combine(root, "app", "comfy_nodes");
        var bundledPack = Directory.CreateDirectory(Path.Combine(bundledNodes, ModsLibrary.MaterialImagePackName));
        File.WriteAllText(Path.Combine(bundledPack.FullName, "__init__.py"), "# fixture");
        ModsLibrary.Prepare(root);
        Test.True(File.ReadAllText(config).Contains("custom_nodes: \"" + bundledNodes.Replace('\\', '/') + "\""));

        var userPaths = "D:\\中文 路径\\models.yaml";
        var p = new EnvironmentProfile { Launch = new() { ExtraModelPaths = userPaths, ExtraArguments = ["--deterministic"] } };
        var attached = ModsLibrary.Attach(p, root);
        var args = LaunchService.BuildArguments(attached);
        Test.Equal(2, args.Count(x => x == ModsLibrary.ExtraModelPathsFlag));
        Test.True(args.Contains(userPaths) && args.Contains(config));
        var repeated = ModsLibrary.Attach(attached, root);
        Test.Equal(1, repeated.Launch.ExtraArguments.Count(x => x == ModsLibrary.ExtraModelPathsFlag));
        return Task.CompletedTask;
    }
    private static EnvironmentProfile Profile(int port)
    {
        var root = Test.Fixture("server 中文");
        File.WriteAllText(Path.Combine(root, "main.py"), """
import argparse, http.server, json
p=argparse.ArgumentParser();p.add_argument('--port',type=int);p.add_argument('--listen');a,_=p.parse_known_args()
class H(http.server.BaseHTTPRequestHandler):
 def do_GET(self):
  self.send_response(200);self.send_header('Content-Type','application/json');self.end_headers();self.wfile.write(json.dumps({'system':{'python_version':'fixture'},'devices':[]}).encode())
print('fixture ready',flush=True)
http.server.HTTPServer(('127.0.0.1',a.port),H).serve_forever()
""");
        return new() { RootPath = root, ComfyPath = root, PythonPath = Python, Launch = new() { Port = port } };
    }
    private static int FreePort() { var l = new TcpListener(IPAddress.Loopback, 0); l.Start(); var p = ((IPEndPoint)l.LocalEndpoint).Port; l.Stop(); return p; }
    private static async Task Launch()
    {
        await using var service = new LaunchService(new ProcessRunner()); var lines = new List<string>(); service.Log += s => { lock (lines) lines.Add(s); };
        await service.StartAsync(Profile(FreePort()), new()); Test.Equal(LaunchState.Running, service.Status.State);
        await Test.ThrowsAsync<InvalidOperationException>(() => service.StartAsync(Profile(FreePort()), new()));
        Test.True(lines.Any(x => x.Contains("fixture ready"))); await service.StopAsync(); Test.Equal(LaunchState.Stopped, service.Status.State);
    }
    private static async Task PortOccupied()
    {
        using var listener = new TcpListener(IPAddress.Loopback, 0); listener.Start(); var p = ((IPEndPoint)listener.LocalEndpoint).Port;
        await using var service = new LaunchService(new ProcessRunner()); await Test.ThrowsAsync<InvalidOperationException>(() => service.StartAsync(Profile(p), new()));
        Test.True(service.Status.State != LaunchState.Running);
    }
}
