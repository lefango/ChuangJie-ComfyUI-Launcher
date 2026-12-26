using System.Reflection;
using ChuangJie.Launcher.Core;
namespace ChuangJie.Launcher.Tests;
public static class ComponentCacheTests
{
    public static IEnumerable<TestCase> Cases=>[new("component cache persists successful empty results and isolates actual paths and sources",Persist),new("component cache recovers corrupt files without failing page",Corrupt)];
    private static Type CacheType()=>typeof(EnvironmentProfile).Assembly.GetType("ChuangJie.Launcher.Core.ComponentCache")??throw new Exception("组件必须具备独立持久缓存");
    private static Task Persist()
    {
        var t=CacheType();var root=Test.Fixture("component-cache");var p=new EnvironmentProfile{Id="one",ComfyPath=root,PythonPath=Path.Combine(root,"python.exe"),GitPath="git"};
        object Cache()=>Activator.CreateInstance(t,root)!;
        string Key(EnvironmentProfile e,string source)=>(string)t.GetMethod("Identity")!.Invoke(null,[e,new NetworkSettings{PipIndexUrl=source}])!;
        var key=Key(p,"https://pypi.org/simple");
        var page=new ComponentPageState("python",key){HasCatalog=true,Detection=new(){PythonVersion="3.13.11"},DetectedAt=DateTimeOffset.UtcNow,CatalogAt=DateTimeOffset.UtcNow};
        t.GetMethod("Save")!.Invoke(Cache(),[page]);
        ComponentPageState? Load(string k)=>(ComponentPageState?)t.GetMethod("Load")!.Invoke(Cache(),["python",k]);
        Test.True(Load(key)?.HasCatalog==true);Test.Equal(0,Load(key)!.Options.Count);
        Test.True(Load(Key(p with{PythonPath=Path.Combine(root,"other.exe")},"https://pypi.org/simple"))==null);
        Test.True(Load(Key(p,"https://mirror.example/simple"))==null);
        Test.Equal(0,Directory.GetFiles(root,"*.tmp").Length);return Task.CompletedTask;
    }
    private static Task Corrupt()
    {
        var t=CacheType();var root=Test.Fixture("component-corrupt");var cache=Activator.CreateInstance(t,root)!;
        t.GetMethod("Save")!.Invoke(cache,[new ComponentPageState("git","key"){HasCatalog=true}]);
        File.WriteAllText(Directory.GetFiles(root,"*.json").Single(),"{broken");
        Test.True(t.GetMethod("Load")!.Invoke(cache,["git","key"])==null);
        File.WriteAllText(Directory.GetFiles(root,"*.json").Single(),"{\"schema\":1,\"key\":\"key\",\"page\":null}");
        Test.True(t.GetMethod("Load")!.Invoke(cache,["git","key"])==null);return Task.CompletedTask;
    }
}
