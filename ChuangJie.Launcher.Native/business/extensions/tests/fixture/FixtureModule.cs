using System.Diagnostics;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Extensions.Fixture;

public sealed record FixtureDetails(string Version, int CommandCount);

public sealed class UnserializableDetails
{
    public string Broken => throw new InvalidOperationException("fixture service serialization failed");
}

public sealed class FixtureModule : ILauncherModule
{
    public string Id => "chuangjie.fixture";

    public void Register(ModuleRegistry registry)
    {
        registry.AddPage(new("fixture.page", "隔离测试扩展", "验证超时、取消与失败处理。"));
        registry.AddService("fixture.version", "0.2.0");
        registry.AddService("fixture.details", new FixtureDetails("0.2.0", 5));
        registry.AddService("fixture.unserializable", new UnserializableDetails());
        registry.AddCommand(new("fixture.wait", "fixture.page", "等待取消", async (context, ct) =>
        {
            context.Log("fixture: waiting");
            try
            {
                await Task.Delay(TimeSpan.FromSeconds(30), ct);
            }
            catch (OperationCanceledException)
            {
                context.Log("fixture: cancelled");
                throw;
            }
            context.Log("fixture: wait finished");
        }));
        registry.AddCommand(new("fixture.block", "fixture.page", "忽略取消", (context, _) =>
        {
            context.Log("fixture: blocking");
            Thread.Sleep(TimeSpan.FromSeconds(30));
            context.Log("fixture: block finished");
            return Task.CompletedTask;
        }));
        registry.AddCommand(new("fixture.fail", "fixture.page", "抛出异常", (context, _) =>
        {
            context.Log("fixture: failing");
            throw new InvalidOperationException("fixture failure");
        }));
        registry.AddCommand(new("fixture.spawn", "fixture.page", "启动子进程", (context, _) =>
        {
            var start = new ProcessStartInfo
            {
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
            };
            if (OperatingSystem.IsWindows())
            {
                start.FileName = "ping.exe";
                start.ArgumentList.Add("-n");
                start.ArgumentList.Add("60");
                start.ArgumentList.Add("127.0.0.1");
            }
            else
            {
                start.FileName = "/bin/sleep";
                start.ArgumentList.Add("60");
            }
            using var child = Process.Start(start)
                ?? throw new InvalidOperationException("fixture child process did not start");
            context.Log($"fixture: child={child.Id}");
            return Task.CompletedTask;
        }));
        registry.AddHook(new("fixture.beforeLaunch", ModuleEvent.BeforeLaunch, (context, ct) =>
        {
            ct.ThrowIfCancellationRequested();
            context.Log($"fixture: beforeLaunch={context.Profile?.Name ?? "null"}");
            return Task.CompletedTask;
        }));
        registry.AddHook(new("fixture.beforeStop", ModuleEvent.BeforeStop, (context, ct) =>
        {
            ct.ThrowIfCancellationRequested();
            context.Log($"fixture: beforeStop={context.Profile?.Name ?? "null"}");
            return Task.CompletedTask;
        }));
        registry.AddArgumentProvider(new("fixture.arguments",
            profile => [$"--fixture=" + profile.Name]));
    }
}

public sealed class BadFixtureModule : ILauncherModule
{
    public string Id => "chuangjie.fixture.bad";

    public void Register(ModuleRegistry registry)
    {
        registry.AddPage(new("fixture.rollback", "不应保留", "注册失败后必须回滚。"));
        registry.AddService("fixture.bad.service", "not-visible");
        throw new InvalidOperationException("fixture registration failed");
    }
}
