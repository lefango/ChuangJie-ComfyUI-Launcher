using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.SampleExtension;

public sealed class SampleModule : ILauncherModule
{
    public string Id => "chuangjie.sample";
    public void Register(ModuleRegistry registry)
    {
        registry.AddPage(new("sample.environment", "环境信息示例", "演示扩展页面、命令、服务及启动事件。"));
        registry.AddService("sample.version", "0.1.0");
        registry.AddCommand(new("sample.inspect", "sample.environment", "在控制台显示当前环境", (context, ct) =>
        {
            ct.ThrowIfCancellationRequested();
            context.Log(context.Profile is { } profile ? $"示例扩展：{profile.Name}\nComfyUI：{profile.ComfyPath}" : "示例扩展：尚未选择环境");
            return Task.CompletedTask;
        }));
        registry.AddHook(new("sample.ready", ModuleEvent.AfterReady, (context, ct) =>
        {
            ct.ThrowIfCancellationRequested(); context.Log("示例扩展：ComfyUI 服务已就绪。"); return Task.CompletedTask;
        }));
        registry.AddArgumentProvider(new("sample.arguments", _ => Array.Empty<string>()));
    }
}
