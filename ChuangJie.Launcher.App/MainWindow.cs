﻿using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Shell;
using ChuangJie.Launcher.Core;
using Microsoft.Web.WebView2.Wpf;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow : Window
{
    private readonly ConfigStore store;
    private readonly AppSettings settings;
    private readonly string dataRoot;
    private readonly string? startupProfileId;
    private readonly bool testing;
    private readonly ProcessRunner runner=new();
    private readonly LaunchService launcher;
    private readonly ModuleRegistry modules=new();
    private readonly List<string> lines=[];
    private readonly StackPanel navigation=new();
    private readonly StackPanel tabs=new(){Orientation=Orientation.Horizontal};
    private readonly ContentControl page=new();
    private readonly WebView2 webView=new();
    private readonly TextBlock status=new(){FontSize=12,VerticalAlignment=VerticalAlignment.Center};
    private TextBox? console;
    private ComboBox? profilePicker;
    private CancellationTokenSource? taskCancellation;
    private bool busy,closing;
    private bool nativeWindowFrameFallback;
    public bool SimulateLegacyWindowRegions {get;set;}
    private string route="home";
    private string InstallationRoot=>LauncherPaths.InstallationRootFromData(dataRoot);
    public FrameworkElement Surface {get;}
    private static string AppVersion=>typeof(MainWindow).Assembly.GetName().Version?.ToString(3)??"未知";
    public static string[] TestRoutes=>["canvas","home","materials","material-output","models","advanced","environment","patches","versions","plugins","python","torch","packages","git","console","settings"];
    private EnvironmentProfile Profile=>settings.Profiles.FirstOrDefault(p=>p.Id==settings.ActiveProfileId)??throw new InvalidOperationException("请先在环境维护中添加或创建 ComfyUI 环境。");
    public MainWindow(ConfigStore store,AppSettings settings,string dataRoot,bool testing)
    {
        this.store=store;this.settings=settings;this.dataRoot=Path.GetFullPath(dataRoot);this.testing=testing;
        startupProfileId=settings.ActiveProfileId;
        Title="创界 ComfyUI 启动器 "+AppVersion;Width=1280;Height=800;MinWidth=1040;MinHeight=680;
        Icon=new BitmapImage(new Uri(Path.Combine(AppContext.BaseDirectory,"ui","launcher.png"),UriKind.Absolute));
        WindowStyle=WindowStyle.None;ResizeMode=ResizeMode.CanResize;WindowStartupLocation=WindowStartupLocation.CenterScreen;
        WindowChrome.SetWindowChrome(this,new WindowChrome { CaptionHeight=0,ResizeBorderThickness=new Thickness(6),CornerRadius=new CornerRadius(8),GlassFrameThickness=new Thickness(0) });
        launcher=new(runner);launcher.Log+=AppendLog;launcher.StatusChanged+=s=>Dispatcher.BeginInvoke(()=>
        {
            if(closing)return;
            SetStatus(s.Message);
            if(!testing&&!closing&&s.State is LaunchState.Stopped or LaunchState.Failed)
            {
                if(retryAvailableUpdate&&!updateInstalling)_=InstallLauncherUpdateAsync();
            }
        });
        SetTheme(settings.Theme);
        if(!testing)try{ModsLibrary.Prepare(InstallationRoot);}catch(Exception ex){AppendLog("创建 mods 模型目录失败："+ex.Message);}
        var root=new Grid();root.SetResourceReference(BackgroundProperty,"WindowBg");root.RowDefinitions.Add(new(){Height=new GridLength(46)});root.RowDefinitions.Add(new(){Height=new GridLength(1,GridUnitType.Star)});root.RowDefinitions.Add(new(){Height=new GridLength(28)});
        var title=new DockPanel{Margin=new Thickness(16,0,0,0),Background=Brushes.Transparent};
        var system=new StackPanel{Orientation=Orientation.Horizontal,HorizontalAlignment=HorizontalAlignment.Right};DockPanel.SetDock(system,Dock.Right);
        system.Children.Add(U.Button("—",()=>WindowState=WindowState.Minimized,flat:true));system.Children.Add(U.Button("□",()=>WindowState=WindowState==WindowState.Maximized?WindowState.Normal:WindowState.Maximized,flat:true));system.Children.Add(U.Button("×",Close,flat:true));foreach(var button in system.Children.OfType<Button>()){button.Width=42;button.Height=36;button.FontSize=17;}title.Children.Add(system);
        var caption=new StackPanel{Orientation=Orientation.Horizontal,VerticalAlignment=VerticalAlignment.Center};
        caption.Children.Add(new Border{Background=U.Brush("#3CA5F6"),CornerRadius=new CornerRadius(5),Width=24,Height=24,Child=new TextBlock{Text="创",FontSize=16,Foreground=Brushes.Black,HorizontalAlignment=HorizontalAlignment.Center,VerticalAlignment=VerticalAlignment.Center}});
        caption.Children.Add(new TextBlock{Text="创界 "+AppVersion,FontSize=19,Margin=new Thickness(10,0,0,0),VerticalAlignment=VerticalAlignment.Center});
        title.Children.Add(caption);title.PreviewMouseLeftButtonDown+=(_,e)=>{if(e.OriginalSource is DependencyObject source&&HasButtonAncestor(source))return;if(e.ClickCount==2)WindowState=WindowState==WindowState.Maximized?WindowState.Normal:WindowState.Maximized;else DragMove();};root.Children.Add(title);
        var body=new Grid();body.ColumnDefinitions.Add(new(){Width=new GridLength(80)});body.ColumnDefinitions.Add(new(){Width=new GridLength(1,GridUnitType.Star)});Grid.SetRow(body,1);root.Children.Add(body);
        var rail=new DockPanel();var bottom=new StackPanel();DockPanel.SetDock(bottom,Dock.Bottom);
        AddNav(bottom,"console","\uE756","控制台");AddNav(bottom,"settings","\uE713","设置");rail.Children.Add(bottom);
        AddNav(navigation,"home","\uE768","一键启动");AddNav(navigation,"advanced","\uE8A5","高级选项");AddNav(navigation,"versions","\uE81C","版本管理");rail.Children.Add(navigation);body.Children.Add(rail);
        var content=new Grid();content.SetResourceReference(BackgroundProperty,"PanelBg");content.RowDefinitions.Add(new(){Height=new GridLength(58)});content.RowDefinitions.Add(new(){Height=new GridLength(1,GridUnitType.Star)});Grid.SetColumn(content,1);body.Children.Add(content);
        var bar=new DockPanel{Margin=new Thickness(16,0,16,0)};var commands=new StackPanel{Orientation=Orientation.Horizontal,VerticalAlignment=VerticalAlignment.Center};DockPanel.SetDock(commands,Dock.Right);
        commands.Children.Add(U.Button("▷  一键启动",Start,flat:true));commands.Children.Add(U.Button("□  终止进程",Stop,flat:true));bar.Children.Add(commands);tabs.VerticalAlignment=VerticalAlignment.Stretch;bar.Children.Add(tabs);content.Children.Add(bar);
        Grid.SetRow(page,1);content.Children.Add(page);
        var footer=new DockPanel{Margin=new Thickness(16,0,16,0)};var footRight=new TextBlock{Text="ComfyUI  ·  独立环境管理",FontSize=11,VerticalAlignment=VerticalAlignment.Center};footRight.SetResourceReference(TextBlock.ForegroundProperty,"Muted");DockPanel.SetDock(footRight,Dock.Right);footer.Children.Add(footRight);status.Text="未运行";footer.Children.Add(status);Grid.SetRow(footer,2);root.Children.Add(footer);
        Content=Surface=root;
        Content=Surface=webView;
        // WebView2 owns a child HWND. Leave the chrome border outside it so
        // the host receives native edge/corner resize input at every DPI.
        SetResourceReference(BackgroundProperty,"WindowBg");
        void UpdateResizeBorder()=>webView.Margin=nativeWindowFrameFallback||WindowState==WindowState.Maximized?new Thickness(0):new Thickness(6);
        UpdateResizeBorder();
        StateChanged+=(_,_)=>UpdateResizeBorder();
        if(!testing)LoadModules();Navigate("home");Closing+=OnClosing;
        Loaded+=async (_,_)=>await InitializeWebUiAsync();
        if(!testing)ContentRendered+=async (_,_)=>
        {
            try{await webUiNavigation.Task;}catch{return;}
            if(startupUpdateChecked)return;
            startupUpdateChecked=true;
            shareMaintenance=MaintainSharesAsync();
            await StartupSequence.RunAsync(()=>CheckLauncherUpdatesAsync(),()=>{ContinueStartupDependencies();return Task.CompletedTask;});
        };
    }
    public bool SkipStartupUpdate {get;set;}
    private bool startupUpdateChecked,startupVersionReady,startupDependenciesStarted;
    private void ContinueStartupDependencies()
    {
        if(testing||closing||!startupVersionReady||startupDependenciesStarted)return;
        startupDependenciesStarted=true;
        if(settings.Profiles.Count==0)
        {
            AppendLog("请在“ComfyUI 内核”页选择“安装并初始化 ComfyUI”，或添加本机已有环境。");
            PostUiSnapshot();
            return;
        }
        AppendLog("可在 Python、CUDA 或 Git 页面手动安装环境依赖。");
        EnsureComponentContext(Profile);PostUiSnapshot();BeginAutomaticPluginUpdates();
    }
    private void BeginFirstRunSetup()
    {
        if(testing||busy||settings.Profiles.Count>0||closing)return;
        Run(async ct=>
        {
            try
            {
                var root=LauncherPaths.InstallationRootFromData(dataRoot);
                using var http=UpdateClient();
                var profile=await new EnvironmentBootstrapper(runner,http,nativeDownloads:true).InstallFirstAsync(root,settings.Network,AppendLog,ct,
                    item=>ReportDependencyProgress(item));
                settings.Profiles.Add(profile);settings.ActiveProfileId=profile.Id;
                await store.SaveAsync(settings,ct);
                await RefreshKernelCacheAsync(ct,quiet:true);
            }
            finally{if(!closing)PostUi(new{type="progressDone"});}
        },()=>{Navigate("versions");AppendLog("首次环境初始化完成，可以在内核页查看和切换版本。");});
    }
    private static bool HasButtonAncestor(DependencyObject source) { for(DependencyObject? p=source;p!=null;p=VisualTreeHelper.GetParent(p))if(p is Button)return true;return false; }
    private void AddNav(Panel target,string id,string glyph,string title)
    {
        var stack=new StackPanel{VerticalAlignment=VerticalAlignment.Center};stack.Children.Add(new TextBlock{Text=glyph,FontFamily=new FontFamily("Segoe MDL2 Assets"),FontSize=25,HorizontalAlignment=HorizontalAlignment.Center,Margin=new Thickness(0,0,0,9)});stack.Children.Add(new TextBlock{Text=title,FontSize=12,HorizontalAlignment=HorizontalAlignment.Center});
        var b=U.Button(stack,()=>Navigate(id),flat:true);b.Height=76;b.Tag=id;b.Margin=new Thickness(4,1,4,1);target.Children.Add(b);
    }
    public void Navigate(string id)
    {
        if(id=="plugin-install")id="plugins";
        route=id;
        if(webView.CoreWebView2!=null&&webUiReady)
            _=webView.ExecuteScriptAsync("window.launcherUi?.navigate("+System.Text.Json.JsonSerializer.Serialize(id)+")");
    }
    private void Save()=>_=SaveAsync();
    private async Task SaveAsync(){try{await store.SaveAsync(settings);}catch(Exception ex){ReportError(ex);}}
    private async void Run(Func<CancellationToken,Task> action,Action? completed=null,bool quiet=false)
    {
        if(updateInstalling||closing)return;
        if(!testing&&!startupVersionReady){SetStatus("正在检查启动器更新，请稍候。");return;}
        if(loraOperationGate.CurrentCount==0){SetStatus("LoRA 资料操作尚未结束，请等待完成后再执行环境管理任务。");return;}
        if(busy){SetStatus("已有任务运行中，可在控制台查看或取消");return;}
        busy=true;taskCancellation=new();if(profilePicker!=null)profilePicker.IsEnabled=false;
        if(quiet)PostUiSnapshot();else SetStatus("任务进行中…");
        var succeeded=false;
        try{await action(taskCancellation.Token);if(!quiet)SetStatus("操作完成");succeeded=true;}
        catch(OperationCanceledException){AppendLog("任务已取消");SetStatus("任务已取消");}
        catch(Exception ex){ReportError(ex);}
        finally{taskCancellation.Dispose();taskCancellation=null;busy=false;if(profilePicker!=null)profilePicker.IsEnabled=true;PostUiSnapshot();}
        if(succeeded)completed?.Invoke();
        if(!testing&&!closing&&retryAvailableUpdate&&!updateInstalling)_=InstallLauncherUpdateAsync();
    }
    private void Start()
    {
        if(updateInstalling||closing)return;
        if(!testing&&!startupVersionReady){SetStatus("正在检查启动器更新，请稍候。");return;}
        if(loraOperationGate.CurrentCount==0){SetStatus("LoRA 资料操作尚未结束，请等待保存完成后启动 ComfyUI。");return;}
        if(settings.Profiles.Count==0){SetStatus("ComfyUI 环境尚未准备好，请在“ComfyUI 内核”页安装并初始化环境。");return;}
        EnvironmentProfile p;try{p=Profile;}catch(Exception ex){ReportError(ex);Navigate("environment");return;}
        Run(async ct=>{
            await store.SaveAsync(settings,ct);await InvokeHooks(ModuleEvent.BeforeLaunch,p,ct);
            var launchProfile=ModsLibrary.Attach(PrepareLauncherProfile(p),InstallationRoot);
            launchProfile=launchProfile with{Launch=launchProfile.Launch with{ExtraArguments=[..launchProfile.Launch.ExtraArguments,..modules.ArgumentProviders.SelectMany(x=>x.Arguments(p))]}};
            await StartComfyWithDependencyPromptAsync(launchProfile,ct);
            await InvokeHooks(ModuleEvent.AfterReady,p,ct);
            if(settings.AutoOpenBrowser&&!testing&&launcher.Status.Address is { } address)
            {
                if(settings.LaunchDestination=="browser")Open(address.ToString());
                else { Navigate("canvas"); PostUi(new { type = "canvas.select", tab = "comfy" }); }
            }
        });
    }
    private async void Stop(){taskCancellation?.Cancel();try{await InvokeHooks(ModuleEvent.BeforeStop,settings.Profiles.FirstOrDefault(x=>x.Id==settings.ActiveProfileId),CancellationToken.None);}catch(Exception ex){ReportError(ex);}finally{try{await launcher.StopAsync();}catch(Exception ex){ReportError(ex);}}}
    private ModuleContext Context(EnvironmentProfile? profile)=>new(profile,dataRoot,AppendLog){Services=modules.Services};
    private async Task InvokeHooks(ModuleEvent kind,EnvironmentProfile? profile,CancellationToken ct){foreach(var hook in modules.Hooks.Where(x=>x.Event==kind))await hook.Execute(Context(profile),ct);}
    public void ReportError(Exception ex)
    {
        AppendLog("错误："+ex.Message);
        SetStatus(ex.Message,logged:true);
    }
    private void AppendLog(string message)
    {
        if(!Dispatcher.CheckAccess()){Dispatcher.BeginInvoke(()=>AppendLog(message));return;}
        var entry=$"[{DateTimeOffset.Now:HH:mm:ss}] {message}";lines.Add(entry);if(lines.Count>4000)lines.RemoveRange(0,1000);
        if(console!=null){console.AppendText(entry+Environment.NewLine);console.ScrollToEnd();}
        if(webUiReady)RunUiScript("window.launcherUi?.appendLog("+System.Text.Json.JsonSerializer.Serialize(entry)+")");
        if(!testing){try{Directory.CreateDirectory(LauncherPaths.LogsRoot(dataRoot));File.AppendAllText(Path.Combine(LauncherPaths.LogsRoot(dataRoot),DateTime.Now.ToString("yyyy-MM-dd")+".log"),entry+Environment.NewLine);}catch(IOException){}}
    }
    private void Open(string destination)
    {
        if(testing)return;
        if(Uri.TryCreate(destination,UriKind.Absolute,out var u)&&u.Scheme is "http" or "https")
        {if(!string.IsNullOrWhiteSpace(settings.BrowserPath)){var p=new ProcessStartInfo(settings.BrowserPath){UseShellExecute=false};p.ArgumentList.Add(destination);Process.Start(p);}else Process.Start(new ProcessStartInfo(destination){UseShellExecute=true});}
        else if(Directory.Exists(destination)||File.Exists(destination))Process.Start(new ProcessStartInfo(destination){UseShellExecute=true});
    }
    private async void OnClosing(object? sender,CancelEventArgs e)
    {
        if(closing)return;e.Cancel=true;closing=true;updateLifetime.Cancel();aiLifetime.Cancel();telaLifetime.Cancel();taskCancellation?.Cancel();componentManager?.Dispose();
        await Task.Yield();
        await CloseSharesAsync();
        await loraOperationGate.WaitAsync();loraOperationGate.Release();
        await StopTelaServerAsync();
        await launcher.DisposeAsync();if(!testing)await SaveAsync();webUiReady=false;webView.Dispose();Close();
    }
    public Task DisposeForTestAsync()=>launcher.DisposeAsync().AsTask();
    private void LoadModules()
    {
        var folder=LauncherPaths.ExtensionsRoot(InstallationRoot);if(!Directory.Exists(folder))return;
        foreach(var file in Directory.GetFiles(folder,"*.dll"))try{var assembly=Assembly.LoadFrom(file);foreach(var type in assembly.GetTypes().Where(t=>!t.IsAbstract&&typeof(ILauncherModule).IsAssignableFrom(t))){((ILauncherModule)Activator.CreateInstance(type)!).Register(modules);}}
        catch(Exception ex){AppendLog("扩展加载失败："+Path.GetFileName(file)+"："+ex.Message);}
    }
    private void SetTheme(string theme)
    {
        var name=LauncherTheme.UiName(theme);
        if(webUiReady)RunUiScript("window.launcherUi?.setTheme("+System.Text.Json.JsonSerializer.Serialize(name)+")");
        // Keep the native resize border, dialogs and WebView's initial background in the same palette.
        var colors=name switch
        {
            "aurora"=>new[]{"#091522","#060e19","#0d1e2d","#122738","#203949","#ecfbff","#9cb5c8","#61e5dc"},
            "nebula"=>new[]{"#140f20","#0f0a19","#1c152c","#241c34","#382a50","#faf3ff","#c1b0d0","#d1afff"},
            "light"=>new[]{"#f7fcfa","#edf4f1","#fcfffe","#f0f6f4","#d4e3df","#173736","#586f70","#13726c"},
            _=>new[]{"#080808","#000","#101010","#191919","#292929","#f7f5f1","#aaa9a6","#ebc781"}
        };
        var keys=new[]{"WindowBg","PanelBg","CardBg","InputBg","Line","Fg","Muted","Accent"};
        for(var i=0;i<keys.Length;i++)Application.Current.Resources[keys[i]]=U.Brush(colors[i]);
        webView.DefaultBackgroundColor=System.Drawing.ColorTranslator.FromHtml(colors[0]);
    }
}

