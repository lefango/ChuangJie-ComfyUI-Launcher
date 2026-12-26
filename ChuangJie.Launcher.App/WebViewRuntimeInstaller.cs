using System;
using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Text;
using ChuangJie.Launcher.Core;
using Microsoft.Web.WebView2.Core;

namespace ChuangJie.Launcher.App;

internal static class WebViewRuntimeInstaller
{
    private static readonly Uri BootstrapperUri=new("https://go.microsoft.com/fwlink/p/?LinkId=2124703");

    public static bool IsAvailable()
    {
        try{return !string.IsNullOrWhiteSpace(CoreWebView2Environment.GetAvailableBrowserVersionString());}
        catch{return false;}
    }

    public static async Task EnsureInstalledAsync(string installRoot,NetworkSettings network,IProgress<DependencyInstallProgress> progress,CancellationToken ct)
    {
        if(IsAvailable())return;
        var bundled=LauncherPaths.WebView2BootstrapperPath(installRoot);
        var bootstrapper=bundled;
        var downloaded=false;
        if(!File.Exists(bootstrapper))
        {
            bootstrapper=Path.Combine(LauncherPaths.DownloadsRoot(installRoot),"MicrosoftEdgeWebView2Setup.exe");
            if(!File.Exists(bootstrapper))
            {
                Directory.CreateDirectory(Path.GetDirectoryName(bootstrapper)!);
                progress.Report(new("Microsoft Edge WebView2 Runtime","下载 Microsoft 官方安装引导程序","正在连接 Microsoft 下载服务",null));
                using var handler=new HttpClientHandler();
                if(!string.IsNullOrWhiteSpace(network.ProxyAddress))
                {handler.Proxy=new WebProxy(network.ProxyAddress);handler.UseProxy=true;}
                using var http=new HttpClient(handler){Timeout=Timeout.InfiniteTimeSpan};
                var byteProgress=new Progress<DownloadProgress>(p=>progress.Report(new(
                    "Microsoft Edge WebView2 Runtime","下载 Microsoft 官方安装引导程序",$"{p.Received/1048576d:F1} MB",EnvironmentBootstrapper.DownloadPercent(p))));
                await new DownloadService(http).DownloadAsync(BootstrapperUri,bootstrapper,byteProgress,ct:ct);
                downloaded=true;
            }
        }

        try{await VerifyMicrosoftSignatureAsync(bootstrapper,ct);}
        catch
        {
            if(downloaded&&File.Exists(bootstrapper))File.Delete(bootstrapper);
            throw;
        }

        progress.Report(new("Microsoft Edge WebView2 Runtime","自动安装 Microsoft Edge WebView2 Runtime","安装进度由 Microsoft 安装程序管理",null));
        var start=new ProcessStartInfo(bootstrapper){UseShellExecute=false,CreateNoWindow=true,WindowStyle=ProcessWindowStyle.Hidden};
        start.ArgumentList.Add("/silent");start.ArgumentList.Add("/install");
        using var process=Process.Start(start)??throw new IOException("无法启动 Microsoft Edge WebView2 Runtime 安装程序。");
        try{await process.WaitForExitAsync(ct);}
        catch{try{if(!process.HasExited)process.Kill(entireProcessTree:true);}catch(InvalidOperationException){}throw;}
        if(!IsAvailable())throw new InvalidOperationException($"Microsoft WebView2 Runtime 安装失败，安装程序退出代码 {process.ExitCode}。");
        progress.Report(new("Microsoft Edge WebView2 Runtime","安装完成","已准备好启动器界面",100));
    }

    private static async Task VerifyMicrosoftSignatureAsync(string file,CancellationToken ct)
    {
        var powershell=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.System),@"WindowsPowerShell\v1.0\powershell.exe");
        if(!File.Exists(powershell))throw new FileNotFoundException("无法验证 Microsoft 安装程序签名：缺少 Windows PowerShell。",powershell);
        var safe=file.Replace("'","''",StringComparison.Ordinal);
        var script=$"$s=Get-AuthenticodeSignature -LiteralPath '{safe}'; if ($s.Status -ne 'Valid' -or $s.SignerCertificate.Subject -notmatch 'Microsoft Corporation') {{ exit 23 }}; exit 0";
        var start=new ProcessStartInfo(powershell){UseShellExecute=false,CreateNoWindow=true,WindowStyle=ProcessWindowStyle.Hidden};
        foreach(var value in new[]{"-NoProfile","-NonInteractive","-EncodedCommand",Convert.ToBase64String(Encoding.Unicode.GetBytes(script))})start.ArgumentList.Add(value);
        using var process=Process.Start(start)??throw new IOException("无法验证 Microsoft 安装程序签名。");
        try{await process.WaitForExitAsync(ct);}
        catch{try{if(!process.HasExited)process.Kill(entireProcessTree:true);}catch(InvalidOperationException){}throw;}
        if(process.ExitCode!=0)throw new InvalidDataException("WebView2 安装引导程序的 Microsoft 数字签名无效。");
    }
}
