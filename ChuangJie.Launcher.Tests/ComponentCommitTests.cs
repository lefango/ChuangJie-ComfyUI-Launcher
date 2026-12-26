using ChuangJie.Launcher.Core;
namespace ChuangJie.Launcher.Tests;
public static class ComponentCommitTests
{
    public static IEnumerable<TestCase> Cases=>[new("component commit disk failure leaves active configuration untouched",Failure),new("component commit stores recovery profile and real path across restart",Success)];
    private static dynamic Create(ConfigStore store)=>Activator.CreateInstance(typeof(EnvironmentProfile).Assembly.GetType("ChuangJie.Launcher.Core.ComponentProfileCommitter")??throw new Exception("缺少原子环境切换"),store)!;
    private static async Task Failure()
    {
        var root=Test.Fixture("commit-failure");var blocker=Path.Combine(root,"blocked");File.WriteAllText(blocker,"file");
        var p=new EnvironmentProfile{Id="one",PythonPath="original"};var settings=new AppSettings{Profiles=[p],ActiveProfileId=p.Id};
        dynamic c=Create(new ConfigStore(Path.Combine(blocker,"config.json")));
        await Test.ThrowsAsync<IOException>(async()=>await c.CommitAsync(settings,p,p with{PythonPath="new"},CancellationToken.None));
        Test.Equal("original",settings.Profiles.Single().PythonPath);Test.Equal(0,settings.PreviousComponents.Count);
    }
    private static async Task Success()
    {
        var root=Test.Fixture("commit-success");var store=new ConfigStore(Path.Combine(root,"config.json"));var p=new EnvironmentProfile{Id="one",PythonPath="original"};var settings=new AppSettings{Profiles=[p],ActiveProfileId=p.Id};
        dynamic c=Create(store);await c.CommitAsync(settings,p,p with{PythonPath="new"},CancellationToken.None);
        Test.Equal("new",settings.Profiles.Single().PythonPath);Test.Equal("original",settings.PreviousComponents[p.Id].PythonPath);
        var restart=await store.LoadAsync();Test.Equal("new",restart.Profiles.Single().PythonPath);Test.Equal("original",restart.PreviousComponents[p.Id].PythonPath);
    }
}
