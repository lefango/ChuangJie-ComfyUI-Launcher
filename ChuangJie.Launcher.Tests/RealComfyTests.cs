using System.Net;
using System.Net.Sockets;
using System.Text.Json;
using System.Net.Http.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class RealComfyTests
{
    public static IEnumerable<TestCase> Cases => Environment.GetEnvironmentVariable("CJ_REAL_COMFY") is { Length: > 0 }
        ? [new("integration/real ComfyUI isolated start API stop", Run)] : [];
    private static async Task Run()
    {
        var root=Path.GetFullPath(Environment.GetEnvironmentVariable("CJ_REAL_COMFY")!);
        var expected=Path.GetFullPath(Path.Combine(AppContext.BaseDirectory,"..","..","..","..","host"));
        Test.Equal(expected,root);
        using var listener=new TcpListener(IPAddress.Loopback,0);listener.Start();var port=((IPEndPoint)listener.LocalEndpoint).Port;listener.Stop();
        var p=new EnvironmentProfile{Name="真实 ComfyUI 隔离验收",RootPath=root,ComfyPath=Path.Combine(root,"ComfyUI"),PythonPath=Path.Combine(root,".venv","Scripts","python.exe"),Launch=new(){Device="cpu",Port=port,DisableCustomNodes=true,InputDirectory=Path.Combine(root,"input"),OutputDirectory=Path.Combine(root,"output"),TempDirectory=Path.Combine(root,"temp"),ExtraArguments=["--user-directory",Path.Combine(root,"user"),"--disable-api-nodes","--database-url","sqlite:///:memory:"]}};
        await using var launch=new LaunchService(new ProcessRunner());
        var lines=new List<string>();var sync=new object();launch.Log+=s=>{lock(sync)lines.Add(s);};
        var evidence=new Dictionary<string,object?>{{"Profile",p},{"Isolation","独立源码/venv/端口/输入/输出/user/缓存；基础包只读复用"}};
        try
        {
            await launch.StartAsync(p,new());var pid=launch.Status.ProcessId;Test.True(pid.HasValue);
            using var http=new HttpClient(new HttpClientHandler{UseProxy=false});
            var stats=await http.GetStringAsync(new Uri(launch.Status.Address!,"system_stats"));
            using var parsed=JsonDocument.Parse(stats);Test.True(parsed.RootElement.TryGetProperty("devices",out _));
            File.WriteAllText(Path.Combine(root,"system_stats.json"),stats);
            var nodes=await http.GetStringAsync(new Uri(launch.Status.Address!,"object_info"));
            using var info=JsonDocument.Parse(nodes);Test.True(info.RootElement.EnumerateObject().Any());
            evidence["NodeCount"]=info.RootElement.EnumerateObject().Count();evidence["PID"]=pid;evidence["Port"]=port;
            var homepage=await http.GetAsync(launch.Status.Address!);Test.Equal(HttpStatusCode.OK,homepage.StatusCode);
            var prompt=new Dictionary<string,object>{
                ["1"]=new{class_type="EmptyImage",inputs=new{width=64,height=64,batch_size=1,color=3368601}},
                ["2"]=new{class_type="SaveImage",inputs=new{images=new object[]{"1",0},filename_prefix="chuangjie-isolated-test"}}
            };
            var submitted=await http.PostAsJsonAsync(new Uri(launch.Status.Address!,"prompt"),new{prompt});
            var response=await submitted.Content.ReadAsStringAsync();Test.True(submitted.IsSuccessStatusCode,response);
            using var job=JsonDocument.Parse(response);var id=job.RootElement.GetProperty("prompt_id").GetString()!;
            using var timeout=new CancellationTokenSource(TimeSpan.FromSeconds(60));
            while(true)
            {
                var history=await http.GetStringAsync(new Uri(launch.Status.Address!,"history/"+id),timeout.Token);
                using var historyJson=JsonDocument.Parse(history);
                if(historyJson.RootElement.TryGetProperty(id,out var entry))
                {
                    Test.Equal("success",entry.GetProperty("status").GetProperty("status_str").GetString());
                    var image=entry.GetProperty("outputs").GetProperty("2").GetProperty("images")[0];
                    var output=Path.Combine(root,"output",image.GetProperty("subfolder").GetString()!,image.GetProperty("filename").GetString()!);
                    Test.True(File.Exists(output));Test.True(new FileInfo(output).Length>100);evidence["WorkflowOutput"]=output;
                    File.WriteAllText(Path.Combine(root,"workflow-history.json"),history);break;
                }
                await Task.Delay(200,timeout.Token);
            }
            await launch.StopAsync();Test.Equal(LaunchState.Stopped,launch.Status.State);
            try { _=System.Diagnostics.Process.GetProcessById(pid!.Value);throw new Exception("Owned process still exists"); }catch(ArgumentException){}
            evidence["Passed"]=true;
        }
        catch(Exception ex){evidence["Passed"]=false;evidence["Error"]=ex.ToString();throw;}
        finally
        {
            await launch.StopAsync();lock(sync)File.WriteAllLines(Path.Combine(root,"launch.log"),lines);
            File.WriteAllText(Path.Combine(root,"integration-result.json"),JsonSerializer.Serialize(evidence,new JsonSerializerOptions{WriteIndented=true}));
        }
    }
}
