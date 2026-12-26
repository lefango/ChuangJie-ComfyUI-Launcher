using ChuangJie.Launcher.Core;
namespace ChuangJie.Launcher.Tests;
public static class ComponentRefreshTests
{
    public static IEnumerable<TestCase> Cases=>[new("component refresh failure preserves cached versions and successful empty replaces them",Failure),new("component refresh old environment cannot overwrite new environment",Race),new("component refresh cancelled older generation cannot replace new result or disk cache",Generation)];
    private static Type T()=>typeof(EnvironmentProfile).Assembly.GetType("ChuangJie.Launcher.Core.ComponentRefreshCoordinator")??throw new Exception("缺少组件自动刷新协调器");
    private static dynamic Make(string dir,Func<EnvironmentProfile,CancellationToken,Task<ComponentDetection>> detect,Func<string,ComponentDetection,CancellationToken,Task<IReadOnlyList<ComponentOption>>> options)=>Activator.CreateInstance(T(),new ComponentCache(dir),detect,options)!;
    private static async Task Failure()
    {
        bool fail=false,empty=false;var directory=Test.Fixture("refresh-failure");var profile=new EnvironmentProfile{PythonPath="one.exe"};var version="3.13";
        dynamic c=Make(directory,(p,ct)=>Task.FromResult(new ComponentDetection{PythonPath=p.PythonPath,PythonVersion=version}),(s,d,ct)=>fail?Task.FromException<IReadOnlyList<ComponentOption>>(new IOException("offline")):Task.FromResult<IReadOnlyList<ComponentOption>>(empty?[]:[new("one","1","","official")]));
        c.Activate(profile,new NetworkSettings());await c.RefreshAsync("python",CancellationToken.None);
        Test.Equal(1,((IReadOnlyDictionary<string,ComponentPageState>)c.Pages)["python"].Options.Count);
        fail=true;version="3.13.17";await c.RefreshAsync("python",CancellationToken.None);var page=((IReadOnlyDictionary<string,ComponentPageState>)c.Pages)["python"];
        Test.Equal(1,page.Options.Count);Test.True(page.Error!.Contains("offline"));
        var persisted=new ComponentCache(directory).Load("python",ComponentCache.Identity(profile,new NetworkSettings()));
        Test.Equal("3.13.17",persisted!.Detection!.PythonVersion);Test.Equal(1,persisted.Options.Count);
        fail=false;empty=true;await c.RefreshAsync("python",CancellationToken.None);page=((IReadOnlyDictionary<string,ComponentPageState>)c.Pages)["python"];
        Test.True(page.HasCatalog);Test.Equal(0,page.Options.Count);Test.True(page.Error==null);c.Dispose();
    }
    private static async Task Race()
    {
        var old=new TaskCompletionSource<ComponentDetection>(TaskCreationOptions.RunContinuationsAsynchronously);
        dynamic c=Make(Test.Fixture("refresh-race"),(p,ct)=>p.Id=="old"?old.Task:Task.FromResult(new ComponentDetection{PythonVersion="new"}),(s,d,ct)=>Task.FromResult<IReadOnlyList<ComponentOption>>([new(d.PythonVersion,d.PythonVersion,"","")]));
        c.Activate(new EnvironmentProfile{Id="old",PythonPath="old.exe"},new NetworkSettings());Task early=c.RefreshAsync("python",CancellationToken.None);
        c.Activate(new EnvironmentProfile{Id="new",PythonPath="new.exe"},new NetworkSettings());await c.RefreshAsync("python",CancellationToken.None);
        old.SetResult(new(){PythonVersion="old"});await early;
        Test.Equal("new",((IReadOnlyDictionary<string,ComponentPageState>)c.Pages)["python"].Options.Single().Version);c.Dispose();
    }
    private static async Task Generation()
    {
        var held=new TaskCompletionSource<ComponentDetection>(TaskCreationOptions.RunContinuationsAsynchronously);var count=0;
        var root=Test.Fixture("refresh-generation");var profile=new EnvironmentProfile{Id="same",PythonPath="same.exe"};
        dynamic c=Make(root,(p,ct)=>++count==1?held.Task:Task.FromResult(new ComponentDetection{PythonVersion="new"}),
            (s,d,ct)=>Task.FromResult<IReadOnlyList<ComponentOption>>([new(d.PythonVersion,d.PythonVersion,"","")]));
        c.Activate(profile,new NetworkSettings());Task early=c.RefreshAsync("python",CancellationToken.None);c.Invalidate();
        await c.RefreshAsync("python",CancellationToken.None);held.SetResult(new(){PythonVersion="old"});await early;
        Test.Equal("new",((IReadOnlyDictionary<string,ComponentPageState>)c.Pages)["python"].Options.Single().Version);
        Test.Equal("new",new ComponentCache(root).Load("python",ComponentCache.Identity(profile,new()))!.Options.Single().Version);
        using var cancelled=new CancellationTokenSource();cancelled.Cancel();await c.RefreshAsync("python",cancelled.Token);
        Test.Equal("new",((IReadOnlyDictionary<string,ComponentPageState>)c.Pages)["python"].Options.Single().Version);c.Dispose();
    }
}
