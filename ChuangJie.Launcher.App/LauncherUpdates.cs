using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using ChuangJie.Launcher.Core;
using Microsoft.Win32;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private readonly CancellationTokenSource updateLifetime = new();
    private bool updateBusy, updateInstalling, retryAvailableUpdate;
    private string updateMessage = "尚未检查；可手动检查 GitHub 新版本";
    private TextBlock? updateDetail;
    private Button? checkUpdateButton, installUpdateButton, cancelUpdateButton;
    private LauncherUpdate? availableUpdate;
    private string? downloadedInstaller;
    private CancellationTokenSource? updateDownload;
    private CancellationTokenSource? updateCheck;

    private void SetUpdateMessage(string message,bool notify=false)
    {
        updateMessage = message;
        if (updateDetail != null) updateDetail.Text = message;
        PostLauncherUpdateState();
        if(notify)PostUi(new{type="toast",message});
    }
    private void PostLauncherUpdateState()
        =>PostUi(new{type="launcherUpdate",message=updateMessage,busy=updateBusy||updateInstalling});
    private void RefreshUpdateButtons()
    {
        if (checkUpdateButton != null) checkUpdateButton.IsEnabled = !updateBusy && !updateInstalling;
        if (installUpdateButton != null) installUpdateButton.IsEnabled = availableUpdate != null && !updateBusy && !updateInstalling;
        if (cancelUpdateButton != null) cancelUpdateButton.IsEnabled = updateDownload != null;
        PostLauncherUpdateState();
    }
    private HttpClient UpdateClient()
    {
        var handler = new HttpClientHandler();
        if (!string.IsNullOrWhiteSpace(settings.Network.ProxyAddress))
        { handler.Proxy = new WebProxy(settings.Network.ProxyAddress); handler.UseProxy = true; }
        return new HttpClient(handler) { Timeout = Timeout.InfiniteTimeSpan };
    }
    private async Task<bool> CheckLauncherUpdatesAsync(bool manual=false)
    {
        if (testing || closing) return false;
        if(updateBusy||updateInstalling){if(manual)PostUi(new{type="toast",message=updateMessage});return false;}
        updateBusy = true; RefreshUpdateButtons(); SetUpdateMessage("正在检查 GitHub 新版本…");
        var foundUpdate=false;
        try
        {
            using var http = UpdateClient();
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(updateLifetime.Token);
            timeout.CancelAfter(TimeSpan.FromSeconds(20));
            updateCheck=timeout;
            var latest = await new LauncherUpdateService(http).CheckAsync(new Version(AppVersion), timeout.Token);
            if (latest != availableUpdate) downloadedInstaller = null;
            availableUpdate = latest;
            if (availableUpdate == null)
            { downloadedInstaller = null; SetUpdateMessage($"当前已是最新版本 {AppVersion}",manual); }
            else
            {
                foundUpdate=true;
                SetUpdateMessage($"发现新版本 {availableUpdate.Version}，当前版本 {AppVersion}"+
                    (string.IsNullOrWhiteSpace(availableUpdate.ReleaseNotes)?"":"\n\n"+availableUpdate.ReleaseNotes));
            }
        }
        catch (OperationCanceledException) { if (!closing) SetUpdateMessage("检查更新已取消或连接超时，可稍后重试",manual); }
        catch (Exception ex) { SetUpdateMessage("检查更新失败：" + ex.Message,manual); AppendLog(updateMessage); }
        finally { updateCheck=null;updateBusy = false; RefreshUpdateButtons(); }
        if(closing)return false;
        if(foundUpdate)
        {
            Navigate("settings");
            if(manual||!SkipStartupUpdate)await InstallLauncherUpdateAsync();
            if(closing)return false;
        }
        startupVersionReady=true;
        if(manual)ContinueStartupDependencies();
        return true;
    }
    private bool CanInstallLauncherUpdate()
    {
        if(loraOperationGate.CurrentCount==0){retryAvailableUpdate=true;SetUpdateMessage("新版可用；LoRA 资料操作结束后再安装。");return false;}
        if (!LauncherUpdateService.CanApplyAutomatically(launcher.Status.State,busy))
        { retryAvailableUpdate=true;SetUpdateMessage("新版可用；ComfyUI 停止且当前任务完成后会自动安装。"); return false; }
        // An unpacked development build must never register itself as the user's installed application.
        using var key = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Uninstall\{C421811F-07ED-47AF-9AC6-F92FBD56A392}_is1");
        var installed = key?.GetValue("InstallLocation") as string;
        if (!LauncherPaths.CanUpdateInstalledCopy(installed,AppContext.BaseDirectory))
        { SetUpdateMessage("已发现新版；当前不是正式安装目录，请下载安装程序后升级"); return false; }
        return true;
    }
    private async Task InstallLauncherUpdateAsync()
    {
        if (testing || closing || updateBusy || updateInstalling || availableUpdate == null) return;
        retryAvailableUpdate=false;
        if (!CanInstallLauncherUpdate()) return;
        updateBusy = true;
        updateDownload = CancellationTokenSource.CreateLinkedTokenSource(updateLifetime.Token);
        RefreshUpdateButtons();
        try
        {
            var update = availableUpdate;
            PostLauncherProgress("正在连接下载服务器",0);
            using var http = UpdateClient();
            if (downloadedInstaller == null || !File.Exists(downloadedInstaller))
            {
                var cache = Path.Combine(LauncherPaths.DownloadsRoot(LauncherPaths.InstallationRootFromData(dataRoot)), "launcher-updates");
                var timer=Stopwatch.StartNew();var last=TimeSpan.MinValue;var downloading=true;
                var session=updateDownload;
                var progress = new Progress<DownloadProgress>(p => {
                    if(closing||!downloading||!ReferenceEquals(updateDownload,session))return;
                    var elapsed=timer.Elapsed;
                    if(last!=TimeSpan.MinValue&&elapsed-last<TimeSpan.FromMilliseconds(100)&&p.Received<update.Size)return;
                    last=elapsed;
                    var speed=elapsed.TotalSeconds>=1?p.Received/elapsed.TotalSeconds:(double?)null;
                    var remaining=speed>0?Math.Max(0,update.Size-p.Received)/speed:null;
                    SetUpdateMessage($"正在下载 {update.Version}：{p.Received / 1048576d:F1} / {update.Size / 1048576d:F1} MB");
                    PostLauncherProgress("下载启动器更新",Math.Clamp(p.Received*100d/update.Size,0,100),speed,remaining);
                });
                try{downloadedInstaller = await new LauncherUpdateService(http,settings.Network,nativeDownloads:true).DownloadAsync(update, cache, progress, updateDownload.Token);}
                finally{downloading=false;}
            }
            SetUpdateMessage("下载完成，正在校验安装包…");PostLauncherProgress("正在校验安装包",100);
            await LauncherUpdateService.VerifyAsync(update, downloadedInstaller, updateDownload.Token);
            if (!CanInstallLauncherUpdate()) return;
            await store.SaveAsync(settings, updateDownload.Token);
            updateDownload.Token.ThrowIfCancellationRequested();
            if (closing || !CanInstallLauncherUpdate()) return;
            updateInstalling = true;
            SetUpdateMessage("下载校验通过，正在退出启动器并安装新版本…");
            PostLauncherProgress("校验通过，正在安装并重启启动器",100);
            AppendLog(updateMessage);
            StartUpdateHelper(downloadedInstaller, update.Sha256);
            Close();
        }
        catch (OperationCanceledException) { SetUpdateMessage("已取消更新，当前版本仍可继续使用"); }
        catch (Exception ex) { updateInstalling = false; downloadedInstaller = null; SetUpdateMessage("更新安装失败：" + ex.Message); AppendLog(updateMessage); }
        finally { PostUi(new{type="progressDone",operation="launcherUpdate"});updateDownload.Dispose(); updateDownload = null; updateBusy = false; RefreshUpdateButtons(); }
    }
    private void StartUpdateHelper(string installer, string hash)
    {
        static string Quote(string value) => "'" + value.Replace("'", "''") + "'";
        var exe = Environment.ProcessPath ?? throw new InvalidOperationException("无法确定启动器路径");
        var installRoot = LauncherPaths.InstallationRootFromExecutable(AppContext.BaseDirectory);
        var updatedExe = Path.Combine(installRoot,"app",Path.GetFileName(exe));
        var log = Path.Combine(LauncherPaths.LogsRoot(dataRoot), "launcher-update.log");
        Directory.CreateDirectory(Path.GetDirectoryName(log)!);
        // The hidden helper exits only after Setup finishes. It never force-closes other processes.
        var script = $$"""
            $ErrorActionPreference='Stop'
            $updateLog={{Quote(log)}}
            try {
                $parent=Get-Process -Id {{Environment.ProcessId}} -ErrorAction SilentlyContinue
                if ($parent -and !$parent.WaitForExit(120000)) { 'Launcher did not exit; update deferred' | Out-File -LiteralPath $updateLog -Append -Encoding utf8; exit 1 }
                $setup={{Quote(installer)}}
                if ((Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash -ne {{Quote(hash)}}) { throw 'Installer SHA256 mismatch' }
                $setupArgs=@('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/NOCLOSEAPPLICATIONS','/NORESTARTAPPLICATIONS',('/DIR="'+{{Quote(installRoot)}}+'"'),('/LOG="'+$updateLog+'"'))
                $setupProcess=Start-Process -FilePath $setup -ArgumentList $setupArgs -WindowStyle Hidden -PassThru -Wait
                if ($setupProcess.ExitCode -ne 0) { throw ('Setup exit code '+$setupProcess.ExitCode) }
                Remove-Item -LiteralPath $setup
            } catch { $_ | Out-File -LiteralPath $updateLog -Append -Encoding utf8 }
            $launcher={{Quote(updatedExe)}}
            if (!(Test-Path -LiteralPath $launcher)) { $launcher={{Quote(exe)}} }
            if (Test-Path -LiteralPath $launcher) {
                Start-Process -FilePath $launcher -WorkingDirectory {{Quote(installRoot)}} -ArgumentList @('--skip-launcher-update-once','--data-root',('"'+{{Quote(dataRoot)}}+'"'))
            }
            """;
        var helper = new ProcessStartInfo(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.System), @"WindowsPowerShell\v1.0\powershell.exe"))
        { UseShellExecute = false, CreateNoWindow = true, WindowStyle = ProcessWindowStyle.Hidden };
        foreach (var arg in new[] { "-NoProfile", "-NonInteractive", "-EncodedCommand", Convert.ToBase64String(Encoding.Unicode.GetBytes(script)) }) helper.ArgumentList.Add(arg);
        using var process = Process.Start(helper) ?? throw new IOException("无法启动更新安装助手");
    }
}
