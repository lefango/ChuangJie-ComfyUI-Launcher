using System;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

internal sealed class RuntimeDependencyWindow:Window
{
    private readonly string installRoot;
    private readonly NetworkSettings network;
    private readonly TextBlock dependency=new(){Text="Microsoft Edge WebView2 Runtime",FontSize=19,FontWeight=FontWeights.SemiBold,Foreground=Brush("#F5F5F5")};
    private readonly TextBlock detail=new(){Text="正在检查运行环境。",FontSize=13,Foreground=Brush("#BEC2C5"),TextWrapping=TextWrapping.Wrap};
    private readonly TextBlock message=new(){Text="准备开始",FontSize=12,Foreground=Brush("#BEC2C5")};
    private readonly TextBlock percent=new(){Text="…",FontSize=12,FontWeight=FontWeights.SemiBold,Foreground=Brush("#BEC2C5"),HorizontalAlignment=HorizontalAlignment.Right};
    private readonly Border fill=new(){Background=Brush("#58A6F7"),CornerRadius=new CornerRadius(99),Width=120,Height=10,HorizontalAlignment=HorizontalAlignment.Left};
    private readonly Button retry=new(){Content="重试",MinWidth=90,Height=34,Visibility=Visibility.Collapsed};
    private readonly Button close=new(){Content="关闭",MinWidth=90,Height=34,IsEnabled=false};
    private bool working=true;

    public event EventHandler? RuntimeReady;

    public RuntimeDependencyWindow(string installRoot,NetworkSettings network)
    {
        this.installRoot=installRoot;this.network=network;
        Title="正在准备运行环境";Width=540;Height=282;MinWidth=540;MinHeight=282;
        WindowStyle=WindowStyle.None;ResizeMode=ResizeMode.NoResize;WindowStartupLocation=WindowStartupLocation.CenterScreen;
        Background=Brush("#202020");
        var iconPath=Path.Combine(AppContext.BaseDirectory,"ui","launcher.png");
        if(File.Exists(iconPath))Icon=new BitmapImage(new Uri(iconPath,UriKind.Absolute));
        var outer=new Border{Background=Brush("#252729"),BorderBrush=Brush("#414143"),BorderThickness=new Thickness(1),CornerRadius=new CornerRadius(12),Padding=new Thickness(28)};
        var layout=new StackPanel();
        layout.Children.Add(dependency);
        detail.Margin=new Thickness(0,8,0,0);layout.Children.Add(detail);
        var track=new Border{Margin=new Thickness(0,22,0,11),Height=10,CornerRadius=new CornerRadius(99),Background=Brush("#363637"),ClipToBounds=true,Child=fill};
        layout.Children.Add(track);
        var captions=new DockPanel();DockPanel.SetDock(percent,Dock.Right);captions.Children.Add(percent);captions.Children.Add(message);layout.Children.Add(captions);
        var actions=new StackPanel{Orientation=Orientation.Horizontal,HorizontalAlignment=HorizontalAlignment.Right,Margin=new Thickness(0,24,0,0)};
        retry.Margin=new Thickness(0,0,8,0);retry.Click+=async(_,_)=>await InstallAsync();close.Click+=(_,_)=>Close();
        actions.Children.Add(retry);actions.Children.Add(close);layout.Children.Add(actions);
        outer.Child=layout;Content=outer;
        Loaded+=async(_,_)=>await InstallAsync();
    }

    private async Task InstallAsync()
    {
        if(working&&IsLoaded&&retry.Visibility==Visibility.Visible)return;
        working=true;retry.Visibility=Visibility.Collapsed;close.IsEnabled=false;detail.Text="启动器需要此组件才能显示 HTML 界面，正在自动安装。";
        var progress=new Progress<DependencyInstallProgress>(UpdateProgress);
        try
        {
            await WebViewRuntimeInstaller.EnsureInstalledAsync(installRoot,network,progress,CancellationToken.None);
            UpdateProgress(new("Microsoft Edge WebView2 Runtime","安装完成","已准备好启动器界面",100));
            await Task.Delay(300);
            RuntimeReady?.Invoke(this,EventArgs.Empty);
        }
        catch(Exception ex)
        {
            working=false;detail.Text="自动安装失败；请检查网络连接后重试。";message.Text=ex.Message;percent.Text="!";retry.Visibility=Visibility.Visible;close.IsEnabled=true;fill.Width=0;
        }
    }

    private void UpdateProgress(DependencyInstallProgress item)
    {
        dependency.Text=item.Dependency;detail.Text=item.Detail;message.Text=item.Message;
        if(item.Percent is{} value)
        {var bounded=Math.Clamp(value,0,100);percent.Text=$"{Math.Round(bounded):0}%";fill.Width=4.84*bounded;}
        else{percent.Text="…";fill.Width=160;}
    }

    private static SolidColorBrush Brush(string value)=>new((Color)ColorConverter.ConvertFromString(value));
}
