using System.Diagnostics;
using System.Security;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

// Compile the actual AI host save path with a tiny shell. The probe exercises
// persistence failure without WPF, WebView2 or a running launcher window.
public static class AiSaveHostTests
{
    public static IEnumerable<TestCase> Cases =>
        [new("AI config save commits memory only after persistence succeeds", SaveGuards)];

    private static async Task SaveGuards()
    {
        var source=FindSource();
        var root=Path.Combine(Path.GetTempPath(),"cj-ai-save-host-"+Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(root);
        try
        {
            var host=SecurityElement.Escape(Path.Combine(source,"ChuangJie.Launcher.App","MainWindow.Ai.cs"));
            var core=SecurityElement.Escape(typeof(AiConfigPolicy).Assembly.Location);
            File.WriteAllText(Path.Combine(root,"Probe.csproj"),$$"""
                <Project Sdk="Microsoft.NET.Sdk">
                  <PropertyGroup><OutputType>Exe</OutputType><TargetFramework>net10.0</TargetFramework><ImplicitUsings>enable</ImplicitUsings><Nullable>enable</Nullable></PropertyGroup>
                  <ItemGroup><Compile Include="{{host}}" Link="MainWindow.Ai.cs" /><Reference Include="ChuangJie.Launcher.Core"><HintPath>{{core}}</HintPath></Reference></ItemGroup>
                </Project>
                """);
            File.WriteAllText(Path.Combine(root,"Program.cs"),Probe);
            var info=new ProcessStartInfo("dotnet")
            {
                WorkingDirectory=root,UseShellExecute=false,CreateNoWindow=true,
                RedirectStandardOutput=true,RedirectStandardError=true
            };
            foreach(var arg in new[]{"run","--project",Path.Combine(root,"Probe.csproj"),"--configuration","Release","--","success",root})info.ArgumentList.Add(arg);
            using var child=Process.Start(info)!;
            var stdout=child.StandardOutput.ReadToEndAsync();
            var stderr=child.StandardError.ReadToEndAsync();
            try{await child.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(60));}
            finally{if(!child.HasExited){ProcessRunner.KillOwned(child);await child.WaitForExitAsync();}}
            Test.True(child.ExitCode==0,(await stdout)+" / "+(await stderr));
            Test.True((await stdout).Contains("AI SAVE HOST PASS"));
        }
        finally{Directory.Delete(root,true);}
    }

    private static string FindSource()
    {
        for(var dir=new DirectoryInfo(AppContext.BaseDirectory);dir!=null;dir=dir.Parent)
            if(File.Exists(Path.Combine(dir.FullName,"ChuangJie.Launcher.App","MainWindow.Ai.cs")))return dir.FullName;
        throw new DirectoryNotFoundException("Launcher source not found");
    }

    private const string Probe="""
        using System.Text.Json;
        using ChuangJie.Launcher.Core;
        await ChuangJie.Launcher.App.MainWindow.Check(args[0],args[1]);
        namespace ChuangJie.Launcher.App
        {
            public sealed partial class MainWindow
            {
                readonly ConfigStore store;
                readonly AppSettings settings;
                readonly JsonSerializerOptions uiJson=new(JsonSerializerDefaults.Web);
                readonly List<JsonElement> messages=[];
                MainWindow(ConfigStore store,AppSettings settings){this.store=store;this.settings=settings;}
                static string PayloadString(JsonElement payload,string name,string fallback="")
                    =>payload.TryGetProperty(name,out var value)&&value.ValueKind==JsonValueKind.String?value.GetString()??fallback:fallback;
                void PostUi(object value)=>messages.Add(JsonSerializer.SerializeToElement(value));
                static void Assert(bool value,string label){if(!value)throw new Exception(label);}
                public static async Task Check(string mode,string root)
                {
                    var original=new AiSettings{Configs=[new AiProviderConfig{Id="old",Name="旧配置",ApiBase="https://old.example",Model="old-model",ApiKey="old-key"}],DefaultId="old"};
                    var settings=new AppSettings{Ai=original,Network=new NetworkSettings{ProxyAddress="http://proxy.fixture"}};
                    var request=JsonSerializer.SerializeToElement(new
                    {
                        requestId="save-fixture",
                        configs=new[]{new {id="new",name="新配置",apiBase="https://new.example",model="new-model",apiKey="new-key",timeout=30,maxTokens=2048,temperature=.7,systemPrompt="",enabled=true}},
                        defaultId="new"
                    });
                    if(mode=="success")
                    {
                        var path=Path.Combine(root,"success","settings.json");
                        var host=new MainWindow(new ConfigStore(path),settings);
                        await host.SaveAiConfigsAsync(request);
                        Assert(settings.Ai.DefaultId=="new"&&settings.Ai.Configs.Single().ApiKey=="new-key","successful save did not commit memory");
                        var saved=await new ConfigStore(path).LoadAsync();
                        Assert(saved.Ai.DefaultId=="new"&&saved.Ai.Configs.Single().Name=="新配置","successful save did not persist AI settings");
                        Assert(saved.Network.ProxyAddress=="http://proxy.fixture","successful save dropped unrelated settings");
                        Assert(host.messages.Single().GetProperty("ok").GetBoolean(),"successful save returned an error");
                    }
                    else
                    {
                        var path=Path.Combine(root,"failure");
                        Directory.CreateDirectory(path);
                        var host=new MainWindow(new ConfigStore(path),settings);
                        await host.SaveAiConfigsAsync(request);
                        Assert(settings.Ai.DefaultId=="old"&&settings.Ai.Configs.Single().ApiKey=="old-key","failed save changed memory");
                        Assert(host.messages.Single().GetProperty("ok").GetBoolean()==false,"failed save returned success");
                    }
                    Console.WriteLine("AI SAVE HOST PASS");
                }
            }
        }
        """;
}
