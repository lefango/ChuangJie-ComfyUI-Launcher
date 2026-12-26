using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class PluginListCacheTests
{
    public static IEnumerable<TestCase> Cases => [new("plugin cache persists across restarts and isolates environment paths",Persist),
        new("plugin scan distinguishes empty custom nodes from an unavailable environment",ScanUnavailable)];
    private static async Task ScanUnavailable()
    {
        var root=Test.Fixture("plugin-scan-unavailable");
        var service=new PluginService(new ProcessRunner());
        var profile=new EnvironmentProfile{ComfyPath=root};
        Test.Equal(0,(await service.ListAsync(profile)).Count);
        await Test.ThrowsAsync<IOException>(()=>service.ListAsync(profile with{ComfyPath=Path.Combine(root,"disconnected")}));
        File.WriteAllText(Path.Combine(root,"custom_nodes"),"not a directory");
        await Test.ThrowsAsync<IOException>(()=>service.ListAsync(profile));
    }
    private static Task Persist()
    {
        var type=typeof(LauncherPaths).Assembly.GetType("ChuangJie.Launcher.Core.PluginListCache");
        Test.True(type!=null,"插件列表必须有按环境保存的持久缓存");
        var directory=Test.Fixture("plugin-list-cache");
        var profile=new EnvironmentProfile{Id="one",ComfyPath=Path.Combine(directory,"ComfyUI")};
        object Create()=>Activator.CreateInstance(type!,directory)!;
        IReadOnlyList<PluginInfo> Load(object cache,EnvironmentProfile p)=>(IReadOnlyList<PluginInfo>)type!.GetMethod("Load")!.Invoke(cache,[p])!;
        void Save(object cache,IReadOnlyList<PluginInfo> items)=>type!.GetMethod("Save")!.Invoke(cache,[profile,items]);
        var cache=Create();Test.Equal(0,Load(cache,profile).Count);
        PluginInfo plugin=new("Example",Path.Combine(profile.ComfyPath,"custom_nodes","Example"),true,true,"https://github.com/example/plugin");
        Save(cache,new[]{plugin});
        Test.Equal(plugin,Load(Create(),profile).Single());
        Test.Equal(0,Load(cache,profile with{Id="two"}).Count);
        Test.Equal(0,Load(cache,profile with{ComfyPath=Path.Combine(directory,"other")}).Count);
        File.WriteAllText(Directory.GetFiles(directory,"*.json").Single(),"broken json");
        Test.Equal(0,Load(cache,profile).Count);
        Save(cache,new[]{plugin});Save(cache,Array.Empty<PluginInfo>());
        Test.Equal(0,Load(Create(),profile).Count);
        Test.Equal(0,Directory.GetFiles(directory,"*.tmp").Length);
        return Task.CompletedTask;
    }
}
