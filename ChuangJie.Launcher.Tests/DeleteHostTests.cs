using System.Diagnostics;
using System.Security;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

// Compile the actual host dispatcher with a tiny UI-state shell. No WPF, screen,
// installed environment or production build is needed to exercise its guards.
public static class DeleteHostTests
{
    public static IEnumerable<TestCase> Cases =>
        [new("LoRA delete host executes confirmation identity busy startup and gate guards", HostGuards)];

    static async Task HostGuards()
    {
        var source=FindSource();
        var root=Path.Combine(Path.GetTempPath(),"cj-delete-host-"+Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(root);
        try
        {
            var host=SecurityElement.Escape(Path.Combine(source,"ChuangJie.Launcher.App","MainWindow.Lora.cs"));
            var launchProfile=SecurityElement.Escape(Path.Combine(source,"ChuangJie.Launcher.App","MainWindow.LaunchProfile.cs"));
            var core=SecurityElement.Escape(typeof(LoraLibraryService).Assembly.Location);
            File.WriteAllText(Path.Combine(root,"Probe.csproj"),$$"""
                <Project Sdk="Microsoft.NET.Sdk">
                  <PropertyGroup><OutputType>Exe</OutputType><TargetFramework>net10.0</TargetFramework><ImplicitUsings>enable</ImplicitUsings><Nullable>enable</Nullable></PropertyGroup>
                  <ItemGroup><Compile Include="{{host}}" Link="MainWindow.Lora.cs" /><Compile Include="{{launchProfile}}" Link="MainWindow.LaunchProfile.cs" /><Reference Include="ChuangJie.Launcher.Core"><HintPath>{{core}}</HintPath></Reference>
                  <Content Include="bridge/lora_bridge.py" CopyToOutputDirectory="Always" /></ItemGroup>
                </Project>
                """);
            File.WriteAllText(Path.Combine(root,"Program.cs"),Probe);
            Directory.CreateDirectory(Path.Combine(root,"bridge"));
            File.WriteAllText(Path.Combine(root,"bridge","lora_bridge.py"),"""
                import json, sys
                request = json.loads(sys.stdin.readline())
                root = request['comfyPath']
                identity = dict(comfyPath=root, userDirectory=root, userId='default', libraryPath=root, roots=[root])
                if request['operation'] == 'describe':
                    result = identity
                else:
                    proof = request['offlineProof']
                    if not (proof['state'] == 'stopped' and proof['launchesBlocked'] and proof['parentPid'] > 0):
                        print(json.dumps(dict(ok=False, code='OFFLINE_UNPROVEN', error='offline proof refused')))
                        sys.exit(0)
                    result = dict(body=request['body'], identity=request['expectedIdentity'], proof=proof)
                print(json.dumps(dict(ok=True, result=result)))
                """);
            var info=new ProcessStartInfo("dotnet"){WorkingDirectory=root,UseShellExecute=false,CreateNoWindow=true,
                RedirectStandardOutput=true,RedirectStandardError=true};
            foreach(var arg in new[]{"run","--project",Path.Combine(root,"Probe.csproj"),"--configuration","Release","--",
                Environment.GetEnvironmentVariable("CHUANGJIE_LORA_TEST_PYTHON")??"python",root})info.ArgumentList.Add(arg);
            using var child=Process.Start(info)!;
            var stdout=child.StandardOutput.ReadToEndAsync();var stderr=child.StandardError.ReadToEndAsync();
            try{await child.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(60));}
            finally{if(!child.HasExited){ProcessRunner.KillOwned(child);await child.WaitForExitAsync();}}
            Test.True(child.ExitCode==0,(await stdout)+"\n"+(await stderr));
            Test.True((await stdout).Contains("HOST GUARDS PASS"));
        }
        finally{Directory.Delete(root,true);}
    }

    static string FindSource()
    {
        for(var dir=new DirectoryInfo(AppContext.BaseDirectory);dir!=null;dir=dir.Parent)
            if(File.Exists(Path.Combine(dir.FullName,"ChuangJie.Launcher.App","MainWindow.Lora.cs")))return dir.FullName;
        throw new DirectoryNotFoundException("Launcher source not found");
    }

