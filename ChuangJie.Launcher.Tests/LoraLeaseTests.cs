using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class LoraLeaseTests
{
    public static IEnumerable<TestCase> Cases=>[new("LoRA startup uses a byte lock compatible with the Python bridge",Lease)];
    static async Task Lease()
    {
        var type=typeof(EnvironmentProfile).Assembly.GetType("ChuangJie.Launcher.Core.LoraEnvironmentLease");
        Test.True(type!=null,"Launcher startup must share the offline bridge's environment lock");
        var root=Test.Fixture("lora-start-lease");
        var method=type!.GetMethod("AcquireAsync")!;
        var task=(Task)method.Invoke(null,[root,CancellationToken.None])!;await task;
        var lease=(IDisposable)task.GetType().GetProperty("Result")!.GetValue(task)!;
        Test.True(File.Exists(Path.Combine(root,".chuangjie-lora-environment.lock")));
        lease.Dispose();
        var next=(Task)method.Invoke(null,[root,CancellationToken.None])!;await next;
        ((IDisposable)next.GetType().GetProperty("Result")!.GetValue(next)!).Dispose();
    }
}
