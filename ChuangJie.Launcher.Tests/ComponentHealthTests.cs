using ChuangJie.Launcher.Core;
namespace ChuangJie.Launcher.Tests;
public static class ComponentHealthTests
{
    public static IEnumerable<TestCase> Cases=>[new("component recovery validates pip torch and actual Git before committing",Health)];
    private sealed class Runner:IProcessRunner
    {
        public readonly List<CommandSpec> Seen=[];public bool Fail;
        public Task<CommandResult> RunAsync(CommandSpec c,Action<string>? log=null,CancellationToken ct=default)
        {ct.ThrowIfCancellationRequested();Seen.Add(c);return Task.FromResult(new CommandResult(Fail?1:0,"ok",Fail?"broken DLL":""));}
    }
    private static async Task Health()
    {
        var type=typeof(EnvironmentProfile).Assembly.GetType("ChuangJie.Launcher.Core.ComponentHealthService")??throw new Exception("恢复前必须校验完整组件环境");
        var runner=new Runner();dynamic service=Activator.CreateInstance(type,runner)!;
        var p=new EnvironmentProfile{PythonPath="isolated.exe",GitPath="private-git.exe",ComfyPath=Test.Fixture("recovery-health")};
        runner.Fail=true;await Test.ThrowsAsync<InvalidOperationException>(async()=>await service.ValidateAsync(p,CancellationToken.None));
        runner.Fail=false;runner.Seen.Clear();await service.ValidateAsync(p,CancellationToken.None);
        Test.True(runner.Seen.Any(c=>c.Arguments.Contains("check")));Test.True(runner.Seen.Any(c=>c.Arguments.Contains("--version")&&c.FileName=="private-git.exe"));
        Test.True(runner.Seen.Any(c=>c.Arguments.Any(a=>a.Contains("import torch, torchvision, torchaudio"))));
        runner.Seen.Clear();p.Launch.Device="cpu";await service.ValidateAsync(p,CancellationToken.None);
        Test.True(runner.Seen.Any(c=>c.Arguments.Contains("cpu")),"CPU recovery must pass its actual device policy to the Python health probe");
    }
}