    const string Probe="""
        using System.Net;
        using System.Net.Sockets;
        using System.Text.Json;
        using ChuangJie.Launcher.Core;
        await ChuangJie.Launcher.App.MainWindow.Check(args[0],args[1]);
        namespace ChuangJie.Launcher.App
        {
            public sealed partial class MainWindow
            {
                bool closing,busy,updateInstalling;
                EnvironmentProfile Profile=new();
                readonly LauncherShell launcher=new();
                readonly List<JsonElement> messages=[];
                string InstallationRoot=>AppContext.BaseDirectory;
                void RequireStopped(){if(launcher.Status.State!=LaunchState.Stopped)throw new InvalidOperationException();}
                void SetStatus(string message){}
                void RequireProfile(){}
                static string PayloadString(JsonElement payload,string name)=>payload.TryGetProperty(name,out var value)&&value.ValueKind==JsonValueKind.String?value.GetString()??"":"";
                void PostUi(object value)=>messages.Add(JsonSerializer.SerializeToElement(value));
                sealed class LauncherShell { public StatusShell Status=new(); }
                sealed class StatusShell { public LaunchState State=LaunchState.Stopped; }
                static void Assert(bool value,string label){if(!value)throw new Exception(label);}
                public static async Task Check(string python,string root)
                {
                    using var socket=new Socket(AddressFamily.InterNetwork,SocketType.Stream,ProtocolType.Tcp);
                    socket.Bind(new IPEndPoint(IPAddress.Loopback,0));
                    var port=((IPEndPoint)socket.LocalEndPoint!).Port;
                    socket.Dispose();
                    foreach(var operation in new[]{"category","lora","delete-empty-category","delete-lora-file"})
                    {
                        var host=new MainWindow {Profile=new(){Id="host",ComfyPath=root,PythonPath=python,Launch=new(){Host="127.0.0.1",Port=port}}};
                        var identity=new{comfyPath=root,userDirectory=root,userId="default",libraryPath=root,roots=new[]{root}};
                        var body=new{id="stable",file="saved/original.safetensors",revision=3};
                        JsonElement Request(object? expected,bool? confirmed=true)=>JsonSerializer.SerializeToElement(new{
                            requestId=Guid.NewGuid().ToString("N"),environmentId="host",operation,body,expectedIdentity=expected,confirmed});
                        async Task Refuse(JsonElement request,string fragment)
                        {
                            host.messages.Clear();await host.DispatchLoraAsync(request);
                            Assert(host.messages.Count==1,operation+": response missing");
                            var result=host.messages.Single();
                            Assert(!result.GetProperty("ok").GetBoolean(),operation+": unsafe request accepted");
                            Assert(result.GetProperty("error").GetString()!.Contains(fragment),operation+": "+result);
                            Assert(host.loraOperationGate.CurrentCount==1,"gate leaked");
                        }
                        await Refuse(Request(null),"请先读取");
                        await Refuse(Request(identity,false),"请先确认");
                        await Refuse(Request(identity,null),"请先确认");
                        host.busy=true;await Refuse(Request(identity),"任务");host.busy=false;
                        host.updateInstalling=true;await Refuse(Request(identity),"任务");host.updateInstalling=false;
                        foreach(var state in new[]{LaunchState.Starting,LaunchState.Stopping})
                        {host.launcher.Status.State=state;await Refuse(Request(identity),"正在启动或停止");}
                        host.launcher.Status.State=LaunchState.Running;
                        await Refuse(Request(identity),"offline proof refused");
                        host.launcher.Status.State=LaunchState.Stopped;
                        var stale=new{comfyPath=root,userDirectory=root,userId="other",libraryPath=root,roots=new[]{root}};
                        await Refuse(Request(stale),"资料库位置已变化");
                        host.messages.Clear();await host.loraOperationGate.WaitAsync();
                        var queued=Request(identity);var pending=host.DispatchLoraAsync(queued);
                        Assert(!pending.IsCompleted,"host ignored gate");
                        await host.DispatchLoraAsync(queued);Assert(host.messages.Count==0,"duplicate dispatched");
                        host.loraOperationGate.Release();await pending;
                        var saved=host.messages.Single();
                        Assert(saved.GetProperty("ok").GetBoolean(),operation+": "+saved);
                        var resultBody=saved.GetProperty("result").GetProperty("body");
                        Assert(saved.GetProperty("result").GetProperty("proof").GetProperty("parentPid").GetInt32()==Environment.ProcessId,"parent proof changed");
                        Assert(resultBody.GetProperty("file").GetString()=="saved/original.safetensors","original path changed");
                        Assert(resultBody.GetProperty("revision").GetInt32()==3,"revision changed");
                        Assert(host.loraRequests.Count==0&&host.loraOperationGate.CurrentCount==1,"request leaked");
                        host.messages.Clear();host.closing=true;await host.DispatchLoraAsync(Request(identity));
                        Assert(host.messages.Count==0,"closing host dispatched");
                    }
                    Console.WriteLine("HOST GUARDS PASS");
                }
            }
        }
        """;
}
