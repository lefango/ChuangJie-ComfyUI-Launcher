using System.Text.Json;
using ChuangJie.Launcher.Core;
namespace ChuangJie.Launcher.Tests;
public static class ComponentCancellationTests
{
    public static IEnumerable<TestCase> Cases=>[new("component real running process cancellation leaves source and configuration usable",Cancel)];
    private sealed class CancellingRunner(ProcessRunner runner,CancellationTokenSource cancellation):IProcessRunner
    {
        public bool Started;
        public Task<CommandResult> RunAsync(CommandSpec c,Action<string>? log=null,CancellationToken ct=default)
        {
            if(c.Arguments.Contains("check"))
            {
                Started=true;cancellation.CancelAfter(TimeSpan.FromSeconds(1));
                c=c with{Arguments=["-I","-c","import time; time.sleep(60)"]};
            }
            return runner.RunAsync(c,log,ct);
        }
    }
    private static async Task Cancel()
    {
        var python=Environment.GetEnvironmentVariable("CHUANGJIE_COMPONENT_TEST_PYTHON");
        if(string.IsNullOrWhiteSpace(python)){Console.WriteLine("SKIP component real process cancellation (explicit Python unset)");return;}
        var root=Test.Fixture("component-real-cancel");var source=Path.Combine(root,"source");var runner=new ProcessRunner();
        (await runner.RunAsync(new(python,["-I","-m","venv",source],root))).EnsureSuccess();
        var p=new EnvironmentProfile{Id="cancel-source",RootPath=root,ComfyPath=root,PythonPath=Path.Combine(source,"Scripts","python.exe"),GitPath="git"};
        var settings=new AppSettings{Profiles=[p],ActiveProfileId=p.Id};var config=Path.Combine(root,"settings.json");var store=new ConfigStore(config);await store.SaveAsync(settings);
        var before=await File.ReadAllTextAsync(config);using var cancellation=new CancellationTokenSource();var controlled=new CancellingRunner(runner,cancellation);
        // A Python transaction with a verified private receipt would require a download. Instead
        // remove a deliberately absent ordinary package: the candidate remains self-contained.
        await Test.ThrowsAsync<OperationCanceledException>(()=>new ComponentEnvironmentService(controlled,root).PrepareAsync(p,"packages",null,new(),"cj-absent-cancel-fixture","uninstall",ct:cancellation.Token));
        Test.True(controlled.Started);Test.Equal(before,await File.ReadAllTextAsync(config));
        (await runner.RunAsync(new(p.PythonPath,["-I","-m","pip","check"],root))).EnsureSuccess();
        await File.WriteAllTextAsync(Path.Combine(root,"cancel-verification.json"),JsonSerializer.Serialize(new{Passed=true,Source=p.PythonPath,ConfigurationUnchanged=true,ActiveProcessCancelled=true}));
        Console.WriteLine("REAL CANCEL VERIFIED "+Path.Combine(root,"cancel-verification.json"));
    }
}
