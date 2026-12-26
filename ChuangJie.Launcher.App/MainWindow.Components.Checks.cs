using System.IO;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;
public sealed partial class MainWindow
{
    private async Task CheckComponentCacheUiAsync(string directory)
    {
        var originalManager=componentManager;var original=settings.ActiveProfileId;
        var root=Path.Combine(dataRoot,"component-ui-fixture",Guid.NewGuid().ToString("N"));Directory.CreateDirectory(root);
        var first=new EnvironmentProfile{Id="component-ui-first",ComfyPath=root,RootPath=root,PythonPath=Path.Combine(root,"first.exe")};
        var second=first with{Id="component-ui-second",PythonPath=Path.Combine(root,"second.exe")};
        var cache=new ComponentCache(Path.Combine(root,"cache"));var key=ComponentCache.Identity(first,settings.Network);
        foreach(var c in ComponentRefreshCoordinator.Components)
            cache.Save(new(c,key){HasCatalog=true,CatalogAt=DateTimeOffset.UtcNow,Options=c=="packages"?[]:[new("cached-choice","cached-choice","缓存恢复测试","fixture")],
                Detection=new(){PythonPath=first.PythonPath,PythonVersion="3.13.11",Packages=[new("cached-package","1.0")]},DetectedAt=DateTimeOffset.UtcNow});
        var fail=true;
        var hold=new TaskCompletionSource<ComponentDetection>(TaskCreationOptions.RunContinuationsAsynchronously);
        using var manager=new ComponentRefreshCoordinator(cache,(p,ct)=>p.Id==first.Id?hold.Task:
            Task.FromResult(new ComponentDetection{PythonPath=p.PythonPath,PythonVersion="3.13.11",Packages=[]}),
            (c,d,ct)=>fail?Task.FromException<IReadOnlyList<ComponentOption>>(new IOException("fixture-offline")):Task.FromResult<IReadOnlyList<ComponentOption>>([]));
        manager.Changed+=()=>PostUi(new{type="components",profileId=settings.ActiveProfileId,pages=manager.Pages});
        componentManager=manager;settings.Profiles.Add(first);settings.Profiles.Add(second);settings.ActiveProfileId=first.Id;
        try
        {
            PostUiSnapshot();await webView.ExecuteScriptAsync("window.launcherUi.navigate('python')");
            await WaitForUiAsync("document.querySelector('#pythonRows').textContent.includes('cached-choice')");
            await WaitForUiAsync("document.querySelector('#pythonStatus').textContent.includes('后台更新')");
            hold.SetResult(new(){PythonPath=first.PythonPath,PythonVersion="3.13.11",Packages=[new("cached-package","1.0")]});
            await WaitForUiAsync("document.querySelector('#pythonStatus').textContent.includes('fixture-offline')");
            await WaitForUiAsync("document.querySelector('#pythonRows').textContent.includes('cached-choice')");
            foreach(var c in ComponentRefreshCoordinator.Components)
            {
                await webView.ExecuteScriptAsync("window.launcherUi.navigate("+JsonSerializer.Serialize(c)+")");
                await WaitForUiAsync("document.querySelector('#versionTabs').hidden===false && document.querySelector('#tabs .tab.active').textContent==='版本管理'");
            }
            fail=false;manager.Invalidate();await manager.RefreshAsync();
            await webView.ExecuteScriptAsync("window.launcherUi.navigate('python')");
            await WaitForUiAsync("document.querySelector('#pythonRows').textContent.includes('无适用版本')");
            settings.ActiveProfileId=second.Id;PostUiSnapshot();
            await WaitForUiAsync("!document.querySelector('#pythonRows').textContent.includes('cached-choice') && !document.querySelector('#packagesRows').textContent.includes('cached-package')");
            await webView.ExecuteScriptAsync("window.launcherUi.navigate('home')");
            await WaitForUiAsync("document.querySelector('#versionTabs').hidden===true");
            await File.WriteAllTextAsync(Path.Combine(directory,"component-cache-check.json"),JsonSerializer.Serialize(new{
                FixtureOnly=true,CacheImmediate=true,BackgroundLoading=true,OfflinePreservesRows=true,SuccessfulEmpty=true,EnvironmentIsolation=true,SixSubtabs=true,HomeHidesSubtabs=true}));
        }
        finally
        {
            manager.Invalidate();settings.Profiles.Remove(first);settings.Profiles.Remove(second);settings.ActiveProfileId=original;componentManager=originalManager;PostUiSnapshot();
        }
    }
}
