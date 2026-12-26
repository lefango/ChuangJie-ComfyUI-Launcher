using System.Text.RegularExpressions;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private void PostLauncherProgress(string detail,double? percent=null,double? speed=null,double? remaining=null)
        =>PostUi(new{type="progress",operation="launcherUpdate",version=availableUpdate?.Version.ToString()??AppVersion,
            detail,percent,bytesPerSecond=speed,remainingSeconds=remaining,cancellable=!updateInstalling});

    private void CancelProgress(string operation)
    {
        if(operation=="launcherUpdate")
        {
            if(!updateInstalling){updateCheck?.Cancel();updateDownload?.Cancel();}
        }
        else if(operation is "pluginUpdate" or "initialization" or "componentUpdate")taskCancellation?.Cancel();
    }

    private async Task WithPluginProgressAsync(string title,Func<Action<string>,Task> action)
    {
        var active=true;
        void Progress(string detail,double? percent=null)
            =>PostUi(new{type="progress",operation="pluginUpdate",title,detail,percent});
        void Log(string line)
        {
            AppendLog(line);
            void Deliver()
            {
                if(!active||closing)return;
                var match=Regex.Match(line,@"(?<stage>Receiving objects|Resolving deltas|Counting objects|Compressing objects):\s*(?<percent>\d{1,3})%");
                if(match.Success)
                {
                    var stage=match.Groups["stage"].Value switch {
                        "Receiving objects"=>"下载插件代码","Resolving deltas"=>"整理插件文件",
                        "Counting objects"=>"检查插件文件",_=>"准备插件文件"};
                    Progress(stage,int.Parse(match.Groups["percent"].Value));
                }
                else if(line.StartsWith("正在",StringComparison.Ordinal))Progress(line.Length>96?line[..96]:line);
            }
            if(Dispatcher.CheckAccess())Deliver();else Dispatcher.BeginInvoke(new Action(Deliver));
        }
        Progress("正在连接插件仓库");
        try{await action(Log);}
        finally{active=false;PostUi(new{type="progressDone",operation="pluginUpdate"});}
    }
}
