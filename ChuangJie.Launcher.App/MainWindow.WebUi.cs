using System.Diagnostics;
using System.IO;
using System.Net.Http;
using System.Text.Json;
using System.Windows;
using Microsoft.Web.WebView2.Core;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private const string UiHostName="launcher.local";
    private readonly JsonSerializerOptions uiJson=new(JsonSerializerDefaults.Web);
    private StableVersionCatalog? stableCatalog;
    private IReadOnlyList<GitReference> uiVersions=[];
    private IReadOnlyList<PluginInfo> uiPlugins=[];
    private string? uiPluginProfileKey;
    private PluginListCache PluginCache=>new(Path.Combine(dataRoot,"cache","plugins"));
    private void LoadPluginList(EnvironmentProfile? profile)
    {
        var key=profile==null?null:profile.Id+"|"+Path.GetFullPath(profile.ComfyPath);
        if(key==uiPluginProfileKey)return;
        uiPluginProfileKey=key;uiPlugins=profile==null?[]:PluginCache.Load(profile);
    }
    private void RememberPlugins(EnvironmentProfile profile,IReadOnlyList<PluginInfo> plugins)
    {
        uiPluginProfileKey=profile.Id+"|"+Path.GetFullPath(profile.ComfyPath);uiPlugins=plugins;
        try{PluginCache.Save(profile,plugins);}
        catch(Exception ex)when(ex is IOException or UnauthorizedAccessException)
        {AppendLog("插件列表缓存写入失败，当前列表仍可使用："+ex.Message);}
    }
    private IReadOnlyList<PythonPackage> uiPackages=[];
    private IReadOnlyList<DiagnosticItem> uiDiagnostics=[];
    private string? switchingPlugin;
    private bool webUiReady;
    private readonly TaskCompletionSource<bool> webUiNavigation=new(TaskCreationOptions.RunContinuationsAsynchronously);
    private StableVersionCatalog StableCatalog=>stableCatalog??=new(runner,LauncherPaths.KernelCacheRoot(dataRoot),settings.Network);

    private async Task InitializeWebUiAsync()
    {
        try
        {
            var uiDirectory=Path.Combine(AppContext.BaseDirectory,"ui");
            if(!File.Exists(Path.Combine(uiDirectory,"index.html")))throw new FileNotFoundException("启动器 HTML 界面文件缺失。",Path.Combine(uiDirectory,"index.html"));
            Directory.CreateDirectory(Path.Combine(dataRoot,"webview2"));
            var environment=await CoreWebView2Environment.CreateAsync(userDataFolder:Path.Combine(dataRoot,"webview2"));
            await webView.EnsureCoreWebView2Async(environment);
            var core=webView.CoreWebView2;
            core.SetVirtualHostNameToFolderMapping(UiHostName,uiDirectory,CoreWebView2HostResourceAccessKind.Allow);
            core.SetVirtualHostNameToFolderMapping(MaterialLibraryService.ImageHost,MaterialLibrary.RootPath,CoreWebView2HostResourceAccessKind.DenyCors);
            core.AddWebResourceRequestedFilter($"https://{MaterialOutputService.ImageHost}/*", CoreWebView2WebResourceContext.All);
            core.WebResourceRequested+=OnOutputImageRequested;
            core.Settings.AreDefaultContextMenusEnabled=false;
            core.Settings.AreDevToolsEnabled=false;
            core.Settings.IsStatusBarEnabled=false;
            // The persisted host setting wins over browser storage before any module or paint.
            await core.AddScriptToExecuteOnDocumentCreatedAsync(
                "window.launcherInitialTheme="+JsonSerializer.Serialize(LauncherTheme.UiName(settings.Theme))+";"+
                "(()=>{const apply=()=>{if(!document.documentElement)return;"+
                "document.documentElement.dataset.theme=window.launcherInitialTheme;"+
                "document.documentElement.classList.toggle('dark',window.launcherInitialTheme!=='light');return true;};"+
                "if(!apply()){const observer=new MutationObserver(()=>{if(apply())observer.disconnect();});"+
                "observer.observe(document,{childList:true,subtree:true});}})();");
            if(testing)await core.AddScriptToExecuteOnDocumentCreatedAsync(ReactHostDiagnosticsScript);
            // Must be enabled before navigation for CSS app-region to work.
            try
            {
                if(testing&&SimulateLegacyWindowRegions)throw new NotImplementedException("Simulated older WebView2 without non-client regions.");
                core.Settings.IsNonClientRegionSupportEnabled=true;
            }
            catch(Exception ex)when(ex is NotImplementedException or InvalidCastException||ex.HResult==unchecked((int)0x80004002))
            {
                // Older runtimes still get reliable OS-owned dragging/resizing.
                nativeWindowFrameFallback=true;
                System.Windows.Shell.WindowChrome.SetWindowChrome(this,null);
                WindowStyle=WindowStyle.SingleBorderWindow;
                webView.Margin=new Thickness(0);
                await core.AddScriptToExecuteOnDocumentCreatedAsync("window.launcherNativeWindowFrame = true;");
                AppendLog("当前 WebView2 不支持自定义标题栏，已使用 Windows 系统标题栏；更新 WebView2 后可恢复自定义标题栏。");
            }
            core.NavigationStarting+=OnUiNavigationStarting;
            core.NewWindowRequested+=OnUiNewWindowRequested;
            core.PermissionRequested+=OnWebViewPermissionRequested;
            try
            {
                core.AddWebResourceRequestedFilter("http://127.0.0.1/*",CoreWebView2WebResourceContext.Document,CoreWebView2WebResourceRequestSourceKinds.Document);
                core.AddWebResourceRequestedFilter("http://127.0.0.1:*/*",CoreWebView2WebResourceContext.Document,CoreWebView2WebResourceRequestSourceKinds.Document);
                core.WebResourceRequested+=OnCanvasDocumentRequested;
            }
            catch(NotImplementedException){AppendLog("当前 WebView2 版本较旧，请更新运行时以支持内置画布。");}
            core.WebMessageReceived+=OnUiWebMessageReceived;
            webView.NavigationCompleted+=(_,e)=>
            {
                if(!e.IsSuccess){var error=new InvalidOperationException("HTML 界面载入失败："+e.WebErrorStatus);webUiNavigation.TrySetException(error);SetStatus(error.Message);return;}
                webUiReady=true;
                webUiNavigation.TrySetResult(true);
                PostUiSnapshot();
                if(!testing)_=RefreshKernelCacheAsync(CancellationToken.None,quiet:true);
            };
            webView.Source=new Uri($"https://{UiHostName}/index.html");
        }
        catch(Exception ex){webUiNavigation.TrySetException(ex);ReportError(new InvalidOperationException("无法启动 HTML 界面："+ex.Message,ex));}
    }

    private void OnUiNavigationStarting(object? sender,CoreWebView2NavigationStartingEventArgs e)
    {
        if(LauncherUiMessageParser.IsTrustedSource(e.Uri))return;
        e.Cancel=true;
        if(Uri.TryCreate(e.Uri,UriKind.Absolute,out var uri)&&uri.Scheme is "http" or "https")Open(uri.AbsoluteUri);
    }

    private Uri? ActiveCanvasAddress => testing ? canvasPermissionTestAddress :
        launcher.Status.State==LaunchState.Running ? launcher.Status.Address : null;
    // ComfyUI rejects the cross-site frame navigation with an empty 403. Fetch only
    // its exact active loopback homepage through the host and keep the frame on its
    // original ComfyUI origin for modules, API and WebSocket requests.
    private async void OnCanvasDocumentRequested(object? sender,CoreWebView2WebResourceRequestedEventArgs e)
    {
        var address=ActiveCanvasAddress;
        var core=sender as CoreWebView2;
        if(core is null ||
            address is not { Scheme:"http",Host:"127.0.0.1",PathAndQuery:"/",UserInfo:"" }
            || e.Request.Method!="GET" || e.Request.Uri!=address.AbsoluteUri)
            return;

        using var deferral=e.GetDeferral();
        try
        {
            using var client=new HttpClient(new HttpClientHandler { UseProxy=false,UseCookies=false,AllowAutoRedirect=false })
            {
                Timeout=TimeSpan.FromSeconds(10),MaxResponseContentBufferSize=4*1024*1024
            };
            using var response=await client.GetAsync(address);
            if(response.StatusCode!=System.Net.HttpStatusCode.OK || response.Content.Headers.ContentType?.MediaType!="text/html")return;
            var html=await response.Content.ReadAsByteArrayAsync();
            if(closing || ActiveCanvasAddress!=address)return;
            var headers=$"Content-Type: {response.Content.Headers.ContentType}\r\nCache-Control: no-store\r\n";
            foreach(var name in new[]{"Content-Security-Policy","X-Frame-Options","Referrer-Policy","Permissions-Policy","Cross-Origin-Embedder-Policy","Cross-Origin-Resource-Policy"})
                if(response.Headers.TryGetValues(name,out var values))
                    foreach(var value in values)headers+=$"{name}: {value}\r\n";
            e.Response=core.Environment.CreateWebResourceResponse(new MemoryStream(html,false),200,"OK",headers);
        }
        catch(Exception ex){if(!closing)AppendLog("读取本机 ComfyUI 画布首页失败："+ex.Message);}
    }

    private void OnWebViewPermissionRequested(object? sender,CoreWebView2PermissionRequestedEventArgs e)
    {
        var address=ActiveCanvasAddress;
        if(e.PermissionKind==CoreWebView2PermissionKind.LoopbackNetwork)e.SavesInProfile=false;
        e.State=e.PermissionKind==CoreWebView2PermissionKind.LoopbackNetwork
            &&ComfyCanvasPermissionPolicy.AllowsLoopbackNetwork(e.Uri,address,LauncherUiMessageParser.IsTrustedSource(e.Uri))
            ?CoreWebView2PermissionState.Allow
            :CoreWebView2PermissionState.Deny;
    }

    private void OnUiNewWindowRequested(object? sender,CoreWebView2NewWindowRequestedEventArgs e)
    {
        e.Handled=true;
        if(Uri.TryCreate(e.Uri,UriKind.Absolute,out var uri)&&uri.Scheme is "http" or "https")Open(uri.AbsoluteUri);
    }

    private async void OnUiWebMessageReceived(object? sender,CoreWebView2WebMessageReceivedEventArgs e)
    {
        if(!LauncherUiMessageParser.IsTrustedSource(e.Source))return;
        string? editId=null;
        try
        {
            var message=LauncherUiMessageParser.Parse(e.WebMessageAsJson);
            if(message.Payload.TryGetProperty("editId",out var edit)&&edit.ValueKind==JsonValueKind.String)editId=edit.GetString();
            if(message.Command=="models.move")
            {
                var paths=e.AdditionalObjects.OfType<CoreWebView2File>().Select(file=>file.Path).ToArray();
                await MoveDroppedModelsAsync(message.Payload,paths);
                return;
            }
            if(message.Command=="tela.importAsset")
            {
                var paths=e.AdditionalObjects.OfType<CoreWebView2File>().Select(file=>file.Path).ToArray();
                await ImportTelaAssetsAsync(paths);
                return;
            }
            await DispatchUiCommandAsync(message.Command,message.Payload);
        }
        catch(OperationCanceledException){SetStatus("任务已取消");}
        catch(Exception ex){if(editId!=null)PostUi(new{type="settingRejected",editId});ReportWebUiError(ex);}
    }

    private void ReportWebUiError(Exception ex)
    {
        ReportError(ex);
        PostUi(new{type="toast",message=status.Text});
    }

    private void PostUi(object message)
    {
        if(webUiReady&&webView.CoreWebView2!=null)
            webView.CoreWebView2.PostWebMessageAsJson(JsonSerializer.Serialize(message,uiJson));
    }

    private void RunUiScript(string script)
    {
        if(webUiReady&&webView.CoreWebView2!=null)_=webView.ExecuteScriptAsync(script);
    }

    private void SetStatus(string message,bool logged=false)
    {
        var text=message.AsSpan().Trim();
        var lineEnd=text.IndexOfAny("\r\n\u0085\u2028\u2029");
        var length=Math.Min(lineEnd<0?text.Length:lineEnd,96);
        if(length>0&&length<text.Length&&char.IsHighSurrogate(text[length-1]))length--;
        var summary=text[..length].TrimEnd().ToString();
        if(length<text.Length)summary+=logged?"…（详见控制台）":"…";
        status.Text=summary;
        PostUi(new{type="status",message=summary,running=launcher.Status.State==LaunchState.Running,launchState=launcher.Status.State.ToString(),taskBusy=busy,
            comfyAddress=launcher.Status.State==LaunchState.Running?launcher.Status.Address?.ToString():null});
    }

    private void PostUiSnapshot()
    {
        var profile=settings.Profiles.FirstOrDefault(x=>x.Id==settings.ActiveProfileId);
        EnsureComponentContext(profile);
        LoadPluginList(profile);
        if(profile!=null)uiVersions=StableCatalog.LoadCached(profile);
        var state=new
        {
            appVersion=AppVersion,
            launcherUpdate=new{message=updateMessage,busy=updateBusy||updateInstalling},
            theme=LauncherTheme.UiName(settings.Theme),
            status=status.Text,
            running=launcher.Status.State==LaunchState.Running,
            launchState=launcher.Status.State.ToString(),
            comfyAddress=launcher.Status.State==LaunchState.Running?launcher.Status.Address?.ToString():null,
            taskBusy=busy,
            currentProfileId=settings.ActiveProfileId,
            profiles=settings.Profiles.Select(x=>new{id=x.Id,name=x.Name,rootPath=x.RootPath,comfyPath=x.ComfyPath,pythonPath=x.PythonPath,gitPath=x.GitPath}).ToArray(),
            environment=profile==null?null:new{id=profile.Id,name=profile.Name,rootPath=profile.RootPath,comfyPath=profile.ComfyPath,pythonPath=profile.PythonPath,gitPath=profile.GitPath},
            launch=profile?.Launch??new LaunchOptions(),
            settings=new{autoOpenBrowser=settings.AutoOpenBrowser,autoUpdatePlugins=settings.AutoUpdatePlugins,browserPath=settings.BrowserPath,
                launchDestination=settings.LaunchDestination=="browser"?"browser":"canvas",network=settings.Network},
            tela=TelaSnapshot(),
            versions=KernelVersions,
            mirrors=MirrorRoutes.Catalog.ToDictionary(x=>x.Key,x=>new{choice=MirrorRoutes.Choice(settings.Network,x.Key),sources=x.Value.Select(s=>new{s.Key,s.Name})}),
            plugins=uiPlugins,
            packages=uiPackages,
            componentPages=ComponentPages,
            attention=AttentionSnapshot(profile),
            canRollbackComponents=profile!=null&&(settings.PreviousComponents??[]).ContainsKey(profile.Id),
            diagnostics=uiDiagnostics,
            logs=lines,
            requiredPluginName=PluginService.RequiredPluginName,
            extensions=modules.Pages.Select(p=>new{id=p.Id,title=p.Title,description=p.Description,commands=modules.Commands.Where(c=>c.PageId==p.Id).Select(c=>new{id=c.Id,title=c.Title}).ToArray()}).ToArray()
        };
        PostUi(new{type="snapshot",state});
    }

    private void ReportDependencyProgress(DependencyInstallProgress item)
    {
        var session=Volatile.Read(ref taskCancellation);
        if(session is null || Dispatcher.HasShutdownStarted)return;
        void Deliver()
        {
            if(!closing && busy && ReferenceEquals(session,taskCancellation) && !session.IsCancellationRequested)
                PostProgress(item);
        }
        if(Dispatcher.CheckAccess())Deliver();
        else Dispatcher.BeginInvoke(new Action(Deliver));
    }

    private void PostProgress(DependencyInstallProgress item)
        =>PostUi(new{type="progress",detail=item.Detail,percent=item.Percent,
            bytesPerSecond=item.BytesPerSecond,remainingSeconds=item.RemainingSeconds});

    private static string PayloadString(JsonElement payload,string name,string fallback="")
        =>payload.TryGetProperty(name,out var value)&&value.ValueKind==JsonValueKind.String?value.GetString()??fallback:fallback;

    private static bool PayloadBool(JsonElement payload,string name,bool fallback=false)
        =>payload.TryGetProperty(name,out var value)&&value.ValueKind is JsonValueKind.True or JsonValueKind.False?value.GetBoolean():fallback;

    private static int PayloadInt(JsonElement payload,string name,int fallback)
        =>payload.TryGetProperty(name,out var value)&&value.TryGetInt32(out var result)?result:fallback;

    private void RequireProfile()
    {
        if(settings.Profiles.Count==0)throw new InvalidOperationException("请先在“环境维护”中添加 ComfyUI 环境。");
        _=Profile;
    }

    public async Task WriteUiRenderEvidenceAsync(string directory,int width,int height)
    {
        await webUiNavigation.Task.WaitAsync(TimeSpan.FromSeconds(30));
        Directory.CreateDirectory(directory);
        if(await webView.ExecuteScriptAsync("!!document.querySelector('script[type=module]')") == "true")
        {
            await WaitForUiAsync("window.launcherUi?.version === 'react-v3'");
            await WriteReactUiRenderEvidenceAsync(directory,width,height);
            return;
        }
        await WriteWindowFrameEvidenceAsync(directory);
        var lightDirectory=Path.Combine(directory,"light");Directory.CreateDirectory(lightDirectory);
        var records=new List<object>();
        await CheckLauncherUpdateUiAsync();
        await CheckPluginCacheUiAsync();
        await CheckComponentCacheUiAsync(directory);
        foreach(var launchState in new[]{"Starting","Running","Stopped"})
        {
            PostUi(new{type="status",message="启动控件状态检查",running=launchState=="Running",launchState});
            await Task.Delay(50);
            var disabled=await webView.ExecuteScriptAsync("document.querySelector('#stopButton').disabled");
            if(disabled!=(launchState=="Stopped"?"true":"false"))throw new InvalidOperationException("主停止按钮未随状态更新："+launchState);
        }
        PostUiSnapshot();
        foreach(var route in TestRoutes)
        {
            Navigate(route);
            var routeJson=JsonSerializer.Serialize(route);
            _=await webView.ExecuteScriptAsync("window.launcherUi.navigate("+routeJson+")");
            await Task.Delay(180);
            var raw=await webView.ExecuteScriptAsync($"JSON.stringify({{route:{routeJson},activePages:document.querySelectorAll('.page.active').length,visible:(()=>{{const p=document.querySelector('#page-'+{routeJson});return !!p&&getComputedStyle(p).display!=='none'}})(),text:(document.querySelector('#page-'+{routeJson})?.innerText||'').trim(),width:document.documentElement.clientWidth,height:document.documentElement.clientHeight,animation:getComputedStyle(document.querySelector('#page-'+{routeJson})).animationName}})");
            await File.WriteAllTextAsync(Path.Combine(directory,route+".response.json"),raw);
            using var response=JsonDocument.Parse(raw);
            using var decoded=response.RootElement.ValueKind==JsonValueKind.String?JsonDocument.Parse(response.RootElement.GetString()!):null;
            var root=(decoded?.RootElement??response.RootElement).Clone();
            if(root.GetProperty("activePages").GetInt32()!=1||!root.GetProperty("visible").GetBoolean())throw new InvalidOperationException(route+" 页面未正确显示。");
            if(route=="models")
            {
                if(!string.IsNullOrWhiteSpace(root.GetProperty("text").GetString()))throw new InvalidOperationException(route+" 管理页应保持空白。");
            }
            else if(route=="materials")
            {
                var text=root.GetProperty("text").GetString()??"";
                if(!text.Contains("素材管理",StringComparison.Ordinal)||!text.Contains("创建分类",StringComparison.Ordinal))
                    throw new InvalidOperationException("素材管理页缺少搜索或创建分类界面。");
                if(await webView.ExecuteScriptAsync("!!document.querySelector('#materialSearch') && !!document.querySelector('#createMaterialCategory')")!="true")
                    throw new InvalidOperationException("素材管理页搜索栏或创建分类按钮未显示。");
            }
            else if(root.GetProperty("text").GetString()?.Length<8)throw new InvalidOperationException(route+" 页面内容为空。");
            if(root.GetProperty("animation").GetString()!=(route=="home"?"none":"arrive"))throw new InvalidOperationException(route+" 页面动画与当前布局要求不一致。");
            var homeCommands=await webView.ExecuteScriptAsync("['#homeStart','#stopButton'].every(s=>!!document.querySelector(s)?.closest('.route-surface.active')==="+(route=="home"?"true":"false")+")");
            if(homeCommands!="true")throw new InvalidOperationException(route+" 启动和终止按钮应仅在主页显示。");
            if(route=="home")
            {
                var layout=await webView.ExecuteScriptAsync(HomeDashboardLayoutCheck);
                if(layout!="true")throw new InvalidOperationException("首页未按从左到右显示启动、常用资源与设备状态。");
            }
            if(route=="versions")
            {
                var text=root.GetProperty("text").GetString()??"";
                foreach(var forbidden in new[]{"获取远程版本","更新到最新提交","切换分支","开发版"})if(text.Contains(forbidden,StringComparison.Ordinal))throw new InvalidOperationException("内核页仍显示已移除功能："+forbidden);
                if(!text.Contains("刷新列表",StringComparison.Ordinal))throw new InvalidOperationException("内核页缺少手动刷新按钮。");
            }
            records.Add(new{Route=route,Text=root.GetProperty("text").GetString(),Width=root.GetProperty("width").GetInt32(),Height=root.GetProperty("height").GetInt32(),Animation=root.GetProperty("animation").GetString()});
            await using var png=File.Create(Path.Combine(directory,route+".png"));
            await webView.CoreWebView2.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png,png);
            _=await webView.ExecuteScriptAsync("window.launcherUi.setTheme('light')");
            await Task.Delay(50);
            await using var lightPng=File.Create(Path.Combine(lightDirectory,route+".png"));
            await webView.CoreWebView2.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png,lightPng);
            _=await webView.ExecuteScriptAsync("window.launcherUi.setTheme("+JsonSerializer.Serialize(LauncherTheme.UiName(settings.Theme))+")");
        }
        await webView.CoreWebView2.CallDevToolsProtocolMethodAsync("Emulation.setEmulatedMedia","{\"features\":[{\"name\":\"prefers-reduced-motion\",\"value\":\"reduce\"}]}");
        var reduced=await webView.ExecuteScriptAsync("parseFloat(getComputedStyle(document.querySelector('.page.active')).animationDuration)<0.001");
        if(reduced!="true")throw new InvalidOperationException("减少动态效果设置未应用。");
        await CheckConsoleAndPluginNavigationAsync();
        await CheckLongErrorLayoutAsync(directory);
        await File.WriteAllTextAsync(Path.Combine(directory,"interaction-check.json"),JsonSerializer.Serialize(new{LaunchStateControls=true,HomeStartOnLeft=true,ReducedMotion=true,ConsoleFollowsTail=true,PluginAutoRefreshOnEntryDisabled=true,PluginCacheRestore=true,CacheSurvivesUnavailableEnvironment=true,ManualUpdateResult=true,AutomaticLatestSilent=true,SharedUpdateProgress=true,PluginDownloadProgress=true,ProgressCancellation=true,ConcurrentProgressRestored=true,VersionDialogClosed=true,Themes=ReactTestThemes,Routes=records.Count}));
        await File.WriteAllTextAsync(Path.Combine(directory,"ui-check.json"),JsonSerializer.Serialize(records,new JsonSerializerOptions{WriteIndented=true}));
    }

    private async Task CheckPluginCacheUiAsync()
    {
        var original=settings.ActiveProfileId;
        var profile=new EnvironmentProfile{Id="cache-ui-test",ComfyPath=Path.Combine(dataRoot,"cache-ui-test")};
        PluginCache.Save(profile,[new("CachedPlugin",Path.Combine(profile.ComfyPath,"custom_nodes","CachedPlugin"),true,false,"")]);
        settings.Profiles.Add(profile);settings.ActiveProfileId=profile.Id;uiPluginProfileKey=null;
        try
        {
            PostUiSnapshot();
            await WaitForUiAsync("document.querySelector('#page-plugins').textContent.includes('CachedPlugin')");
            await RefreshPluginsAsync();
            if(uiPlugins.Count!=1||PluginCache.Load(profile).Count!=1)
                throw new InvalidOperationException("环境暂不可访问时必须保留已有插件缓存");
            PostUiSnapshot();
            await WaitForUiAsync("document.querySelector('#page-plugins').textContent.includes('CachedPlugin')");
        }
        finally{settings.Profiles.Remove(profile);settings.ActiveProfileId=original;uiPluginProfileKey=null;PostUiSnapshot();}
    }

    private async Task CheckLauncherUpdateUiAsync()
    {
        await webView.ExecuteScriptAsync("document.querySelector('#toast').textContent='静默检查';window.launcherUi.navigate('settings')");
        SetUpdateMessage("当前已是最新版本 "+AppVersion);
        await WaitForUiAsync("document.querySelector('#launcherUpdateStatus')?.textContent.includes('已是最新版本')===true");
        if(await webView.ExecuteScriptAsync("document.querySelector('#toast').textContent")!="\"静默检查\"")
            throw new InvalidOperationException("启动自动检查不应弹出最新版提示");
        SetUpdateMessage("当前已是最新版本 "+AppVersion,notify:true);
        await WaitForUiAsync("document.querySelector('#toast').textContent.includes('已是最新版本')");
        updateBusy=true;SetUpdateMessage("正在下载 0.2.7：1.0 / 60.0 MB");
        await WaitForUiAsync("document.querySelector('[data-command=\"launcher.checkUpdate\"]').disabled && document.querySelector('#launcherUpdateStatus').textContent.includes('正在下载')");
        updateBusy=false;SetUpdateMessage("检查更新失败：测试连接超时",notify:true);
        await WaitForUiAsync("!document.querySelector('[data-command=\"launcher.checkUpdate\"]').disabled && document.querySelector('#toast').textContent.includes('连接超时')");
        SetUpdateMessage("当前已是最新版本 "+AppVersion);
        PostUiSnapshot();
        await WaitForUiAsync("document.querySelector('#launcherUpdateStatus').textContent.includes('已是最新版本')");
        PostUi(new{type="progress",operation="launcherUpdate",version="0.2.7",detail="下载启动器更新",percent=42,bytesPerSecond=2d*1048576,remainingSeconds=30});
        await WaitForUiAsync("!document.querySelector('#dependencyProgress').hidden && document.querySelector('#dependencyName').textContent==='启动器更新 0.2.7' && document.querySelector('#dependencyPercent').textContent==='下载进度 42%' && document.querySelector('#dependencyDetail').textContent==='下载启动器更新'");
        PostUi(new{type="progress",operation="launcherUpdate",version="0.2.7",detail="正在校验安装包",percent=100});
        await WaitForUiAsync("document.querySelector('#dependencyDetail').textContent==='正在校验安装包'");
        PostUi(new{type="progressDone",operation="launcherUpdate"});
        await WaitForUiAsync("document.querySelector('#dependencyProgress').hidden");
        switchingPlugin=null;
        // An empty selection cannot mutate a repository; capture the actual button's close behavior.
        var dialogClosed=await webView.ExecuteScriptAsync("(()=>{const dialog=document.querySelector('#pluginVersionDialog');dialog.showModal();document.querySelector('[data-command=\"plugins.confirmSwitch\"]').click();return !dialog.open})()");
        if(dialogClosed!="true")throw new InvalidOperationException("插件版本确认窗口阻挡更新进度");
        PostUi(new{type="progress",operation="pluginUpdate",title="插件更新",detail="正在更新插件"});
        PostLauncherProgress("正在检查新版本");
        await WaitForUiAsync("document.querySelector('#dependencyName').textContent.startsWith('启动器更新')");
        PostUi(new{type="progressDone",operation="launcherUpdate"});
        await WaitForUiAsync("!document.querySelector('#dependencyProgress').hidden && document.querySelector('#dependencyName').textContent==='插件更新'");
        PostUi(new{type="progressDone"});
        await WaitForUiAsync("!document.querySelector('#dependencyProgress').hidden && document.querySelector('#dependencyName').textContent==='插件更新'");
        PostUi(new{type="progressDone",operation="pluginUpdate"});
        await WaitForUiAsync("document.querySelector('#dependencyProgress').hidden");
        using(var cancel=new CancellationTokenSource())
        {
            taskCancellation=cancel;
            await WithPluginProgressAsync("取消插件下载测试",async _=>{
                await WaitForUiAsync("!document.querySelector('#dependencyProgress').hidden");
                await webView.ExecuteScriptAsync("document.querySelector('#progressCancel').click()");
                for(var attempt=0;attempt<100&&!cancel.IsCancellationRequested;attempt++)await Task.Delay(10);
                if(!cancel.IsCancellationRequested)throw new InvalidOperationException("共享进度弹窗取消没有传递给插件任务");
            });
            taskCancellation=null;
        }
        await WithPluginProgressAsync("下载并安装插件",async log=>{
            await WaitForUiAsync("!document.querySelector('#dependencyProgress').hidden && document.querySelector('#dependencyName').textContent==='下载并安装插件' && !document.querySelector('#dependencyTrack').hasAttribute('aria-valuenow')");
            await Task.Run(()=>log("Receiving objects: 42% (42/100)"));
            await WaitForUiAsync("document.querySelector('#dependencyDetail').textContent==='下载插件代码' && document.querySelector('#dependencyPercent').textContent==='当前阶段 42%'");
            log("Resolving deltas: 18% (18/100)");
            await WaitForUiAsync("document.querySelector('#dependencyDetail').textContent==='整理插件文件' && document.querySelector('#dependencyPercent').textContent==='当前阶段 18%'");
        });
        await WaitForUiAsync("document.querySelector('#dependencyProgress').hidden");
        try{await WithPluginProgressAsync("自动检查并更新插件",_=>throw new OperationCanceledException());}
        catch(OperationCanceledException){}
        await WaitForUiAsync("document.querySelector('#dependencyProgress').hidden");
        await webView.ExecuteScriptAsync("document.querySelector('#toast').classList.remove('visible')");
    }

    private async Task CheckConsoleAndPluginNavigationAsync()
    {
        var logs=Enumerable.Range(1,160).Select(i=>"控制台滚动检查 "+i).ToArray();
        const string atBottom="""
            (() => {
                const viewport=document.querySelector('#page-console.active')?.closest('.page-scroll');
                return !!viewport && viewport.scrollTop>0 &&
                    Math.abs(viewport.scrollHeight-viewport.clientHeight-viewport.scrollTop)<2;
            })()
            """;
        await webView.ExecuteScriptAsync("window.launcherUi.navigate('home');document.querySelector('.page-scroll').scrollTop=0");
        PostUi(new{type="logs",logs});
        PostUi(new{type="log",line="隐藏页新增日志"});
        await WaitForUiAsync("document.querySelector('#consoleOutput').textContent.endsWith('隐藏页新增日志')");
        if(await webView.ExecuteScriptAsync("document.querySelector('.page-scroll').scrollTop")!="0")
            throw new InvalidOperationException("隐藏的控制台改变了主页滚动位置。");
        await webView.ExecuteScriptAsync("window.launcherUi.navigate('console')");
        await WaitForUiAsync(atBottom);
        await webView.ExecuteScriptAsync("document.querySelector('.page-scroll').scrollTop=0");
        PostUi(new{type="snapshot",state=new{logs}});
        await WaitForUiAsync(atBottom+" && document.querySelector('#consoleOutput').textContent.endsWith('检查 160')");
        await webView.ExecuteScriptAsync("document.querySelector('.page-scroll').scrollTop=0");
        PostUi(new{type="log",line="可见页新增日志"});
        await WaitForUiAsync(atBottom+" && document.querySelector('#consoleOutput').textContent.endsWith('可见页新增日志')");

        var refreshCount=0;
        void CountRefresh(object? sender,CoreWebView2WebMessageReceivedEventArgs e)
        {
            using var message=JsonDocument.Parse(e.WebMessageAsJson);
            if(message.RootElement.TryGetProperty("command",out var command)&&command.GetString()=="plugins.refresh")refreshCount++;
        }
        var core=webView.CoreWebView2;
        core.WebMessageReceived+=CountRefresh;
        try
        {
            await webView.ExecuteScriptAsync("window.launcherUi.navigate('plugins')");
            await Task.Delay(400);
            if(refreshCount!=0)throw new InvalidOperationException("进入插件页不应自动检查或更新插件。");
            PostUiSnapshot();
            // Wait until this snapshot and two subsequent paints have reached the page.
            PostUi(new{type="log",line="快照刷新检查"});
            await WaitForUiAsync("document.querySelector('#consoleOutput').textContent.endsWith('快照刷新检查')");
            await core.CallDevToolsProtocolMethodAsync("Runtime.evaluate","""
                {"expression":"new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(()=>resolve(true))))","awaitPromise":true}
                """).WaitAsync(TimeSpan.FromSeconds(5));
            if(refreshCount!=0)throw new InvalidOperationException("插件快照不应触发网络刷新。");
            await webView.ExecuteScriptAsync("window.dispatchEvent(new PageTransitionEvent('pageshow',{persisted:true}))");
            await Task.Delay(300);
            if(refreshCount!=0)throw new InvalidOperationException("恢复插件页不应自动检查或更新插件。");
        }
        finally{core.WebMessageReceived-=CountRefresh;}

    }

    private async Task WaitForUiAsync(string condition)
    {
        var timer=Stopwatch.StartNew();
        while(await webView.ExecuteScriptAsync(condition)!="true")
        {
            if(timer.Elapsed>TimeSpan.FromSeconds(5))throw new TimeoutException(condition);
            await Task.Delay(20);
        }
    }

    private async Task CheckLongErrorLayoutAsync(string directory)
    {
        var raw="命令失败 (1)：ERROR: Could not install torch (connection timed out)\n"
            +string.Concat(Enumerable.Repeat("WARNING: Retrying pip download from mirror\n",800))
            +"https://mirror.invalid/"+new string('x',8192);
        var literal=JsonSerializer.Serialize(raw);
        await webView.ExecuteScriptAsync("window.launcherUi.navigate('home')");
        var failures=new List<string>();
        foreach(var theme in ReactTestThemes)
        {
            await webView.ExecuteScriptAsync($"window.launcherUi.setTheme('{theme}')");
            ReportWebUiError(new InvalidOperationException(raw));
            await WaitForUiAsync("document.querySelector('#toast').classList.contains('visible')");
            var feedback=await webView.ExecuteScriptAsync($$"""
                (() => {
                    const status=document.querySelector('#statusText').textContent;
                    const toast=document.querySelector('#toast').textContent;
                    const brief=text=>text.includes('命令失败 (1)') && text.length<=120 && !/[\r\n]/.test(text);
                    return {statusLength:status.length, toastLength:toast.length,
                        shortStatus:brief(status), shortToast:brief(toast),
                        fullConsole:document.querySelector('#consoleOutput').textContent.endsWith('错误：'+{{literal}})};
                })()
                """);
            await using(var png=File.Create(Path.Combine(directory,"long-error-"+theme+".png")))
                await webView.CoreWebView2.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png,png);

            // Exercise layout containment even if a future caller bypasses the summary.
            var bounds=await webView.ExecuteScriptAsync($$"""
                (() => {
                    const el=s=>document.querySelector(s), rect=s=>el(s).getBoundingClientRect();
                    el('#statusText').textContent=el('#toast').textContent={{literal}};
                    const footer=rect('.statusbar'), status=rect('#statusText'), toast=rect('#toast');
                    const clear=s=>{
                        const b=rect(s), hit=document.elementFromPoint(b.x+b.width/2,b.y+b.height/2);
                        return el(s).contains(hit) && (b.right<=toast.left || b.left>=toast.right ||
                            b.bottom<=toast.top || b.top>=toast.bottom);
                    };
                    return {viewport:[innerWidth,innerHeight], footer:footer.toJSON(), status:status.toJSON(),
                        footerLabelLeft:rect('.statusbar > :last-child').left, toastHeight:toast.height,
                        statusFits:status.top>=footer.top && status.bottom<=footer.bottom &&
                            status.right<=rect('.statusbar > :last-child').left &&
                            Math.round(footer.right)<=innerWidth && Math.round(footer.bottom)<=innerHeight,
                        toastFits:toast.height<=80 && toast.top>=0 && toast.left>=0 && toast.right<=innerWidth,
                        homeButtonsClear:['#homeStart','#stopButton'].every(clear)};
                })()
                """);
            PostUi(new{type="progress",dependency="pip",detail=raw,message=raw,percent=37});
            await WaitForUiAsync("!document.querySelector('#dependencyProgress').hidden");
            var progress=await webView.ExecuteScriptAsync("""
                (() => {
                    const el=s=>document.querySelector(s), card=el('.launcher-runtime-progress-card');
                    const box=card.getBoundingClientRect(), percent=el('#dependencyPercent').getBoundingClientRect();
                    return {cardHeight:box.height, progressFits:box.top>=0 && box.bottom<=innerHeight &&
                        box.left>=0 && box.right<=innerWidth && card.scrollWidth<=card.clientWidth &&
                        percent.left>=box.left && percent.right<=box.right && percent.bottom<=box.bottom &&
                        el('#dependencyPercent').textContent==='总进度 37%'};
                })()
                """);
            PostUi(new{type="progressDone"});
            await WaitForUiAsync("document.querySelector('#dependencyProgress').hidden");
            await webView.ExecuteScriptAsync("document.querySelector('#toast').classList.remove('visible')");
            SetStatus("正在初始化环境");
            await CheckProgressSessionAsync(theme);
            var checks=new[]{feedback,bounds,progress}.Select(s=>JsonSerializer.Deserialize<JsonElement>(s)).ToArray();
            await File.WriteAllTextAsync(Path.Combine(directory,"long-error-"+theme+".json"),
                JsonSerializer.Serialize(checks,new JsonSerializerOptions{WriteIndented=true}));
            foreach(var check in checks.SelectMany(item=>item.EnumerateObject()))
                if(check.Value.ValueKind==JsonValueKind.False)failures.Add(theme+"/"+check.Name);
        }
        if(failures.Count>0)throw new InvalidOperationException("长错误布局验证失败："+string.Join(", ",failures));

        async Task CheckProgressSessionAsync(string theme)
        {
            var filename="torch-"+new string('x',256)+".whl";
            var url="https://mirror.invalid/"+filename;
            // Wait for an ordered bridge marker, even when two events should leave the same percentage.
            var sequence=0;
            async Task CheckSampleAsync(DependencyInstallProgress sample,int percent,string speed,string eta)
            {
                PostProgress(sample);
                var marker="进度验证 "+(++sequence);
                PostUi(new{type="log",line=marker});
                await WaitForUiAsync($"document.querySelector('#consoleOutput').textContent.endsWith({JsonSerializer.Serialize(marker)})");
                var rawState=await webView.ExecuteScriptAsync("""
                    (() => {
                        const modal=document.querySelector('#dependencyProgress');
                        const bar=modal.querySelector('[role=progressbar]'), fill=document.querySelector('#dependencyFill');
                        return {visible:!modal.hidden,clean:!/(https:|\.whl|WARNING|Retrying)/.test(modal.textContent),
                            title:document.querySelector('#dependencyName').textContent,
                            stage:document.querySelector('#dependencyDetail').textContent,
                            percent:document.querySelector('#dependencyPercent').textContent,
                            speed:document.querySelector('#dependencySpeed').textContent,
                            eta:document.querySelector('#dependencyEta').textContent,
                            value:bar.getAttribute('aria-valuenow'),width:fill.style.width,
                            still:getComputedStyle(fill).animationName==='none' && parseFloat(getComputedStyle(fill).transitionDuration)===0};
                    })()
                    """);
                using var doc=JsonDocument.Parse(rawState);
                var state=doc.RootElement;
                var expectedStage=percent==100?"初始化完成":sample.Detail switch {
                    "下载并安装 PyTorch" or "执行环境健康检查"=>sample.Detail,_=>"正在初始化环境"};
                if(!state.GetProperty("visible").GetBoolean() || !state.GetProperty("still").GetBoolean() ||
                    !state.GetProperty("clean").GetBoolean() || state.GetProperty("stage").GetString()!=expectedStage ||
                    state.GetProperty("title").GetString()!="ComfyUI 首次初始化" ||
                    state.GetProperty("percent").GetString()!=$"总进度 {percent}%" ||
                    state.GetProperty("speed").GetString()!=speed || state.GetProperty("eta").GetString()!=eta ||
                    state.GetProperty("value").GetString()!=percent.ToString() || state.GetProperty("width").GetString()!=$"{percent}%")
                    throw new InvalidOperationException($"首次初始化进度检查失败 ({theme}/{sequence})："+rawState);
            }
            await CheckSampleAsync(new(filename,url,raw,null),0,"下载速度 —","预计剩余 计算中");
            await CheckSampleAsync(new(filename,"下载并安装 PyTorch",raw,63,2.5*1048576,120),63,"下载速度 2.5 MiB/s","预计剩余 2分");
            await using(var png=File.Create(Path.Combine(directory,"first-install-"+theme+".png")))
                await webView.CoreWebView2.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png,png);
            await CheckSampleAsync(new("next.whl",filename,raw,2,1048576,38),63,"下载速度 1.0 MiB/s","预计剩余 38秒");
            await CheckSampleAsync(new("next.whl",url,raw,null),63,"下载速度 —","预计剩余 计算中");
            await CheckSampleAsync(new("ComfyUI","执行环境健康检查",raw,99.9),99,"下载速度 —","预计剩余 计算中");
            await CheckSampleAsync(new("ComfyUI","初始化完成",raw,100,null,0),100,"下载速度 —","预计剩余 0秒");
            PostUi(new{type="progressDone"});
            await WaitForUiAsync("document.querySelector('#dependencyProgress').hidden");
            await CheckSampleAsync(new(filename,url,raw,3),3,"下载速度 —","预计剩余 计算中");
            PostUi(new{type="progressDone"});
            await WaitForUiAsync("document.querySelector('#dependencyProgress').hidden");
        }


    }
}
