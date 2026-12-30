using System.Diagnostics;
using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Media;
using System.Windows.Interop;
using System.Windows.Threading;
using ChuangJie.Launcher.Core;
using Microsoft.Web.WebView2.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private static readonly string[] ReactTestRoutes=["canvas","home","versions","plugins","python","torch","git","materials","material-output","models","model-clip","model-vae","model-lora","agents","settings","ai","advanced","environment","patches","console"];
    private static readonly string[] ReactTestThemes=["gold","aurora","nebula"];
    private readonly List<object> reactChecks=[];
    private Uri? canvasPermissionTestAddress;
    // Installed before navigation, including errors raised before the React entry point runs.
    private const string ReactHostDiagnosticsScript="""
        (()=>{
          const d=window.__launcherHostDiagnostics={errors:[],rejections:[],resourceErrors:[],firstTheme:null,frames:[]};
          addEventListener('error',e=>{
            if(e.target && e.target!==window)d.resourceErrors.push(e.target.src||e.target.href||e.target.tagName);
            else d.errors.push(String(e.message||e.error));
          },true);
          addEventListener('unhandledrejection',e=>d.rejections.push(String(e.reason?.stack||e.reason)));
          requestAnimationFrame(()=>{d.firstTheme=document.documentElement.dataset.theme;});
          let previous=performance.now();
          const sample=now=>{d.frames.push(now-previous);previous=now;if(d.frames.length>240)d.frames.shift();requestAnimationFrame(sample);};
          requestAnimationFrame(sample);
        })();
        """;

    private async Task<JsonElement> ReactValueAsync(string expression)
    {
        var raw=await webView.ExecuteScriptAsync("(()=>{try{return {ok:true,value:("+expression+")};}catch(e){return {ok:false,error:String(e.stack||e)}}})()");
        using var result=JsonDocument.Parse(raw);
        if(result.RootElement.ValueKind!=JsonValueKind.Object||!result.RootElement.GetProperty("ok").GetBoolean())
            throw new InvalidOperationException("React 检查脚本失败："+raw);
        return result.RootElement.GetProperty("value").Clone();
    }

    private async Task ReactCheckAsync(string name,string expression)
    {
        var result=await ReactValueAsync(expression);
        var passed=result.ValueKind==JsonValueKind.True;
        reactChecks.Add(new{name,passed,result});
        if(!passed)throw new InvalidOperationException("React 宿主验收失败："+name+"；结果："+result);
    }

    private async Task ReactPaintAsync()
    {
        await webView.CoreWebView2.CallDevToolsProtocolMethodAsync("Runtime.evaluate","""
            {"expression":"new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(()=>resolve(true))))","awaitPromise":true}
            """).WaitAsync(TimeSpan.FromSeconds(5));
    }

    private async Task ReactNavigateAsync(string target)
    {
        await webView.ExecuteScriptAsync("window.launcherUi.navigate("+JsonSerializer.Serialize(target)+")");
        await WaitForUiAsync("document.querySelector('#page-"+target+"')?.classList.contains('active')===true");
        await WaitForUiAsync("document.querySelectorAll('.page.active').length===1 && [...document.querySelectorAll('.page')].filter(p=>!p.hidden).length===1");
        await ReactPaintAsync();
    }

    private async Task WriteReactUiRenderEvidenceAsync(string directory,int width,int height)
    {
        if(!testing)throw new InvalidOperationException("React 宿主检查只能在隔离测试模式运行。");
        var originalTheme=settings.Theme;
        var originalBrowser=settings.BrowserPath;
        var originalProxy=settings.Network.ProxyAddress;
        var configPath=Path.Combine(dataRoot,"settings.json");
        var originalConfig=File.Exists(configPath)?await File.ReadAllBytesAsync(configPath):null;
        var originalBackup=File.Exists(configPath+".bak")?await File.ReadAllBytesAsync(configPath+".bak"):null;
        var initial=LauncherTheme.UiName(originalTheme);
        var records=new List<object>();
        var network=new List<object>();
        var resourceFailures=new List<string>();
        var protocolErrors=new List<string>();
        var core=webView.CoreWebView2;
        var exceptionReceiver=core.GetDevToolsProtocolEventReceiver("Runtime.exceptionThrown");
        void ExceptionThrown(object? sender,CoreWebView2DevToolsProtocolEventReceivedEventArgs e)=>protocolErrors.Add(e.ParameterObjectAsJson);
        void ResourceReceived(object? sender,CoreWebView2WebResourceResponseReceivedEventArgs e)
        {
            network.Add(new{uri=e.Request.Uri,status=e.Response.StatusCode});
            if(e.Response.StatusCode>=400)resourceFailures.Add(e.Response.StatusCode+" "+e.Request.Uri);
        }
        exceptionReceiver.DevToolsProtocolEventReceived+=ExceptionThrown;
        core.WebResourceResponseReceived+=ResourceReceived;
        string? failure=null;
        try
        {
            await core.CallDevToolsProtocolMethodAsync("Runtime.enable","{}");
            await ReactCheckAsync("真实 WebView2 React 桥", "window.launcherUi.version==='react-v3' && !!window.chrome?.webview && ['navigate','setTheme','receive','appendLog'].every(k=>typeof window.launcherUi[k]==='function')");
            await ReactCheckAsync("配置在首帧之前注入",$"window.launcherInitialTheme==={JsonSerializer.Serialize(initial)} && document.documentElement.dataset.theme==={JsonSerializer.Serialize(initial)} && window.__launcherHostDiagnostics.firstTheme==={JsonSerializer.Serialize(initial)}");
            await ReactCheckAsync($"{ReactTestRoutes.Length} 个页面唯一且常驻", $"document.querySelectorAll('.page').length==={ReactTestRoutes.Length} && "+JsonSerializer.Serialize(ReactTestRoutes)+".every(r=>document.querySelectorAll('#page-'+r).length===1)");
            await ReactValueAsync("(()=>{window.__reactPageNodes=[...document.querySelectorAll('.page')];return true})()");
            await ReactCheckAsync("无任务时保留进度哨兵和 toast", "document.querySelector('#dependencyProgress')?.hidden===true && !!document.querySelector('#toast') && !document.querySelector('#dependencyName')");
            // Restore the authoritative snapshot if navigation completed before the module subscribed.
            PostUiSnapshot();await ReactPaintAsync();
            await CheckReactTelaCanvasAsync();
            await CheckReactCanvasFrameAsync();
            await CheckMaterialFilesAsync();
            await CheckReactSettingsAsync();
            await CheckReactLaunchDestinationAsync();
            await CheckReactLogsAsync();
            await CheckReactAiAsync();
            await CheckReactProgressAsync();
            await CheckReactUpdateAsync();
            await CheckReactNavigationAsync();
            await CheckPluginCacheUiAsync();
            await CheckReactComponentCacheAsync(directory);
            await WriteReactWindowFrameEvidenceAsync(directory);
            foreach(var theme in ReactTestThemes)
            {
                await ReactNavigateAsync("settings");
                await ReactCheckAsync("主题菜单默认收起", "document.querySelector('#themeSelector')?.getAttribute('aria-expanded')==='false' && !document.querySelector('[data-theme-choice]')");
                await webView.ExecuteScriptAsync("document.querySelector('#themeSelector').dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true,cancelable:true}))");
                await WaitForUiAsync($"document.querySelector('[data-theme-choice={theme}]')!==null && document.querySelectorAll('[data-theme-choice]').length===3");
                await webView.ExecuteScriptAsync($"document.querySelector('[data-theme-choice={theme}]').click()");
                await WaitForUiAsync($"document.documentElement.dataset.theme==='{theme}' && document.querySelector('#themeSelector')?.dataset.currentTheme==='{theme}' && !document.querySelector('[data-theme-choice]')");
                await WaitReactConfigAsync(s=>LauncherTheme.UiName(s.Theme)==theme,"主题保存 "+theme);
                await CheckReactNativePaletteAsync(theme);
                var themeDirectory=Path.Combine(directory,theme);Directory.CreateDirectory(themeDirectory);
                foreach(var target in ReactTestRoutes)
                {
                    await ReactNavigateAsync(target);
                    var literal=JsonSerializer.Serialize(target);
                    var state=await ReactValueAsync($$"""
                        (()=>{
                          const p=document.getElementById('page-'+{{literal}}), box=p.getBoundingClientRect();
                          const text=p.innerText.trim(), pages=[...document.querySelectorAll('.page')],content=p.cloneNode(true);
                          content.querySelectorAll('.subtabs-container').forEach(e=>e.remove());
                          return {route:{{literal}},theme:document.documentElement.dataset.theme,text,contentText:content.textContent.trim(),
                            active:pages.filter(x=>x.classList.contains('active')).length,
                            visible:!p.hidden && !p.inert && box.width>0 && box.height>0,
                            inactiveSafe:pages.every(x=>x===p || (x.hidden && x.inert)),
                            stableNodes:window.__reactPageNodes.every(x=>x.isConnected),
                            geometry:{page:box.toJSON(),workspace:document.querySelector('.workspace-pages').getBoundingClientRect().toJSON(),tabs:document.querySelector('#versionTabs')?.getBoundingClientRect().toJSON()},
                            rootFits:document.documentElement.scrollWidth<=innerWidth+1 && document.documentElement.scrollHeight<=innerHeight+1,
                            width:innerWidth,height:innerHeight};
                        })()
                        """);
                    records.Add(state);
                    foreach(var property in new[]{"visible","inactiveSafe","stableNodes","rootFits"})
                        if(!state.GetProperty(property).GetBoolean())throw new InvalidOperationException(theme+"/"+target+"/"+property+"："+state);
                    if(state.GetProperty("active").GetInt32()!=1)throw new InvalidOperationException("活跃页数量不正确："+state);
                    var text=state.GetProperty("text").GetString()??"";
                    if(text.Length<8)throw new InvalidOperationException("页面缺少内容："+target);
                    if(target=="materials")
                        await ReactCheckAsync(theme+"/素材页拖拽上传与创建分类", "(()=>{const p=document.querySelector('#page-materials');return !!p && !p.querySelector('.banner') && !p.innerText.includes('本机已存放') && !p.innerText.includes('暂无素材，将图片拖入本页开始存放') && p.innerText.includes('创建分类') && !!p.querySelector('#materialSearch') && !!p.querySelector('#createMaterialCategory') && !p.querySelector('#addMaterial') && !p.querySelector('.filter-tabs') && !p.querySelector('.subtabs-container')})()");
                    if(target=="agents")
                        await ReactCheckAsync(theme+"/智能体标准对话页", """
                            (()=>{
                                const page=document.querySelector('#page-agents'),sidebar=page?.querySelector('.agents-sidebar'),
                                    main=page?.querySelector('.agents-main'),composer=page?.querySelector('.agents-composer');
                                const tools=[...(composer?.querySelectorAll('.agents-composer-tools button')??[])];
                                return !!page&&!!sidebar&&!!main&&!!composer
                                    &&['创界智能体','新对话'].every(text=>page.textContent.includes(text))
                                    &&tools.some(button=>button.textContent.trim()==='素材'&&!button.disabled)
                                    &&tools.some(button=>button.textContent.trim()==='模板'&&!button.disabled)
                                    &&!sidebar.querySelector('.agents-tools-panel')
                                    &&!!page.querySelector('#agentInput')&&!!page.querySelector('#agentSend')
                                    &&!!page.querySelector('.agents-thread')&&!page.querySelector('.agents-widget')
                                    &&!page.textContent.includes('恢复默认布局')
                                    &&sidebar.getBoundingClientRect().width>=200&&main.getBoundingClientRect().width>=420
                                    &&composer.getBoundingClientRect().width>=420
                                    &&composer.getBoundingClientRect().bottom<=page.getBoundingClientRect().bottom+1;
                            })()
                            """);
                    if(target=="ai")
                    {
                        await WaitForUiAsync("document.querySelector('#page-ai')?.textContent.includes('AI模型列表')===true");
                        await ReactCheckAsync(theme+"/在线AI配置页", "(()=>{const p=document.querySelector('#page-ai');return !!p && p.textContent.includes('AI模型列表') && !!p.querySelector('#aiAddConfig')})()");
                    }
                    if(target is "models" or "model-clip" or "model-vae" or "model-lora")
                        await ReactCheckAsync(theme+"/"+target+"/模型侧栏与内容", "(()=>{const p=document.querySelector('.page.active'),s=p.querySelector('.model-category-sidebar'),c=p.querySelector('.model-workspace-content'),m=p.querySelector('[data-model-scope],.lora-page'),bar=p.querySelector('.model-workspace-content .lora-toolbar'),folder={models:'diffusion_models','model-lora':'loras','model-clip':'text_encoders','model-vae':'vae'}[p.id.slice(5)];return !!s && !!c && !!bar && !p.querySelector('.subtabs-container') && !document.querySelector('#tabs [role=tab]') && [...s.querySelectorAll('.model-nav-item strong')].map(n=>n.textContent).join(',')==='LoRA,diffusion_models,text_encoders,VAE' && s.querySelectorAll('.model-nav-item[aria-current=page]').length===1 && !!m?.querySelector('input[type=search]') && m.textContent.includes('创建分类') && s.getBoundingClientRect().right<=c.getBoundingClientRect().left+1 && s.querySelectorAll('.model-sidebar-footer button').length===1 && s.querySelector('.model-sidebar-footer small').textContent.endsWith('mods\\\\'+folder)})()");
                    await ReactCheckAsync(theme+"/"+target+"/启动停止只在首页", "document.querySelectorAll('#homeStart,#stopButton').length>0 && [...document.querySelectorAll('#homeStart,#stopButton')].filter(control=>control.closest('.route-surface.active')).length==="+(target=="home"?"1":"0"));
                    if(target=="home")
                    {
                        await ReactCheckAsync(theme+"/启动场景与设备环境卡片布局", HomeDashboardLayoutCheck);
                        await WaitForUiAsync("document.querySelector('.home-device-panel')?.dataset.sampled==='true'");
                        await ReactCheckAsync(theme+"/设备状态显示真实内存", "/^\\d+%$/.test(document.querySelector('.home-device-panel .device-tone-memory .device-reading')?.textContent)");
                    }
                    if(target=="versions")
                    {
                        await ReactCheckAsync(theme+"/内核正式版列表", """
                            (()=>{const p=document.querySelector('.page.active');
                                return !!p.querySelector('.kernel-list')&&!p.querySelector('.kernel-notes')&&
                                    p.textContent.includes('刷新版本列表')&&!p.textContent.includes('切换分支');
                            })()
                            """);
                    }
                    await ReactCheckAsync(theme+"/"+target+"/滚动子页签边界", "(()=>{const p=document.querySelector('.page.active'),n=p.querySelector('.subtabs-container'),nav=document.querySelector('#versionTabs');if(!n)return !nav;const top=p.scrollTop;p.scrollTop=0;const w=document.querySelector('.workspace-pages').getBoundingClientRect(),t=nav.getBoundingClientRect(),body=n.nextElementSibling?.getBoundingClientRect();const ok=document.querySelectorAll('#versionTabs').length===1&&p.contains(nav)&&t.width>0&&t.left>=w.left-1&&t.right<=w.right+1&&t.top>=w.top-1&&t.bottom<=w.bottom+1&&(!body||body.top>=t.bottom-1);p.scrollTop=top;return ok})()");
                    await using var png=File.Create(Path.Combine(themeDirectory,target+".png"));
                    await core.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png,png);
                }
                await CheckReactRapidNavigationAsync(theme);
                await CheckReactLongErrorAsync(theme,themeDirectory);
            }
            await CheckReactResourcesAsync();
            await ReactCheckAsync("无未处理 JS、Promise、资源错误", "(()=>{const d=window.__launcherHostDiagnostics;return !d.errors.length && !d.rejections.length && !d.resourceErrors.length})()");
            await CheckReactReloadAsync(originalTheme);
            if(resourceFailures.Count>0||protocolErrors.Count>0)throw new InvalidOperationException("WebView2 资源/脚本错误："+JsonSerializer.Serialize(new{resourceFailures,protocolErrors}));
        }
        catch(Exception ex){failure=ex.ToString();throw;}
        finally
        {
            exceptionReceiver.DevToolsProtocolEventReceived-=ExceptionThrown;core.WebResourceResponseReceived-=ResourceReceived;
            settings.Theme=originalTheme;settings.BrowserPath=originalBrowser;settings.Network.ProxyAddress=originalProxy;
            SetTheme(originalTheme);await store.SaveAsync(settings);PostUiSnapshot();
            // Drain queued saves above, then restore the exact bytes (including an original {} file).
            if(originalConfig!=null)await File.WriteAllBytesAsync(configPath,originalConfig);else File.Delete(configPath);
            if(originalBackup!=null)await File.WriteAllBytesAsync(configPath+".bak",originalBackup);else File.Delete(configPath+".bak");
            var diagnostics=await ReactValueAsync("window.__launcherHostDiagnostics");
            await File.WriteAllTextAsync(Path.Combine(directory,"react-host-check.json"),JsonSerializer.Serialize(new{
                success=failure==null,failure,width,height,initialTheme=initial,routes=ReactTestRoutes,themes=ReactTestThemes,
                checks=reactChecks,pages=records,network,resourceFailures,protocolErrors,diagnostics,
                transparentWindow=Opacity==0,desktopInput=false,productionEnvironment=false,configurationRestored=true,
                limitations=new[]{"未验证真实鼠标拖动/缩放或硬件 DPI 切换","日志和任务事件通过真实桥注入；未执行下载、安装或启动 ComfyUI"}
            },new JsonSerializerOptions{WriteIndented=true}));
        }
        // Only successful runs produce the completion marker consumed by Program/installer checks.
        await File.WriteAllTextAsync(Path.Combine(directory,"interaction-check.json"),JsonSerializer.Serialize(new{
            React=true,Routes=ReactTestRoutes.Length,Themes=ReactTestThemes.Length,ConfigurationSaved=true,RapidNavigation=true,Logs=true,ProgressCancellation=true,
            ConcurrentProgressRestored=true,ReducedMotion=true,PluginCacheRestore=true,ComponentCacheIsolation=true,ResourcesLocal=true,OnlineAi=true}));
        await File.WriteAllTextAsync(Path.Combine(directory,"ui-check.json"),JsonSerializer.Serialize(records,new JsonSerializerOptions{WriteIndented=true}));
    }

    private async Task WaitReactConfigAsync(Func<AppSettings,bool> predicate,string name)
    {
        var watch=Stopwatch.StartNew();
        while(watch.Elapsed<TimeSpan.FromSeconds(5))
        {
            if(predicate(await store.LoadAsync())){reactChecks.Add(new{name,passed=true});return;}
            await Task.Delay(20);
        }
        throw new TimeoutException("真实 settings.json 未保存："+name);
    }

    private async Task CheckReactNativePaletteAsync(string theme)
    {
        var values=await ReactValueAsync("['--window','--panel','--surface','--field','--line','--ink','--muted','--accent'].map(k=>getComputedStyle(document.documentElement).getPropertyValue(k).trim())");
        var keys=new[]{"WindowBg","PanelBg","CardBg","InputBg","Line","Fg","Muted","Accent"};
        for(var i=0;i<keys.Length;i++)
        {
            var native=((SolidColorBrush)Application.Current.Resources[keys[i]]).Color;
            var css=values[i].GetString();
            if(string.IsNullOrWhiteSpace(css)||!native.Equals((Color)ColorConverter.ConvertFromString(css)))
                throw new InvalidOperationException($"原生/React 主题不同步：{theme}/{keys[i]} native={native} css={css}");
        }
        if(webView.DefaultBackgroundColor.ToArgb()!=System.Drawing.ColorTranslator.FromHtml(values[0].GetString()!).ToArgb())
            throw new InvalidOperationException("WebView 初始背景未同步主题。");
        reactChecks.Add(new{name=theme+"/八个原生颜色和 WebView 背景",passed=true});
    }

    private async Task CheckReactSettingsAsync()
    {
        await ReactNavigateAsync("settings");
        var marker=Path.Combine(dataRoot,"react-browser-fixture.exe");
        await ReactValueAsync("(()=>{const e=document.querySelector('#browserPath');e.focus();e.select();return {active:document.activeElement===e,focused:document.hasFocus()}})()");
        // Browser-internal input reaches React's real change tracker; no desktop input is sent.
        await webView.CoreWebView2.CallDevToolsProtocolMethodAsync("Input.insertText",JsonSerializer.Serialize(new{text=marker}));
        await ReactPaintAsync();
        if(settings.BrowserPath==marker||(await store.LoadAsync()).BrowserPath==marker)throw new InvalidOperationException("输入未失焦就提前提交了配置。");
        PostUiSnapshot();await ReactPaintAsync();
        await ReactCheckAsync("快照不会覆盖编辑草稿", "document.querySelector('#browserPath').value==="+JsonSerializer.Serialize(marker));
        await webView.ExecuteScriptAsync("document.querySelector('#browserPath').blur()");
        await WaitReactConfigAsync(s=>s.BrowserPath==marker,"浏览器路径失焦提交");
        await ReactNavigateAsync("home");await ReactNavigateAsync("settings");
        await ReactCheckAsync("切页保留已保存设置", "document.querySelector('#browserPath').value==="+JsonSerializer.Serialize(marker));
        // Read back an independently loaded configuration, rather than trusting a DOM-only theme change.
        var disk=await store.LoadAsync();
        if(disk.BrowserPath!=marker)throw new InvalidOperationException("配置反序列化回读不一致。");
        foreach(var oldTheme in new[]{"dArK","Graphite","Ink","Light"})
        {
            await webView.ExecuteScriptAsync($"window.launcherUi.setTheme({JsonSerializer.Serialize(oldTheme)})");
            await ReactCheckAsync("前端兼容旧主题 "+oldTheme, "document.documentElement.dataset.theme==='gold'");
            if(!LauncherTheme.TryParse(oldTheme,out var activeTheme)||activeTheme!="Gold"||LauncherTheme.UiName(oldTheme)!="gold")
                throw new InvalidOperationException("旧主题兼容失败："+oldTheme);
        }
        if(new AppSettings().Theme!=LauncherTheme.Default)
            throw new InvalidOperationException("旧主题/新默认主题兼容失败。");
        var previous=settings.Theme;
        SetUiTheme("dArK");await WaitReactConfigAsync(s=>s.Theme=="Gold","旧深色主题升级到黑曜鎏金");
        var lightRejected=false;
        try{await DispatchUiCommandAsync("settings.setTheme",JsonSerializer.SerializeToElement(new{theme="Light"}));}
        catch(ArgumentException){lightRejected=true;}
        if(!lightRejected)throw new InvalidOperationException("主动选择已下线 Light 主题未被拒绝。");
        reactChecks.Add(new{name="主动选择已下线 Light 主题被拒绝",passed=true});
        LauncherTheme.TryParse(previous,out var normalizedPrevious);
        SetUiTheme(normalizedPrevious);await WaitReactConfigAsync(s=>s.Theme==normalizedPrevious,"恢复主题设置");
        await CheckReactSettingAcknowledgementsAsync();
    }

    private async Task CheckReactCanvasFrameAsync()
    {
        using var listener=new System.Net.Sockets.TcpListener(System.Net.IPAddress.Loopback,0);
        listener.Start();
        var address=$"http://127.0.0.1:{((System.Net.IPEndPoint)listener.LocalEndpoint).Port}/";
        var core=webView.CoreWebView2;var responseStatus=0;var permissionProbeStatus=0;var responseUrl="";var loopbackPermissionRequests=0;var loopbackPermissionDenied=0;var loopbackPermissionPersistenceEnabled=0;
        var canvasReady=false;
        const string fixtureHtml="<!doctype html><html><head><link rel='stylesheet' href='/permission-check.css'></head><body><canvas></canvas><script type='module' src='/app.js'></script></body></html>";
        const string fixtureModule="""
            const canvas = document.querySelector('canvas');
            const context = canvas.getContext('2d');
            context.fillRect(0,0,10,10);
            if (context.getImageData(1,1,1,1).data[3] === 255) await fetch('/canvas-ready');
            """;
        const string fixtureCss="body { color: #222; }";
        using var stopServer=new CancellationTokenSource();
        var fixtureRequests=new System.Collections.Concurrent.ConcurrentQueue<string>();
        var fixtureServerErrors=new System.Collections.Concurrent.ConcurrentQueue<string>();
        var fixtureClients=new System.Collections.Concurrent.ConcurrentBag<Task>();
        async Task ServeFixtureClientAsync(System.Net.Sockets.TcpClient client)
        {
            using(client)
            {
                try
                {
                    fixtureRequests.Enqueue("accepted");
                    using var stream=client.GetStream();
                    using var reader=new StreamReader(stream,System.Text.Encoding.ASCII);
                    var requestLine=await reader.ReadLineAsync(stopServer.Token);
                    if(string.IsNullOrEmpty(requestLine))return;
                    var path=requestLine.Split(' ',3)[1];
                    fixtureRequests.Enqueue(path);
                    var crossSite=false;
                    string? hostHeader=null;
                    string? originHeader=null;
                    while(await reader.ReadLineAsync(stopServer.Token) is { Length: >0 } header)
                    {
                        if(header.Equals("Sec-Fetch-Site: cross-site",StringComparison.OrdinalIgnoreCase))crossSite=true;
                        else if(header.StartsWith("Host:",StringComparison.OrdinalIgnoreCase))hostHeader=header[5..].Trim();
                        else if(header.StartsWith("Origin:",StringComparison.OrdinalIgnoreCase))originHeader=header[7..].Trim();
                    }
                    crossSite|=originHeader is not null&&hostHeader is not null
                        &&!originHeader.Equals("http://"+hostHeader,StringComparison.OrdinalIgnoreCase);
                    fixtureRequests.Enqueue($"headers host={hostHeader} origin={originHeader} cross={crossSite}");
                    var (contentType,content)=path switch
                    {
                        "/permission-check.css" => ("text/css",fixtureCss),
                        "/app.js" => ("text/javascript",fixtureModule),
                        "/canvas-ready" => ("text/plain","ok"),
                        _ => ("text/html",fixtureHtml)
                    };
                    var status=crossSite?"403 Forbidden":"200 OK";
                    var body=System.Text.Encoding.UTF8.GetBytes(crossSite?"":content);
                    var responseHeaders=System.Text.Encoding.ASCII.GetBytes($"HTTP/1.1 {status}\r\nContent-Type: {contentType}; charset=utf-8\r\nContent-Length: {body.Length}\r\nConnection: close\r\n\r\n");
                    await stream.WriteAsync(responseHeaders,stopServer.Token);
                    await stream.WriteAsync(body,stopServer.Token);
                    await stream.FlushAsync(stopServer.Token);
                }
                catch(IOException)when(!stopServer.IsCancellationRequested){}
                catch(System.Net.Sockets.SocketException)when(!stopServer.IsCancellationRequested){}
                catch(ObjectDisposedException)when(!stopServer.IsCancellationRequested){}
                catch(Exception ex)when(!stopServer.IsCancellationRequested){fixtureServerErrors.Enqueue(ex.ToString());}
            }
        }
        var fixtureServer=Task.Run(async()=>
        {
            try
            {
                while(true)
                {
                    var client=await listener.AcceptTcpClientAsync(stopServer.Token);
                    fixtureClients.Add(ServeFixtureClientAsync(client));
                }
            }
            catch(OperationCanceledException) when(stopServer.IsCancellationRequested){}
        });
        void RecordComfyResponse(object? sender,CoreWebView2WebResourceResponseReceivedEventArgs e)
        {
            if(e.Request.Uri==address){responseStatus=e.Response.StatusCode;responseUrl=e.Request.Uri;}
            if(e.Request.Uri==address+"canvas-ready")canvasReady=e.Response.StatusCode==200;
            if(e.Request.Uri==new Uri(new Uri(address),"permission-check.css").AbsoluteUri)permissionProbeStatus=e.Response.StatusCode;
        }
        void RecordPermissionDecision(object? sender,CoreWebView2PermissionRequestedEventArgs e)
        {
            if(e.PermissionKind==CoreWebView2PermissionKind.LoopbackNetwork)
            {
                loopbackPermissionRequests++;
                if(e.State!=CoreWebView2PermissionState.Allow)loopbackPermissionDenied++;
                if(e.SavesInProfile)loopbackPermissionPersistenceEnabled++;
            }
        }
        core.WebResourceResponseReceived+=RecordComfyResponse;
        core.PermissionRequested+=RecordPermissionDecision;
        canvasPermissionTestAddress=new Uri(address);
        try
        {
            PostUi(new{type="snapshot",state=new{running=true,launchState="Running",comfyAddress=address}});
            await ReactNavigateAsync("canvas");
            PostUi(new { type = "canvas.select", tab = "comfy" });
            await WaitForUiAsync("document.querySelector('#comfyCanvas')?.src==="+JsonSerializer.Serialize(address));
            var fixtureWatch=Stopwatch.StartNew();
            while(fixtureWatch.Elapsed<TimeSpan.FromSeconds(15)
                && (responseStatus==0||!canvasReady||permissionProbeStatus==0||!fixtureRequests.Any(item=>item=="/permission-check.css")))
                await Task.Delay(50);
            if(responseStatus!=200||responseUrl!=address)
                throw new InvalidOperationException($"WebView2 ComfyUI iframe 未成功返回 HTTP 200：status={responseStatus}, url={responseUrl}, fixture={string.Join(',',fixtureRequests)}, serverErrors={string.Join('|',fixtureServerErrors)}。");
            if(permissionProbeStatus!=200||loopbackPermissionDenied>0)
                throw new InvalidOperationException($"ComfyUI iframe 无法访问本机回环服务：probeStatus={permissionProbeStatus}, permissionRequests={loopbackPermissionRequests}, denied={loopbackPermissionDenied}。");
            if(loopbackPermissionPersistenceEnabled>0)
                throw new InvalidOperationException("LoopbackNetwork 决策仍会写入 WebView2 配置，可能在后续版本重放旧拒绝状态。");
            if(!canvasReady)throw new InvalidOperationException("隔离画布模块未完成绘制或同源接口访问失败。");
            reactChecks.Add(new{name="启用 ComfyUI 跨站检查时加载画布模块、绘制并访问接口",passed=true});
            await ReactCheckAsync("ComfyUI iframe 委派本机网络访问权限","document.querySelector('#comfyCanvas')?.getAttribute('allow')?.includes('local-network-access')===true");
            reactChecks.Add(new{name="ComfyUI iframe 成功访问隔离本机回环接口",passed=true,result=new{permissionProbeStatus,loopbackPermissionRequests,loopbackPermissionDenied,loopbackPermissionPersistenceEnabled}});
            reactChecks.Add(new{name="WebView2 使用隔离 loopback 服务加载 ComfyUI iframe",passed=true});
        }
        finally
        {
            stopServer.Cancel();
            await fixtureServer.WaitAsync(TimeSpan.FromSeconds(2));
            await Task.WhenAll(fixtureClients).WaitAsync(TimeSpan.FromSeconds(2));
            core.WebResourceResponseReceived-=RecordComfyResponse;
            core.PermissionRequested-=RecordPermissionDecision;
            canvasPermissionTestAddress=null;
            PostUi(new { type = "canvas.select", tab = "tela" });
            PostUiSnapshot();await ReactNavigateAsync("home");
        }
    }

    private async Task CheckReactTelaCanvasAsync()
    {
        var fixtureId = Guid.NewGuid().ToString("N");
        var media = Path.Combine(LauncherPaths.MediaLibraryRoot(InstallationRoot), fixtureId);
        var models = ModsLibrary.Root(InstallationRoot);
        var modelName = "react_h3_" + fixtureId + ".safetensors";
        var modelPath = Path.Combine(models, "diffusion_models", modelName);
        var upscalerPath = Path.Combine(models, "latent_upscale_models", modelName);
        var mediaNames = new[] { $"React 参考图 {fixtureId}.png", $"React 参考视频 {fixtureId}.mp4", $"React 参考音频 {fixtureId}.wav" };
        var files = mediaNames.Select(name => Path.Combine(media, name)).Append(modelPath).Append(upscalerPath).ToArray();
        foreach (var path in files)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            using var placeholder = File.Open(path, FileMode.CreateNew);
        }
        try
        {
            await ReactNavigateAsync("canvas");
            await ReactCheckAsync("Tela 是工作画布默认首选页", "document.querySelector('.canvas-hub-tabs [role=tab]')?.getAttribute('aria-selected')==='true' && document.querySelector('.canvas-hub-tabs [role=tab]')?.textContent.includes('Tela 视频')===true");
            await ReactCheckAsync("Tela 生成模式选择栏保留可点击高度", "document.querySelector('.tela-mode-tabs')?.getBoundingClientRect().height>=32 && document.querySelectorAll('.tela-mode-tabs [role=tab]').length===3");
            await webView.ExecuteScriptAsync("[...document.querySelectorAll('.tela-panel button')].find(button=>button.textContent.includes('选择素材')).click()");
            var assetsReady = JsonSerializer.Serialize(mediaNames) +
                ".every(name=>[...document.querySelectorAll('.tela-library-grid button strong')].some(item=>item.textContent===name))";
            var modelsReady = "['Tela 模型','二采放大模型'].every(label=>[...document.querySelector('select[aria-label=\"'+label+'\"]').options].some(option=>option.value===" + JsonSerializer.Serialize(modelName) + "))";
            await WaitForUiAsync(assetsReady + " && " + modelsReady);
            await ReactCheckAsync("Tela 读取共享素材和动态模型", assetsReady + " && " + modelsReady);
            await webView.ExecuteScriptAsync("document.querySelector('.tela-header-actions button').click()");
            await WaitForUiAsync("document.querySelector('.tela-update-panel')?.getClientRects().length>0");
            await ReactCheckAsync("Tela 版本管理展示手动更新选择", "document.querySelector('.tela-update-panel')?.getAttribute('aria-label')==='Tela 版本管理' && [...document.querySelectorAll('.tela-update-actions button')].some(x=>x.textContent.includes('检查更新'))");
            await webView.ExecuteScriptAsync("document.querySelector('.tela-header-actions button').click()");
            PostUi(new { type = "canvas.select", tab = "comfy" });
            await WaitForUiAsync("document.querySelector('.canvas-hub-tabs [role=tab]:nth-child(2)')?.getAttribute('aria-selected')==='true'");
            await ReactCheckAsync("ComfyUI 原画布保留为第二页签", "document.querySelectorAll('.canvas-hub-tabs [role=tab]').length===3 && document.querySelector('.canvas-hub-tabs [role=tab]:nth-child(2)')?.getAttribute('aria-label')==='ComfyUI 原版画布' && !!document.querySelector('#canvasStart')");
            await webView.ExecuteScriptAsync("document.querySelector('[data-canvas-tab=\"infinite\"]')?.click()");
            await WaitForUiAsync("document.querySelector('[data-canvas-tab=\"infinite\"]')?.getAttribute('aria-selected')==='true'");
            await ReactCheckAsync("无限画布页签和视图控件已挂载", "document.querySelector('.canvas-hub-tabs [role=tab]:nth-child(3)')?.getAttribute('aria-label')==='无限画布' && document.querySelector('[data-canvas-tab=\"infinite\"]')?.getAttribute('aria-selected')==='true' && !!document.querySelector('.infinite-canvas-viewport') && !!document.querySelector('.infinite-canvas-background') && !!document.querySelector('.infinite-canvas-controls') && document.querySelectorAll('.infinite-canvas-controls button').length===3");
        }
        finally
        {
            foreach (var path in files) File.Delete(path);
            Directory.Delete(media);
            await ReactNavigateAsync("home");
        }
    }

    private async Task CheckReactLaunchDestinationAsync()
    {
        var original=settings.LaunchDestination;
        var originalProfiles=settings.Profiles;
        var originalActiveProfileId=settings.ActiveProfileId;
        var fixtureRoot=Path.Combine(dataRoot,"react-launch-destination-fixture");
        var fixture=new EnvironmentProfile
        {
            Id=Guid.NewGuid().ToString("N"),
            Name="隔离启动目的地",
            RootPath=fixtureRoot,
            ComfyPath=fixtureRoot,
            PythonPath=Path.Combine(fixtureRoot,"python.exe")
        };
        try
        {
            settings.Profiles=[fixture];settings.ActiveProfileId=fixture.Id;await store.SaveAsync(settings);PostUiSnapshot();
            settings.LaunchDestination="canvas";await store.SaveAsync(settings);PostUiSnapshot();
            await ReactNavigateAsync("home");
            await ReactCheckAsync("旧设置默认启动到画布", "document.querySelector('[data-destination=canvas]')?.getAttribute('aria-pressed')==='true' && document.querySelector('[data-destination=browser]')?.getAttribute('aria-pressed')==='false'");
            await webView.ExecuteScriptAsync("document.querySelector('[data-destination=browser]').click()");
            await WaitReactConfigAsync(s=>s.LaunchDestination=="browser","浏览器目的地保存");
            await WaitForUiAsync("document.querySelector('[data-destination=browser]')?.getAttribute('aria-pressed')==='true'");
            await webView.ExecuteScriptAsync("document.querySelector('[data-destination=canvas]').click()");
            await WaitReactConfigAsync(s=>s.LaunchDestination=="canvas","画布目的地保存");
            await WaitForUiAsync("document.querySelector('[data-destination=canvas]')?.getAttribute('aria-pressed')==='true'");
            reactChecks.Add(new{name="启动目的地经 WebView2 桥保存并回显",passed=true});
        }
        finally
        {
            settings.LaunchDestination=original;settings.Profiles=originalProfiles;settings.ActiveProfileId=originalActiveProfileId;
            await store.SaveAsync(settings);PostUiSnapshot();
        }
    }

    private async Task CheckReactSettingAcknowledgementsAsync()
    {
        var profiles=settings.Profiles;
        var active=settings.ActiveProfileId;
        var first=new EnvironmentProfile{Id="react-ack-a",Name="隔离回执 A",ComfyPath=Path.Combine(dataRoot,"fixture-a")};
        var second=new EnvironmentProfile{Id="react-ack-b",Name="隔离回执 B",ComfyPath=Path.Combine(dataRoot,"fixture-b")};
        try
        {
            settings.Profiles=[first,second];settings.ActiveProfileId=first.Id;PostUiSnapshot();
            await ReactNavigateAsync("advanced");
            const string port="document.querySelector('[data-setting=port]')";
            await WaitForUiAsync(port+"?.value==='8188'");
            await webView.ExecuteScriptAsync(port+".focus();"+port+".select()");
            await webView.CoreWebView2.CallDevToolsProtocolMethodAsync("Input.insertText",JsonSerializer.Serialize(new{text="09000"}));
            await webView.ExecuteScriptAsync(port+".blur()");
            await WaitReactConfigAsync(s=>s.Profiles.First(p=>p.Id==first.Id).Launch.Port==9000,"规范化端口真实落盘");
            await WaitForUiAsync(port+".value==='9000'");
            await webView.ExecuteScriptAsync("document.querySelector('[data-command=\"settings.reset\"]').click()");
            await WaitReactConfigAsync(s=>s.Profiles.First(p=>p.Id==first.Id).Launch.Port==8188,"恢复启动参数真实落盘");
            await WaitForUiAsync(port+".value==='8188'");
            await webView.ExecuteScriptAsync(port+".focus();"+port+".blur()");
            await ReactPaintAsync();
            if(first.Launch.Port!=8188)throw new InvalidOperationException("旧草稿在恢复默认后重新提交。");
            settings.ActiveProfileId=second.Id;
            foreach(var command in new[]{"environment.save","settings.setValue","settings.reset","environment.remove"})
            {
                var rejected=false;
                try{await DispatchUiCommandAsync(command,JsonSerializer.SerializeToElement(new{profileId=first.Id,scope="launch",name="port",value="9001",comfyPath="old-environment"}));}
                catch(InvalidOperationException){rejected=true;}
                if(!rejected)throw new InvalidOperationException("旧环境操作未被拒绝："+command);
            }
            if(second.ComfyPath!=Path.Combine(dataRoot,"fixture-b")||second.Launch.Port!=8188||settings.Profiles.Count!=2)
                throw new InvalidOperationException("过期页面修改了新环境。");
            reactChecks.Add(new{name="真实规范化回执、恢复默认和四类过期环境写入拒绝",passed=true});
        }
        finally{settings.Profiles=profiles;settings.ActiveProfileId=active;Save();PostUiSnapshot();await ReactNavigateAsync("settings");}
    }

    private async Task CheckReactRapidNavigationAsync(string theme)
    {
        await ReactValueAsync("(()=>{window.__reactTransitions=[];window.__reactSample=true;const step=()=>{if(!window.__reactSample)return;const p=[...document.querySelectorAll('.page')];window.__reactTransitions.push({active:p.filter(x=>x.classList.contains('active')).length,visible:p.filter(x=>!x.hidden).length,safe:p.every(x=>x.classList.contains('active')||x.inert)});requestAnimationFrame(step)};requestAnimationFrame(step);return true})()");
        try
        {
            foreach(var target in new[]{"home","settings","versions","settings","console","advanced","home","python","home"})
            {await webView.ExecuteScriptAsync("window.launcherUi.navigate("+JsonSerializer.Serialize(target)+")");await Task.Delay(27);}
            await ReactNavigateAsync("home");
            await ReactCheckAsync(theme+"/快切只保留最新目标和至多两层", "window.__reactTransitions.length>2 && window.__reactTransitions.every(x=>x.active===1 && x.visible<=2 && x.safe) && document.querySelector('#page-home').classList.contains('active') && window.__reactPageNodes.every(x=>x.isConnected)");
        }
        finally{await webView.ExecuteScriptAsync("window.__reactSample=false");}
    }

    private async Task CheckReactLogsAsync()
    {
        await ReactNavigateAsync("home");
        await webView.ExecuteScriptAsync("document.querySelector('#page-home').scrollTop=0");
        var logs=Enumerable.Range(1,180).Select(i=>"React 宿主日志 "+i).ToArray();
        PostUi(new{type="logs",logs});await ReactPaintAsync();
        await ReactCheckAsync("后台日志不抢当前页滚动", "document.querySelector('#page-home').classList.contains('active') && document.querySelector('#page-home').scrollTop===0");
        await ReactNavigateAsync("console");
        const string atTail="(()=>{const e=document.querySelector('#page-console');return !!e && e.scrollTop+e.clientHeight>=e.scrollHeight-3})()";
        await WaitForUiAsync("document.querySelector('#consoleOutput')?.textContent.endsWith('React 宿主日志 180')===true && "+atTail);
        AppendLog("真实 appendLog 桥");
        await WaitForUiAsync("document.querySelector('#consoleOutput')?.textContent.endsWith('真实 appendLog 桥')===true && "+atTail);
        PostUi(new{type="log",line="真实 PostWebMessage 桥"});
        await WaitForUiAsync("document.querySelector('#consoleOutput')?.textContent.endsWith('真实 PostWebMessage 桥')===true && "+atTail);
        await webView.ExecuteScriptAsync("document.querySelector('[data-command=\"console.clear\"]').click()");
        await WaitForUiAsync("document.querySelector('#consoleOutput').textContent==='等待新的运行日志…'");
        reactChecks.Add(new{name="后台/前台日志、跟随尾部、真实清空命令",passed=true});
    }

    private async Task CheckReactProgressAsync()
    {
        PostUi(new{type="progress",operation="pluginUpdate",title="插件更新",detail="正在更新插件"});
        await WaitForUiAsync("!document.querySelector('#dependencyProgress').hidden && !!document.querySelector('#dependencyName')");
        await ReactCheckAsync("进度 portal 挂载全部字段", "['Name','Detail','Track','Fill','Percent','Speed','Eta'].every(k=>!!document.querySelector('#dependency'+k)) && !!document.querySelector('#progressCancel')");
        PostLauncherProgress("下载启动器更新",42,2*1048576,30);
        await WaitForUiAsync("document.querySelector('#dependencyName')?.textContent.startsWith('启动器更新')===true && document.querySelector('#dependencyPercent').textContent==='下载进度 42%'");
        PostUi(new{type="progressDone",operation="launcherUpdate"});
        await WaitForUiAsync("document.querySelector('#dependencyName')?.textContent==='插件更新'");
        PostUi(new{type="progressDone"});await ReactPaintAsync();
        await ReactCheckAsync("结束一个任务保留并发任务", "!document.querySelector('#dependencyProgress').hidden && document.querySelector('#dependencyName').textContent==='插件更新'");
        PostUi(new{type="progressDone",operation="pluginUpdate"});
        await WaitForUiAsync("document.querySelector('#dependencyProgress').hidden && !document.querySelector('#dependencyName')");
        using(var cancel=new CancellationTokenSource())
        {
            taskCancellation=cancel;
            try
            {
                await WithPluginProgressAsync("取消插件下载测试",async log=>{
                    await WaitForUiAsync("!document.querySelector('#dependencyProgress').hidden && !!document.querySelector('#progressCancel')");
                    log("Receiving objects: 42% (42/100)");
                    await WaitForUiAsync("document.querySelector('#dependencyDetail')?.textContent==='下载插件代码' && document.querySelector('#dependencyPercent').textContent==='当前阶段 42%'");
                    log("Resolving deltas: 18% (18/100)");
                    await WaitForUiAsync("document.querySelector('#dependencyDetail')?.textContent==='整理插件文件' && document.querySelector('#dependencyPercent').textContent==='当前阶段 18%'");
                    await webView.ExecuteScriptAsync("document.querySelector('#progressCancel').click()");
                    for(var i=0;i<100&&!cancel.IsCancellationRequested;i++)await Task.Delay(20);
                    if(!cancel.IsCancellationRequested)throw new InvalidOperationException("React 取消按钮没有传到真实宿主任务。");
                });
            }
            finally{taskCancellation=null;}
        }
        await WaitForUiAsync("document.querySelector('#dependencyProgress').hidden && !document.querySelector('#dependencyName')");
        reactChecks.Add(new{name="共享进度并发恢复、Git 阶段、取消令牌和关闭",passed=true});
    }

    private async Task CheckReactLongErrorAsync(string theme,string directory)
    {
        await ReactNavigateAsync("home");
        var raw="命令失败 (1)：ERROR: Could not install torch\n"+string.Concat(Enumerable.Repeat("WARNING: Retrying pip download\n",800))+"https://mirror.invalid/"+new string('x',8192);
        ReportWebUiError(new InvalidOperationException(raw));
        await WaitForUiAsync("document.querySelector('#toast').classList.contains('visible')");
        await ReactCheckAsync(theme+"/长错误摘要和完整控制台", "(()=>{const s=document.querySelector('#statusText').textContent,t=document.querySelector('#toast').textContent;return [s,t].every(x=>x.includes('命令失败 (1)')&&x.length<=120&&!/[\\r\\n]/.test(x))&&document.querySelector('#consoleOutput').textContent.endsWith("+JsonSerializer.Serialize("错误："+raw)+")})()");
        await using(var png=File.Create(Path.Combine(directory,"long-error.png")))await webView.CoreWebView2.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png,png);
        var layout=await ReactValueAsync("""
            (()=>{const t=document.querySelector('#toast').getBoundingClientRect(),s=document.querySelector('#statusText').getBoundingClientRect(),f=document.querySelector('.statusbar').getBoundingClientRect();
              const buttons=[...document.querySelectorAll('#homeStart,#stopButton')].map(e=>{const b=e.getBoundingClientRect();return {id:e.id,disabled:e.disabled,rect:b.toJSON(),
                separate:b.right<=t.left||b.left>=t.right||b.bottom<=t.top||b.top>=t.bottom,
                fits:b.width>0&&b.height>0&&b.left>=0&&b.right<=innerWidth+1&&b.top>=0&&b.bottom<=innerHeight+1,
                hit:e.disabled||e.contains(document.elementFromPoint(b.x+b.width/2,b.y+b.height/2))};});
              const result={width:innerWidth,height:innerHeight,dpr:devicePixelRatio,toast:t.toJSON(),status:s.toJSON(),footer:f.toJSON(),buttons,
                flags:{toastFits:t.height<=80&&t.left>=0&&t.right<=innerWidth+1&&t.top>=0,statusFits:s.top>=f.top-1&&s.bottom<=f.bottom+1,buttonsClear:buttons.length>0&&buttons.every(b=>b.separate&&b.fits&&b.hit)}};
              window.__reactErrorLayout=result;return result;})()
            """);
        reactChecks.Add(new{name=theme+"/错误布局几何",layout});
        await ReactCheckAsync(theme+"/错误不遮挡首页操作", "Object.values(window.__reactErrorLayout.flags).every(Boolean)");
        foreach(var sample in new[]{new DependencyInstallProgress("torch.whl","https://mirror.invalid/torch.whl",raw,null),new("torch.whl","下载并安装 PyTorch",raw,63,2.5*1048576,120),new("next.whl","WARNING: Retrying",raw,2,1048576,38),new("next.whl","执行环境健康检查",raw,100)})
        {
            PostProgress(sample);await ReactPaintAsync();
            await WaitForUiAsync("!!document.querySelector('#dependencyTrack')");
            var expected=sample.Percent==100?100:sample.Percent==null?0:63;
            await ReactCheckAsync(theme+"/初始化进度 "+sample.Detail, "(()=>{const c=document.querySelector('.launcher-runtime-progress-card'),b=c.getBoundingClientRect(),p=document.querySelector('#dependencyTrack'),f=document.querySelector('#dependencyFill');return !/(https:|\\.whl|WARNING|Retrying)/.test(c.textContent)&&b.top>=0&&b.bottom<=innerHeight+1&&b.left>=0&&b.right<=innerWidth+1&&c.scrollWidth<=c.clientWidth+1&&p.getAttribute('aria-valuenow')==='"+expected+"'&&f.style.width==='"+expected+"%'&&getComputedStyle(f).animationName==='none'})()");
        }
        PostUi(new{type="progressDone"});await WaitForUiAsync("document.querySelector('#dependencyProgress').hidden && !document.querySelector('#dependencyName')");
        SetStatus("宿主验收");
    }

    private async Task CheckReactUpdateAsync()
    {
        await ReactNavigateAsync("settings");
        SetUpdateMessage("当前已是最新版本 "+AppVersion);
        await WaitForUiAsync("document.querySelector('#launcherUpdateStatus')?.textContent.includes('已是最新版本')===true");
        var before=await ReactValueAsync("document.querySelector('#toast').textContent");
        SetUpdateMessage("自动静默检查完成");await ReactPaintAsync();
        await ReactCheckAsync("自动更新检查静默", "document.querySelector('#toast').textContent==="+JsonSerializer.Serialize(before.GetString()));
        SetUpdateMessage("手动检查：当前已是最新版本",notify:true);
        await WaitForUiAsync("document.querySelector('#toast').textContent.includes('手动检查')");
        updateBusy=true;SetUpdateMessage("正在下载测试版本");
        await WaitForUiAsync("document.querySelector('[data-command=\"launcher.checkUpdate\"]').disabled");
        updateBusy=false;SetUpdateMessage("检查更新失败：测试连接超时",notify:true);
        await WaitForUiAsync("!document.querySelector('[data-command=\"launcher.checkUpdate\"]').disabled && document.querySelector('#toast').textContent.includes('连接超时')");
        reactChecks.Add(new{name="更新状态、静默自动提示、手动反馈和忙碌锁定",passed=true});
    }

    private async Task CheckReactNavigationAsync()
    {
        foreach(var launchState in new[]{"Starting","Running","Stopped"})
        {
            PostUi(new{type="status",message="启动控件状态检查",running=launchState=="Running",launchState});await ReactPaintAsync();
            var control=launchState=="Stopped"
                ?"document.querySelector('#stopButton')===null && !!document.querySelector('#homeStart')"
                :"!!document.querySelector('#stopButton') && document.querySelector('#stopButton').disabled===false";
            await ReactCheckAsync("停止按钮状态/"+launchState,control);
        }
        PostUiSnapshot();
        await ReactNavigateAsync("home");
        var count=0;
        void Count(object? sender,CoreWebView2WebMessageReceivedEventArgs e)
        {using var d=JsonDocument.Parse(e.WebMessageAsJson);if(d.RootElement.TryGetProperty("command",out var c)&&c.GetString()=="plugins.refresh")count++;}
        webView.CoreWebView2.WebMessageReceived+=Count;
        try
        {
            await ReactNavigateAsync("plugins");
            await Task.Delay(400);
            ExpectNoRefresh();
            PostUiSnapshot();await ReactPaintAsync();
            ExpectNoRefresh();
            await webView.ExecuteScriptAsync("window.dispatchEvent(new PageTransitionEvent('pageshow',{persisted:true}))");
            await Task.Delay(300);
            ExpectNoRefresh();
        }
        finally{webView.CoreWebView2.WebMessageReceived-=Count;}
        await ReactNavigateAsync("home");
        var initialExpanded=(await ReactValueAsync("document.querySelector('.navigation-toggle').getAttribute('aria-expanded')==='true'")).GetBoolean();
        foreach(var toggle in Enumerable.Range(0,6))
        {await webView.ExecuteScriptAsync("document.querySelector('.navigation-toggle').click()");await Task.Delay(27);}
        var expectedExpanded=initialExpanded?"true":"false";
        var toggledExpanded=initialExpanded?"false":"true";
        await WaitForUiAsync("document.querySelector('.navigation-toggle').getAttribute('aria-expanded')==='"+expectedExpanded+"'");
        await ReactCheckAsync("侧栏连续反向保持最终状态", "document.querySelector('.navigation-toggle').getAttribute('aria-expanded')==='"+expectedExpanded+"'");
        await webView.ExecuteScriptAsync("document.querySelector('.navigation-toggle').click()");
        await WaitForUiAsync("document.querySelector('.navigation-toggle').getAttribute('aria-expanded')==='"+toggledExpanded+"'");
        await ReactCheckAsync("切换侧栏时页面仍然可见", "document.querySelector('#page-home').classList.contains('active') && document.querySelector('.navigation-toggle').getAttribute('aria-expanded')==='"+toggledExpanded+"'");
        await webView.ExecuteScriptAsync("document.querySelector('.navigation-toggle').click();document.querySelector('[data-route=settings]').click()");
        await WaitForUiAsync("document.querySelector('#page-settings').classList.contains('active')");
        await ReactCheckAsync("重新打开导航并切换设置页", "document.querySelector('.rail-button[aria-current=page]').dataset.route==='settings'");
        reactChecks.Add(new{name="导航按钮、插件进入/恢复不触发联网刷新",passed=true});
        void ExpectNoRefresh()
        {if(count!=0)throw new InvalidOperationException($"插件页不应自动联网刷新，实际 {count} 次。");}
    }

    private async Task CheckReactResourcesAsync()
    {
        await ReactCheckAsync("生产模块和本地资源", "(()=>{const nodes=[...document.querySelectorAll('script[src],link[rel=stylesheet],img[src]')];return !!document.querySelector('script[type=module]')&&nodes.every(e=>{const origin=new URL(e.src||e.href,location.href).origin;return origin===location.origin||(e.tagName==='IMG'&&(origin==='https://materials.launcher.local'||origin==='https://outputs.launcher.local'))})&&[...document.images].every(i=>i.complete&&i.naturalWidth>0)&&!document.querySelector('script[src*=preview-host]')&&!!document.querySelector('meta[http-equiv=\"Content-Security-Policy\"]')})()");
        var resources=await ReactValueAsync("performance.getEntriesByType('resource').map(x=>x.name)");
        foreach(var entry in resources.EnumerateArray())
            if(Uri.TryCreate(entry.GetString(),UriKind.Absolute,out var uri)&&uri.Scheme is "http" or "https"&&uri.Host!=UiHostName
                &&!(uri.Scheme=="https"&&uri.Port==443&&uri.Host is MaterialLibraryService.ImageHost or MaterialOutputService.ImageHost))
                throw new InvalidOperationException("React 运行时请求了远程资源："+uri);
        await ReactCheckAsync("页面仍无重复节点或退出层命中", "window.__reactPageNodes.every(x=>x.isConnected) && document.querySelectorAll('.page.active').length===1 && [...document.querySelectorAll('.page:not(.active)')].every(x=>x.inert)");
    }

    private async Task CheckReactReloadAsync(string originalTheme)
    {
        settings.Theme=originalTheme;SetTheme(originalTheme);await store.SaveAsync(settings);await ReactPaintAsync();
        var initial=LauncherTheme.UiName(originalTheme);
        var storedTheme=initial=="gold"?"nebula":"gold";
        await webView.ExecuteScriptAsync("localStorage.setItem('chuangjie-launcher-theme',"+JsonSerializer.Serialize(storedTheme)+")");
        var loaded=new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
        void Completed(object? sender,CoreWebView2NavigationCompletedEventArgs e)
        {if(e.IsSuccess)loaded.TrySetResult(true);else loaded.TrySetException(new IOException("重载失败："+e.WebErrorStatus));}
        webView.NavigationCompleted+=Completed;
        // Motion 15's useReducedMotion snapshots the media value at mount. Emulate before
        // a new document, as a user starting with the system preference enabled would.
        await webView.CoreWebView2.CallDevToolsProtocolMethodAsync("Emulation.setEmulatedMedia","""
            {"features":[{"name":"prefers-reduced-motion","value":"reduce"}]}
            """);
        try{webView.Reload();await loaded.Task.WaitAsync(TimeSpan.FromSeconds(20));}
        finally{webView.NavigationCompleted-=Completed;}
        await WaitForUiAsync("window.launcherUi?.version==='react-v3'");await ReactPaintAsync();
        await ReactCheckAsync("重载首帧仍以 settings 为准而非 localStorage", "window.launcherInitialTheme==="+JsonSerializer.Serialize(initial)+" && window.__launcherHostDiagnostics.firstTheme==="+JsonSerializer.Serialize(initial)+" && document.documentElement.dataset.theme==="+JsonSerializer.Serialize(initial));
        await ReactCheckAsync("重载资源和脚本无异常", "(()=>{const d=window.__launcherHostDiagnostics;return !d.errors.length&&!d.rejections.length&&!d.resourceErrors.length})()");
        try
        {
            await ReactNavigateAsync("settings");
            await ReactCheckAsync("挂载前减少动画偏好取消位移", "matchMedia('(prefers-reduced-motion: reduce)').matches && document.querySelector('.launcher').dataset.reducedMotion==='true' && [...document.querySelectorAll('.page')].filter(p=>!p.hidden).every(p=>{const t=getComputedStyle(p).transform;return t==='none'||Math.abs(new DOMMatrix(t).m42)<0.01})");
            PostUi(new{type="progress",operation="pluginUpdate",title="减少动画测试",detail="正在连接"});
            await WaitForUiAsync("!!document.querySelector('#dependencyFill')");
            await ReactCheckAsync("减少动画关闭不定进度动画", "getComputedStyle(document.querySelector('#dependencyFill')).animationName==='none'");
            PostUi(new{type="progressDone",operation="pluginUpdate"});
            await WaitForUiAsync("document.querySelector('#dependencyProgress').hidden && !document.querySelector('#dependencyName')");
        }
        finally{await webView.CoreWebView2.CallDevToolsProtocolMethodAsync("Emulation.setEmulatedMedia","{\"features\":[]}");}
    }

    private async Task CheckReactComponentCacheAsync(string directory)
    {
        var originalManager=componentManager;var original=settings.ActiveProfileId;
        var root=Path.Combine(dataRoot,"react-component-fixture",Guid.NewGuid().ToString("N"));Directory.CreateDirectory(root);
        var first=new EnvironmentProfile{Id="react-component-first",ComfyPath=root,RootPath=root,PythonPath=Path.Combine(root,"first.exe")};
        var second=first with{Id="react-component-second",PythonPath=Path.Combine(root,"second.exe")};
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
            PostUiSnapshot();await ReactNavigateAsync("python");
            await WaitForUiAsync("document.querySelector('#pythonRows').textContent.includes('cached-choice') && document.querySelector('#pythonStatus').textContent.includes('后台更新')");
            hold.SetResult(new(){PythonPath=first.PythonPath,PythonVersion="3.13.11",Packages=[new("cached-package","1.0")]});
            await WaitForUiAsync("document.querySelector('#pythonStatus').textContent.includes('fixture-offline') && document.querySelector('#pythonRows').textContent.includes('cached-choice')");
            foreach(var c in ComponentRefreshCoordinator.Components.Where(component=>component!="packages"))
            {
                await ReactNavigateAsync(c);
                await ReactCheckAsync(c+"/环境管理分级页签", "document.querySelector('#versionTabs').getClientRects().length>0 && document.querySelector('#mainNavigation [data-route=versions]')?.getAttribute('aria-current')==='page' && [...document.querySelectorAll('#versionTabs [role=tab]')].map(tab=>tab.textContent).join('|')==='ComfyUI 内核|环境设置|Python|CUDA|Git'");
            }
            fail=false;manager.Invalidate();await manager.RefreshAsync();await ReactNavigateAsync("python");
            await WaitForUiAsync("document.querySelector('#pythonRows').textContent.includes('无适用版本')");
            settings.ActiveProfileId=second.Id;PostUiSnapshot();
            await WaitForUiAsync("!document.querySelector('#pythonRows').textContent.includes('cached-choice') && !document.querySelector('#page-packages')");
            await ReactNavigateAsync("home");
            await ReactCheckAsync("首页隐藏子页签", "document.querySelector('#versionTabs')===null || document.querySelector('#versionTabs').getClientRects().length===0");
            await File.WriteAllTextAsync(Path.Combine(directory,"component-cache-check.json"),JsonSerializer.Serialize(new{React=true,FixtureOnly=true,CacheImmediate=true,BackgroundLoading=true,OfflinePreservesRows=true,SuccessfulEmpty=true,EnvironmentIsolation=true,FiveSubtabs=true,HomeHidesSubtabs=true}));
        }
        finally
        {
            hold.TrySetCanceled();manager.Invalidate();settings.Profiles.Remove(first);settings.Profiles.Remove(second);settings.ActiveProfileId=original;componentManager=originalManager;PostUiSnapshot();
        }
    }

    private async Task WriteReactWindowFrameEvidenceAsync(string directory)
    {
        var failures=new List<string>();
        void Check(bool passed,string name){reactChecks.Add(new{name,passed});if(!passed)failures.Add(name);}
        var hwnd=new WindowInteropHelper(this).Handle;
        if(!GetWindowRect(hwnd,out var rect))throw new InvalidOperationException("无法读取隔离测试窗口边界。");
        var x=(rect.Left+rect.Right)/2;var y=(rect.Top+rect.Bottom)/2;
        var points=new[]{("left",rect.Left+1,y,10),("right",rect.Right-2,y,11),("top",x,rect.Top+1,12),("bottom",x,rect.Bottom-2,15),
            ("top-left",rect.Left+1,rect.Top+1,13),("top-right",rect.Right-2,rect.Top+1,14),("bottom-left",rect.Left+1,rect.Bottom-2,16),("bottom-right",rect.Right-2,rect.Bottom-2,17)};
        var hits=points.Select(p=>new{edge=p.Item1,expected=p.Item4,actual=(int)SendMessage(hwnd,0x0084,IntPtr.Zero,new IntPtr(unchecked((int)(((uint)p.Item3&0xffff)<<16|((uint)p.Item2&0xffff)))))}).ToArray();
        foreach(var hit in hits)Check(hit.actual==hit.expected,"窗口边缘命中/"+hit.edge);
        var styles=await ReactValueAsync("({drag:getComputedStyle(document.querySelector('#windowDragRegion')).getPropertyValue('app-region'),buttons:getComputedStyle(document.querySelector('.window-controls')).getPropertyValue('app-region'),titleHidden:getComputedStyle(document.querySelector('.titlebar')).display==='none'})");
        Check(nativeWindowFrameFallback||webView.CoreWebView2.Settings.IsNonClientRegionSupportEnabled,"WebView2 非客户区支持");
        Check(styles.GetProperty("drag").GetString()=="drag"&&styles.GetProperty("buttons").GetString()=="no-drag","标题栏拖动与按钮排除");
        Check(styles.GetProperty("titleHidden").GetBoolean()==nativeWindowFrameFallback,"系统边框与 React 标题栏互斥");
        if(nativeWindowFrameFallback)Check(WindowStyle==WindowStyle.SingleBorderWindow&&System.Windows.Shell.WindowChrome.GetWindowChrome(this)==null,"旧运行时使用系统边框");
        await ReactNavigateAsync("home");
        var width=Width;var height=Height;var sizes=new List<object>();
        try
        {
            foreach(var size in new[]{(MinWidth,MinHeight),(width+120,height+80)})
            {
                Width=size.Item1;Height=size.Item2;
                await Dispatcher.InvokeAsync(()=>UpdateLayout(),DispatcherPriority.ApplicationIdle);await ReactPaintAsync();
                var view=await ReactValueAsync("""
                    (()=>{const box=s=>document.querySelector(s).getBoundingClientRect(),footer=box('.statusbar'),work=box('.workspace-pages'),title=box('.titlebar'),surface=box('.route-surfaces');
                      return {width:innerWidth,height:innerHeight,footer:footer.toJSON(),workspace:work.toJSON(),title:title.toJSON(),surface:surface.toJSON(),
                        rootFits:document.documentElement.scrollWidth<=innerWidth+1&&document.documentElement.scrollHeight<=innerHeight+1,
                        shellControlsVisible:['.navigation-toggle','#workspaceTheme'].every(selector=>{
                          const bounds=box(selector);
                          return bounds.width>0&&bounds.height>0&&bounds.top>=0&&bounds.bottom<=innerHeight+1&&bounds.left>=0&&bounds.right<=innerWidth+1;
                        }),
                        workspaceFills:Math.abs(work.top-(window.launcherNativeWindowFrame?0:title.bottom))<1&&Math.abs(work.bottom-footer.top)<1&&surface.height>0,
                        homeStartVisible:(()=>{const e=document.querySelector('#homeStart'),b=e.getBoundingClientRect();return b.left>=work.left&&b.right<=work.right+1&&b.top>=work.top&&b.bottom<=work.bottom+1})()};})()
                    """);
                Check(Math.Abs(ActualWidth-size.Item1)<2&&Math.Abs(ActualHeight-size.Item2)<2,"WPF 响应尺寸变化");
                Check(view.GetProperty("shellControlsVisible").GetBoolean(),"窗口缩放后导航开关和主题入口可见");
                Check(view.GetProperty("rootFits").GetBoolean()&&view.GetProperty("workspaceFills").GetBoolean()&&view.GetProperty("homeStartVisible").GetBoolean(),"React 缩放内容填充且首页操作可见");
                var footer=view.GetProperty("footer");
                Check(Math.Abs(footer.GetProperty("height").GetDouble()-34)<1&&footer.GetProperty("bottom").GetDouble()<=view.GetProperty("height").GetDouble()+1,"缩放后状态栏 34px 且不溢出");
                sizes.Add(new{width=ActualWidth,height=ActualHeight,viewport=view});
            }
        }
        finally{Width=width;Height=height;await Dispatcher.InvokeAsync(()=>UpdateLayout(),DispatcherPriority.ApplicationIdle);}
        await webView.ExecuteScriptAsync("document.querySelector('[data-command=\"window.maximize\"]').click()");
        await WaitForWindowStateAsync(WindowState.Maximized);Check(webView.Margin==new Thickness(0),"最大化移除缩放留边");
        await webView.ExecuteScriptAsync("document.querySelector('[data-command=\"window.maximize\"]').click()");
        await WaitForWindowStateAsync(WindowState.Normal);Check(webView.Margin==new Thickness(nativeWindowFrameFallback?0:6),"还原恢复缩放留边");
        Check(Opacity==0&&!ShowActivated&&!ShowInTaskbar,"验收窗口保持透明且不激活");
        await File.WriteAllTextAsync(Path.Combine(directory,"window-frame-check.json"),JsonSerializer.Serialize(new{React=true,nativeWindowFrameFallback,legacyApiFailureSimulated=SimulateLegacyWindowRegions,styles,hits,sizes,maximizeRestoreBridge=true,interactiveDesktopDragTested=false,interactiveDesktopResizeTested=false,failures},new JsonSerializerOptions{WriteIndented=true}));
        if(failures.Count>0)throw new InvalidOperationException("React 窗口验收失败："+string.Join("；",failures));
    }
}

