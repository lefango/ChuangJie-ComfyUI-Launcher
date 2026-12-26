using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private UIElement Home()
    {
        var banner=new Border{Height=145,CornerRadius=new CornerRadius(6),Margin=new Thickness(0,0,0,18),Padding=new Thickness(32,24,32,24),Background=new LinearGradientBrush(U.Brush("#36717B").Color,U.Brush("#65547A").Color,15)};
        banner.Child=U.Stack(new TextBlock{Text="与 AI 一起，创造无限可能",FontSize=30,Foreground=Brushes.White},new TextBlock{Text="创界 ComfyUI 启动器",FontSize=15,Foreground=Brushes.White,Margin=new Thickness(0,12,0,0)});
        var shortcut=new WrapPanel();
        foreach(var (title,sub)in new[]{("根目录",""),("自定义节点","custom_nodes"),("输入图片","input"),("输出图片","output")})
        {var b=U.Button(U.Stack(new TextBlock{Text="\uE8B7",FontFamily=new FontFamily("Segoe MDL2 Assets"),FontSize=26,HorizontalAlignment=HorizontalAlignment.Center},U.Text(title,13)),()=>{try{Open(sub==""?Profile.RootPath:Path.Combine(Profile.ComfyPath,sub));}catch(Exception ex){ReportError(ex);}});b.Width=130;b.Height=85;b.Margin=new Thickness(0,0,10,10);shortcut.Children.Add(b);}
        var info=U.Stack(U.Heading("常用文件夹"),shortcut,U.Heading("版本信息"),U.Text("启动器版本："+AppVersion,13,true),U.Text("应用程序：ComfyUI",13,true),U.Text("环境："+(settings.Profiles.FirstOrDefault(x=>x.Id==settings.ActiveProfileId)?.ComfyPath??"尚未选择"),13,true));
        var grid=new Grid{Margin=new Thickness(0,0,0,16)};grid.ColumnDefinitions.Add(new(){Width=new GridLength(1,GridUnitType.Star)});grid.Children.Add(info);
        var start=U.Button("▷   一键启动",Start,accent:true);start.FontSize=23;start.Padding=new Thickness(42,22,42,22);start.HorizontalAlignment=HorizontalAlignment.Right;
        return U.Page(banner,grid,U.Row(U.Button("打开 ComfyUI",()=>{if(launcher.Status.Address!=null)Open(launcher.Status.Address.ToString());else status.Text="请先启动 ComfyUI";})),start);
    }
    private UIElement ConsolePage()
    {
        console=U.Input(string.Join(Environment.NewLine,lines),width:double.NaN,multiline:true);console.IsReadOnly=true;console.FontFamily=new FontFamily("Cascadia Mono, Consolas");console.FontSize=12;console.Height=500;console.Background=U.Brush("#17191B");console.Foreground=U.Brush("#E4E9EE");
        return U.Page(U.Row(U.Button("清空显示",()=>{lines.Clear();console?.Clear();}),U.Button("保存日志",()=>{var file=SaveFile("日志文件|*.log","comfyui.log");if(file!=null){File.WriteAllLines(file,lines);status.Text="日志已保存";}}),U.Button("取消当前任务",()=>taskCancellation?.Cancel()),U.Button("终止 ComfyUI",Stop)),console);
    }
    private UIElement ExtensionsPage(string? id=null)
    {
        var stack=U.Stack(U.Heading("功能扩展"));
        var pages=id==null?modules.Pages:modules.Pages.Where(x=>x.Id==id);
        foreach(var p in pages){stack.Children.Add(U.Card(p.Title,p.Description,U.Button("打开",()=>Navigate(p.Id))));foreach(var command in modules.Commands.Where(c=>c.PageId==p.Id))stack.Children.Add(U.Button(command.Title,()=>Run(ct=>command.Execute(Context(settings.Profiles.FirstOrDefault(x=>x.Id==settings.ActiveProfileId)),ct))));}
        if(modules.Pages.Count==0)stack.Children.Add(U.Card("尚未安装启动器扩展","将针对当前接口构建的扩展 DLL 放入程序旁的 extensions 目录，重启后加载。"));
        stack.Children.Add(U.Card("扩展开发接口","ILauncherModule / ModuleRegistry 支持页面和命令注册；环境、日志与取消令牌通过上下文提供。",U.Button("打开扩展目录",()=>{var folder=LauncherPaths.ExtensionsRoot(InstallationRoot);Directory.CreateDirectory(folder);Open(folder);})));return U.Page(stack);
    }
    private string? SaveFile(string filter,string filename)
    {if(testing)return null;var dialog=new Microsoft.Win32.SaveFileDialog{Filter=filter,FileName=filename};return dialog.ShowDialog(this)==true?dialog.FileName:null;}
    private string? PickFile(string filter)
    {if(testing)return null;var dialog=new Microsoft.Win32.OpenFileDialog{Filter=filter};return dialog.ShowDialog(this)==true?dialog.FileName:null;}
    private string? PickFolder()
    {if(testing)return null;var dialog=new Microsoft.Win32.OpenFolderDialog{Title="选择文件夹"};return dialog.ShowDialog(this)==true?dialog.FolderName:null;}
}

