using System.IO;
using System.Windows;
using System.Windows.Threading;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public static class Program
{
    [STAThread]
    public static int Main(string[] args)
    {
        string? Value(string key){var i=Array.IndexOf(args,key);return i>=0&&i+1<args.Length?args[i+1]:null;}
        var render=Value("--render-check");
        var shareCheck=Value("--share-check");
        var shareSpeed=Value("--share-speed-check");
        var installationRoot=LauncherPaths.InstallationRootFromExecutable(AppContext.BaseDirectory);
        var data=Value("--data-root")??LauncherPaths.DataRoot(installationRoot);
        try
        {
            LauncherNativeBackend.EnsureAvailable();
            if(shareCheck!=null)return ShareCheck.RunAsync(shareCheck).GetAwaiter().GetResult();
            if(shareSpeed!=null)return ShareSpeedCheck.RunAsync(shareSpeed,
                args.Contains("--public-tunnel",StringComparer.Ordinal),
                args.Contains("--compare-tunnel-counts",StringComparer.Ordinal)).GetAwaiter().GetResult();
            if(render!=null&&Value("--data-root")==null)throw new ArgumentException("离屏测试必须显式指定 --data-root");
            if(render==null)LauncherPaths.EnsureNonCDrive(LauncherPaths.InstallationRootFromData(data));
            if(Path.GetFullPath(data).Equals(Path.GetFullPath(LauncherPaths.DataRoot(installationRoot)),StringComparison.OrdinalIgnoreCase))
                LauncherPaths.MigrateLegacyLayout(installationRoot);

            var app=new Application{ShutdownMode=ShutdownMode.OnMainWindowClose};
            app.Resources.MergedDictionaries.Add(new ResourceDictionary{Source=new Uri("/创界ComfyUI启动器;component/Theme.xaml",UriKind.Relative)});
            var store=new ConfigStore(Path.Combine(data,"settings.json"));
            var settings=store.LoadAsync().GetAwaiter().GetResult();
            MirrorRoutes.Initialize(settings.Network);
            if(render!=null)
            {
                var width=int.TryParse(Value("--render-width"),out var w)?w:1280;
                var height=int.TryParse(Value("--render-height"),out var h)?h:800;
                if(width<1040||height<680)throw new ArgumentException("测试尺寸不得低于窗口最小尺寸");
                Directory.CreateDirectory(render);
            }

            var errorPath=render==null?null:Path.Combine(render,"ui-error.txt");
            MainWindow CreateMainWindow()
            {
                var window=new MainWindow(store,settings,data,render!=null);
                window.SimulateLegacyWindowRegions=render!=null&&args.Contains("--simulate-legacy-window-regions",StringComparer.Ordinal);
                window.SkipStartupUpdate=args.Contains("--skip-launcher-update-once",StringComparer.Ordinal);
                if(render!=null)
                {
                    var width=int.TryParse(Value("--render-width"),out var w)?w:1280;
                    var height=int.TryParse(Value("--render-height"),out var h)?h:800;
                    window.Width=width;window.Height=height;window.Opacity=0;window.ShowActivated=false;window.ShowInTaskbar=false;
                    window.Loaded+=async(_,_)=>
                    {
                        try{await window.WriteUiRenderEvidenceAsync(render!,width,height);}
                        catch(Exception ex){File.WriteAllText(errorPath!,ex.ToString());window.ReportError(ex);}
                        finally{window.Close();}
                    };
                }
                else app.DispatcherUnhandledException+=(_,e)=>{window.ReportError(e.Exception);e.Handled=true;};
                return window;
            }

            if(!WebViewRuntimeInstaller.IsAvailable())
            {
                if(render!=null)throw new InvalidOperationException("隔离验收需要已安装的 WebView2 Runtime；测试模式不会打开安装窗口。");
                var dependencyWindow=new RuntimeDependencyWindow(installationRoot,settings.Network);
                dependencyWindow.RuntimeReady+=(_,_)=>
                {
                    try
                    {
                        var main=CreateMainWindow();app.MainWindow=main;main.Show();dependencyWindow.Close();
                    }
                    catch(Exception ex)
                    {
                        if(errorPath!=null)File.WriteAllText(errorPath,ex.ToString());
                        MessageBox.Show(ex.Message,"创界 ComfyUI 启动器",MessageBoxButton.OK,MessageBoxImage.Error);
                        dependencyWindow.Close();
                    }
                };
                app.MainWindow=dependencyWindow;app.Run(dependencyWindow);
                return errorPath!=null&&File.Exists(errorPath)?1:render!=null&&!File.Exists(Path.Combine(render,"ui-check.json"))?1:0;
            }

            var mainWindow=CreateMainWindow();
            app.Run(mainWindow);
            return errorPath!=null&&File.Exists(errorPath)?1:render!=null&&!File.Exists(Path.Combine(render,"ui-check.json"))?1:0;
        }
        catch(Exception ex)
        {
            string? errorLog=null;
            try{LauncherPaths.EnsureNonCDrive(LauncherPaths.InstallationRootFromData(data));Directory.CreateDirectory(data);errorLog=Path.Combine(data,"startup-error.txt");File.WriteAllText(errorLog,ex.ToString());}
            catch(IOException){}catch(ArgumentException){}
            if(render==null)MessageBox.Show(ex.Message+(errorLog==null?"":"\n详细信息："+errorLog),"创界 ComfyUI 启动器",MessageBoxButton.OK,MessageBoxImage.Error);
            return 1;
        }
    }
}
