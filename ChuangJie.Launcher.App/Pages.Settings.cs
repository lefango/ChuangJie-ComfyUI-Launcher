using System.IO;
using System.Net;
using System.Net.Http;
using System.Windows;
using System.Windows.Controls;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private UIElement SettingsPage()
    {
        var stack=U.Stack(U.Heading("启动器设置"));
        updateDetail=U.Text(updateMessage,13,true);
        updateDetail.MaxWidth=390;updateDetail.TextWrapping=TextWrapping.Wrap;
        checkUpdateButton=U.Button("检查新版本",()=>_=CheckLauncherUpdatesAsync(),accent:true);
        installUpdateButton=U.Button("安装新版本",()=>_=InstallLauncherUpdateAsync());
        cancelUpdateButton=U.Button("取消更新",()=>updateDownload?.Cancel());
        RefreshUpdateButtons();
        stack.Children.Add(U.Card("启动器更新",$"当前版本 {AppVersion} · GitHub 正式发布",U.Stack(updateDetail,U.Row(checkUpdateButton,installUpdateButton,cancelUpdateButton))));
        stack.Children.Add(U.Card("主题","切换启动器界面配色",U.Select([("Gold","黑曜鎏金"),("Aurora","极光冰境"),("Nebula","绮紫星轨"),("Light","云水青瓷")],LauncherTheme.TryParse(settings.Theme,out var theme)?theme:LauncherTheme.Default,x=>{settings.Theme=x;SetTheme(x);Save();},120)));
        stack.Children.Add(U.Card("启动后打开浏览器","服务就绪后打开 ComfyUI",U.Switch(settings.AutoOpenBrowser,x=>{settings.AutoOpenBrowser=x;Save();})));
        stack.Children.Add(U.Card("浏览器程序","留空使用系统默认浏览器",U.Input(settings.BrowserPath,x=>{settings.BrowserPath=x;Save();},380)));
        stack.Children.Add(U.Heading("网络设置"));
        foreach(var (title,description,value,change) in new (string,string,string,Action<string>)[]{
            ("代理地址","HTTP / HTTPS 代理，仅作用于启动器的子进程与下载",settings.Network.ProxyAddress,x=>settings.Network.ProxyAddress=x),
            ("Python 包索引","pip 安装使用的 HTTPS 索引地址",settings.Network.PipIndexUrl,x=>settings.Network.PipIndexUrl=x),
            ("Git 镜像前缀","留空直接访问仓库；仅用于新安装",settings.Network.GitMirrorPrefix,x=>settings.Network.GitMirrorPrefix=x),
            ("Hugging Face 端点","留空使用默认服务",settings.Network.HuggingFaceEndpoint,x=>settings.Network.HuggingFaceEndpoint=x)})
            stack.Children.Add(U.Card(title,description,U.Input(value,x=>{change(x);Save();},380)));
        stack.Children.Add(U.Card("配置与日志目录",dataRoot,U.Button("打开目录",()=>Open(dataRoot))));
        stack.Children.Add(U.Card("功能扩展","通过独立模块添加页面和命令",U.Button("管理扩展",()=>Navigate("extensions"))));
        stack.Children.Add(U.Card("关于创界",AppVersion+" · ComfyUI 独立启动器 · 源码可维护",U.Text("Windows x64",13,true)));
        return U.Page(stack);
    }
}
