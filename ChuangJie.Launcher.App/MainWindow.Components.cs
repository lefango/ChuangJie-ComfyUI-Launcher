using System.IO;
using System.Net;
using System.Net.Http;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private ComponentRefreshCoordinator? componentManager;
    private IReadOnlyDictionary<string,ComponentPageState> ComponentPages=>componentManager?.Pages??new Dictionary<string,ComponentPageState>();
    private HttpClient ComponentHttp()
    {
        var handler=new HttpClientHandler();
        if(!string.IsNullOrWhiteSpace(settings.Network.ProxyAddress))handler.Proxy=new WebProxy(settings.Network.ProxyAddress);
        var client=new HttpClient(handler){Timeout=TimeSpan.FromSeconds(35)};
        client.DefaultRequestHeaders.UserAgent.ParseAdd("ChuangJie-Launcher/"+AppVersion);return client;
    }
    private void EnsureComponentContext(EnvironmentProfile? profile)
    {
        componentManager??=CreateComponentManager();
        if(componentManager.Activate(profile,settings.Network)&&profile!=null&&!testing&&!closing&&startupVersionReady)
            Dispatcher.BeginInvoke(new Action(()=>_=componentManager.RefreshAsync(ct:updateLifetime.Token)));
    }
    private ComponentRefreshCoordinator CreateComponentManager()
    {
        var manager=new ComponentRefreshCoordinator(new ComponentCache(Path.Combine(dataRoot,"cache","components")),
            async(p,ct)=>{using var service=new ComponentCatalogService(runner);return await service.DetectAsync(p,ct);},
            async(c,d,ct)=>{using var http=ComponentHttp();using var service=new ComponentCatalogService(runner,http);return await service.GetOptionsAsync(c,d,ct);});
        manager.Changed+=()=>
        {
            void Deliver(){if(!closing)PostUi(new{type="components",profileId=settings.ActiveProfileId,pages=manager.Pages});}
            if(Dispatcher.CheckAccess())Deliver();else Dispatcher.BeginInvoke(new Action(Deliver));
        };
        return manager;
    }
    private Task RefreshComponentPagesAsync(string? component)
    {
        EnsureComponentContext(settings.Profiles.FirstOrDefault(p=>p.Id==settings.ActiveProfileId));
        return componentManager!.RefreshAsync(string.IsNullOrWhiteSpace(component)?null:component,updateLifetime.Token);
    }
    private void InstallComponent(string component,string id)
    {
        RequireProfile();RequireStopped();
        if(component is not ("python" or "torch" or "git"))throw new ArgumentException("组件安装入口无效。");
        if(!ComponentPages.TryGetValue(component,out var page)||!page.HasCatalog)throw new InvalidOperationException("请等待兼容版本列表加载完成。");
        var option=page.Options.SingleOrDefault(o=>o.Id==id)??throw new InvalidDataException("该版本不在当前环境的目录中，请重新加载列表。");
        ChangeComponents(component,option,null,null);
    }
    private void ChangeComponentPackage(string action,string package)
    {
        RequireProfile();RequireStopped();
        if(action is not ("install" or "update" or "uninstall" or "requirements" or "wheel"))throw new ArgumentException("依赖操作无效。");
        ChangeComponents("packages",null,package,action);
    }
    private void ChangeComponents(string component,ComponentOption? option,string? package,string? action)
    {
        var source=Profile with{};var network=settings.Network with{};
        RunUiOperation(async ct=>
        {
            RequireStopped();componentManager?.Invalidate();
            var title=component switch
            {
                "python"=>"安装并切换 Python 环境",
                "torch"=>"安装并切换 PyTorch 组合",
                "git"=>"安装并切换私有 Git",
                _ when package is "xformers" or "llama-cpp-python"=>$"安装 {package}",
                _=>"准备独立依赖环境"
            };
            await WithComponentProgressAsync(title,async(progress,log)=>
            {
                using var http=ComponentHttp();using var catalog=new ComponentCatalogService(runner,http);
                var actual=await catalog.DetectAsync(source,ct);
                if(component=="torch")
                {
                    var compatible=await catalog.GetOptionsAsync(component,actual,ct);
                    option=compatible.SingleOrDefault(x=>x.Id==option!.Id)??throw new InvalidOperationException("当前 Python、平台或驱动不再支持所选 PyTorch 组合，请重新选择。");
                }
                var candidate=await new ComponentEnvironmentService(runner,InstallationRoot,http,nativeDownloads:true)
                    .PrepareAsync(source,component,option,network,package,action,log,progress,ct);
                log("正在检查并切换候选环境");
                _=await catalog.DetectAsync(candidate,ct);
                await new ComponentProfileCommitter(store).CommitAsync(settings,source,candidate,ct);
                AppendLog("组件环境已切换；原环境保留，可使用恢复按钮切回："+source.PythonPath+" / "+source.GitPath);
                CancelListRefreshes();EnsureComponentContext(candidate);PostUiSnapshot();
                _=componentManager!.RefreshAsync(ct:updateLifetime.Token);
                _=ReloadLocalPluginListAsync(candidate);_=RefreshKernelCacheAsync(CancellationToken.None,quiet:true);
            });
        });
    }
    private void RollbackComponents()
    {
        RequireProfile();RequireStopped();var source=Profile with{};
        if(!(settings.PreviousComponents??[]).TryGetValue(source.Id,out var previous))throw new InvalidOperationException("当前环境没有可恢复的组件配置。");
        RunUiOperation(async ct=>
        {
            RequireStopped();
            await WithComponentProgressAsync("恢复上一个组件环境",async(progress,log)=>
            {
                await new ComponentHealthService(runner).ValidateAsync(previous,ct);
                using var catalog=new ComponentCatalogService(runner);_=await catalog.DetectAsync(previous,ct);
                await new ComponentProfileCommitter(store).CommitAsync(settings,source,previous,ct);
                log("已恢复组件环境："+previous.PythonPath+" / "+previous.GitPath);
                CancelListRefreshes();EnsureComponentContext(previous);PostUiSnapshot();await componentManager!.RefreshAsync(ct:updateLifetime.Token);
            });
        });
    }
    private async Task WithComponentProgressAsync(string title,Func<IProgress<DownloadProgress>,Action<string>,Task> action)
    {
        var active=true;var phase="";
        var watch=System.Diagnostics.Stopwatch.StartNew();
        long received=0;long? total=null;string? resource=null;
        double? speed=null;
        void Post(string detail,double? percent=null,double? rate=null,double? remaining=null)
        {
            if(active&&!closing)PostUi(new{type="progress",operation="componentUpdate",title,detail,percent,bytesPerSecond=rate,remainingSeconds=remaining,cancellable=true});
        }
        void ShowPhase(string detail)
        {
            if(phase==detail)return;
            phase=detail;Post(detail);
        }
        var progress=new Progress<DownloadProgress>(d=>
        {
            if(!active||closing)return;
            if(d.ResourceId!=resource||d.Total!=total||d.Received<received)
            {resource=d.ResourceId;total=d.Total;received=d.Received;speed=null;watch.Restart();}
            if(d.Total is >0 && d.Received>=d.Total.Value)
            {ShowPhase("当前文件下载完成，正在处理依赖");return;}
            if(watch.Elapsed.TotalSeconds>=0.5)
            {speed=Math.Max(0,d.Received-received)/watch.Elapsed.TotalSeconds;received=d.Received;watch.Restart();}
            phase="正在下载环境组件";
            Post(phase,d.Percent,speed,speed is >0&&d.Total.HasValue?(d.Total.Value-d.Received)/speed.Value:null);
        });
        IProgress<string> stages=new Progress<string>(ShowPhase);
        void Log(string line)
        {
            AppendLog(line);
            var stage=line switch
            {
                _ when line.StartsWith("Installing collected packages:",StringComparison.Ordinal)=>"正在将软件包安装到候选环境",
                _ when line.StartsWith("Building wheel for ",StringComparison.Ordinal)=>"正在构建依赖的 Wheel",
                _ when line.StartsWith("Installing build dependencies",StringComparison.Ordinal)=>"正在安装构建依赖",
                _ when line.StartsWith("Preparing metadata",StringComparison.Ordinal)=>"正在解析软件包元数据",
                _ when line.StartsWith("正在",StringComparison.Ordinal)=>line.Length>96?line[..96]:line,
                _=>null
            };
            if(stage!=null)stages.Report(stage);
        }
        ShowPhase("正在检测并准备独立环境");
        try{await action(progress,Log);}
        finally{active=false;PostUi(new{type="progressDone",operation="componentUpdate"});}
    }
}
