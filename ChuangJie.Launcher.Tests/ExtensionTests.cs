using ChuangJie.Launcher.Core;
namespace ChuangJie.Launcher.Tests;
public static class ExtensionTests
{
    public static IEnumerable<TestCase> Cases => [new("extensions/registered command executes and duplicate rejected",Run),new("extensions/launch hooks arguments and services",Hooks),new("extensions/sample DLL loads and executes",Sample)];
    private static async Task Sample()
    {
        var source = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory,"..","..","..","..",".."));
        var dll = Path.Combine(source,".runtime","bin","ChuangJie.Launcher.SampleExtension","Release","net10.0","ChuangJie.Launcher.SampleExtension.dll");
        var assembly = System.Reflection.Assembly.LoadFrom(dll);
        var type = assembly.GetTypes().Single(x=>!x.IsAbstract&&typeof(ILauncherModule).IsAssignableFrom(x));
        var registry = new ModuleRegistry(); ((ILauncherModule)Activator.CreateInstance(type)!).Register(registry);
        var lines = new List<string>(); var context = new ModuleContext(null,Test.Fixture("sample"),lines.Add){Services=registry.Services};
        await registry.Commands.Single().Execute(context,CancellationToken.None);
        Test.True(lines.Single().Contains("尚未选择环境"));
        Test.Equal("0.1.0",(string)registry.Services["sample.version"]);
        Test.Equal("sample.environment",registry.Pages.Single().Id);
    }
    private static async Task Hooks()
    {
        var registry=new ModuleRegistry();var called=false;
        registry.AddArgumentProvider(new("sample.arguments",_=>["--deterministic"]));
        registry.AddHook(new("sample.before",ModuleEvent.BeforeLaunch,(_,_)=>{called=true;return Task.CompletedTask;}));
        registry.AddService("sample.service",new object());
        Test.True(registry.Services.ContainsKey("sample.service"));
        Test.Equal("--deterministic",registry.ArgumentProviders.Single().Arguments(new())[0]);
        await registry.Hooks.Single().Execute(new(null,Test.Fixture("hooks"),_=>{}),CancellationToken.None);Test.True(called);
    }
    private static async Task Run()
    {
        var registry=new ModuleRegistry();var called=false;
        registry.AddPage(new("sample","示例","扩展示例"));
        registry.AddCommand(new("sample.run","sample","执行示例",(_,_)=>{called=true;return Task.CompletedTask;}));
        await registry.Commands.Single().Execute(new(null,Test.Fixture("extension"),_=>{}),CancellationToken.None);Test.True(called);
        try{registry.AddPage(new("sample","重复",""));throw new Exception("Duplicate allowed");}catch(ArgumentException){}
    }
}
