using System.Diagnostics;
using System.IO.Compression;
using System.Net;
using System.Net.Http.Headers;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed class EnvironmentBootstrapper(IProcessRunner runner,HttpClient http)
{
    private readonly bool nativeDownloads;

    public EnvironmentBootstrapper(IProcessRunner runner,HttpClient http,bool nativeDownloads) : this(runner,http)=>this.nativeDownloads=nativeDownloads;

    private const string GitArchiveSha256="A53B90A42D9A5E3AC992F525B5805C4DBB8A013B09A32EDFDCF9A551FD8CFE2D";
    private const string PythonInstallerUrl="https://www.python.org/ftp/python/3.13.11/python-3.13.11-amd64.exe";
    private const string GitArchiveUrl="https://github.com/git-for-windows/git/releases/download/v2.39.2.windows.1/MinGit-2.39.2-64-bit.zip";
    private const string ComfyRepository="https://github.com/Comfy-Org/ComfyUI.git";

    public async Task<EnvironmentProfile> InstallFirstAsync(string installRoot,NetworkSettings network,Action<string>? log=null,CancellationToken ct=default,Action<DependencyInstallProgress>? progress=null)
    {
        installRoot=Path.GetFullPath(installRoot);LauncherPaths.EnsureNonCDrive(installRoot);
        var drive=new DriveInfo(Path.GetPathRoot(installRoot)!);
        if(!drive.IsReady||drive.AvailableFreeSpace<15L*1024*1024*1024)throw new IOException("安装盘需要至少 15 GB 可用空间后才能初始化 ComfyUI。");
        var catalog=EnvironmentCatalog.FirstInstall;var paths=catalog.Paths(installRoot);
        var downloads=LauncherPaths.DownloadsRoot(installRoot);var temp=LauncherPaths.TempRoot(installRoot);
        var cache=LauncherPaths.CacheRoot(installRoot);var logs=LauncherPaths.LogsRoot(LauncherPaths.DataRoot(installRoot));
        foreach(var path in new[]{downloads,temp,cache,logs,LauncherPaths.EnvironmentsRoot(installRoot)})Directory.CreateDirectory(path);

        using var overall=new InitializationProgressTracker(progress);
        Action<string>? reportLog=log;
        overall.Begin(InitializationStage.PythonDownload);
        var pythonInstaller=Path.Combine(downloads,"python-3.13.11-amd64.exe");
        await DownloadIfMissing(new Uri(PythonInstallerUrl),pythonInstaller,"30d4654b3eac7ddfdf2682db4c8dcb490f3055f4f33c6906d6b828f680152101",reportLog,ct,network,overall,InitializationStage.PythonDownload);
        overall.CompleteStage(InitializationStage.PythonDownload);
        overall.Begin(InitializationStage.PythonInstall);
        log?.Invoke("正在验证 Python 安装器的签名。");
        await VerifyPythonSignature(pythonInstaller,installRoot,network,ct);
        await EnsurePython(paths.Python,pythonInstaller,installRoot,network,reportLog,ct,RegisteredPythonDirectory(),RegisteredPythonDirectory(machine:true));
        overall.CompleteStage(InitializationStage.PythonInstall);

        overall.Begin(InitializationStage.GitDownload);
        var gitArchive=Path.Combine(downloads,"mingit-2.39.2-64-bit.zip");
        await DownloadIfMissing(new Uri(GitArchiveUrl),gitArchive,GitArchiveSha256,reportLog,ct,network,overall,InitializationStage.GitDownload);
        overall.CompleteStage(InitializationStage.GitDownload);
        overall.Begin(InitializationStage.GitInstall);
        var gitExecutable=await EnsureGit(paths.Git,gitArchive,installRoot,network,reportLog,ct);
        overall.CompleteStage(InitializationStage.GitInstall);
        overall.Begin(InitializationStage.Checkout);
        await EnsureComfyCheckout(paths.ComfyUi,gitExecutable,installRoot,network,reportLog,ct);
        overall.CompleteStage(InitializationStage.Checkout);

        var venvPython=Path.Combine(paths.VirtualEnvironment,"Scripts","python.exe");
        // Allocate the identity once: Sage receipts and the returned profile must share it.
        var profile=new EnvironmentProfile
        {
            Id=FirstProfileId(venvPython),
            Name=$"ComfyUI {catalog.ComfyUiVersion} · Python {catalog.PythonVersion} · CUDA {catalog.CudaVersion}",
            RootPath=paths.ComfyUi,ComfyPath=paths.ComfyUi,PythonPath=venvPython,GitPath=gitExecutable,
            Launch=new LaunchOptions{TempDirectory=LauncherPaths.TempRoot(installRoot)}
        };
        overall.Begin(InitializationStage.VirtualEnvironment);
        await EnsureVenv(paths.VirtualEnvironment,paths.PythonExecutable,installRoot,network,reportLog,ct);
        overall.CompleteStage(InitializationStage.VirtualEnvironment);
        var env=RootEnvironment(installRoot,network);
        using var mirrors=new PipMirrorSelector(http);
        var pypi=await mirrors.SelectPyPiAsync(network.PipIndexUrl,reportLog,ct);
        var torch=await mirrors.SelectTorchAsync(reportLog,ct);
        var pip=new List<string>{"-m","pip","install","--disable-pip-version-check","--index-url",torch.IndexUrl,"--find-links",torch.FindLinksUrl,"--extra-index-url",pypi.IndexUrl,
            "torch=="+catalog.TorchVersion,"torchvision=="+catalog.TorchVisionVersion,"torchaudio=="+catalog.TorchAudioVersion};
        await InstallPackages(pip,paths.VirtualEnvironment,InitializationStage.Torch,"安装固定版本的 CUDA 13.0 PyTorch 组件");
        await InstallPackages(["-m","pip","install","--disable-pip-version-check","--index-url",pypi.IndexUrl,"-r",Path.Combine(paths.ComfyUi,"requirements.txt")],paths.ComfyUi,InitializationStage.Requirements,"安装 ComfyUI 必需依赖");
        overall.Begin(InitializationStage.Verify);
        await VerifyPackages(venvPython,paths,catalog,env,reportLog,ct);
        overall.CompleteStage(InitializationStage.Verify);
        overall.Begin(InitializationStage.Sage);
        var healthEnvironment=await PrepareSageAsync(profile,installRoot,network,reportLog,ct,
            new DownloadObserver(item=>overall.Download(InitializationStage.Sage,item)));
        overall.CompleteStage(InitializationStage.Sage);
        overall.Begin(InitializationStage.Health);
        await HealthCheck(profile,healthEnvironment,reportLog,ct);
        overall.CompleteStage(InitializationStage.Health);

        log?.Invoke("ComfyUI 首次初始化和健康检查完成，环境可以启用。");
        return profile;

        async Task InstallPackages(IReadOnlyList<string> arguments,string working,InitializationStage stage,string step)
        {
            overall.Begin(stage);
            await Run(venvPython,arguments,working,env,line=>
            {
                reportLog?.Invoke(line);
                if(line.StartsWith("Installing collected packages:",StringComparison.Ordinal))overall.Installing(stage);
            },ct,step,item=>overall.Download(stage,item),network);
            overall.CompleteStage(stage);
        }
    }

    public static double? DownloadPercent(DownloadProgress progress)=>progress.Percent is{} value?Math.Clamp(value,0,100):null;

    // A health-check failure must not orphan an already verified Sage receipt on retry.
    // This identity is used only by the first-install profile, never by imported environments.
    internal static string FirstProfileId(string pythonPath)=>"bootstrap-"+Convert.ToHexString(SHA256.HashData(
        System.Text.Encoding.UTF8.GetBytes(Path.TrimEndingDirectorySeparator(Path.GetFullPath(pythonPath)).ToUpperInvariant()))).ToLowerInvariant();

    internal async Task<Dictionary<string,string?>> PrepareSageAsync(EnvironmentProfile profile,string root,NetworkSettings network,
        Action<string>? log=null,CancellationToken ct=default,IProgress<DownloadProgress>? progress=null)
    {
        ct.ThrowIfCancellationRequested();var env=RootEnvironment(root,network);
        log?.Invoke("检查新环境的 SageAttention 兼容性并准备独立依赖。");
        try
        {
            var state=await new SageAttentionService(runner,root,http,nativeDownloads:nativeDownloads).EnsureAsync(profile,network,log,progress,ct);
            ct.ThrowIfCancellationRequested();
            if(!state.Available)
            {
                if(!state.Unsupported)throw new InvalidOperationException("SageAttention 准备未完成："+state.Message+"；"+state.Error);
                log?.Invoke("SageAttention 明确不支持当前组合，跳过并保留 auto："+state.Message+"；"+state.Error);
                return env;
            }
            foreach(var (key,value) in SageAttentionService.EnvironmentFor(state))env[key]=value;
            ct.ThrowIfCancellationRequested();profile.Launch.Attention="sage";
            log?.Invoke("SageAttention / Triton 已通过 GPU 运算验收，新环境默认使用 SageAttention。");
            return env;
        }
        catch(OperationCanceledException)when(ct.IsCancellationRequested){log?.Invoke("SageAttention 准备已取消，初始化未完成。");throw;}
        catch(Exception ex){log?.Invoke("SageAttention 准备失败，初始化停止："+ex.Message);throw;}
    }

    private async Task DownloadIfMissing(Uri uri,string destination,string? sha256,Action<string>? log,CancellationToken ct,NetworkSettings network,InitializationProgressTracker overall,InitializationStage stage)
    {
        if(File.Exists(destination))
        {
            if(sha256!=null&& !await MatchesHash(destination,sha256,ct))throw new InvalidDataException("已缓存的安装包校验失败，文件保留供检查："+destination);
            log?.Invoke("使用已缓存安装文件："+Path.GetFileName(destination));
            return;
        }
        log?.Invoke("下载："+Path.GetFileName(destination));
        var reporter=new DownloadObserver(item=>overall.Download(stage,item));
        await new DownloadService(http,nativeDownloads,network:network).DownloadAsync(uri,destination,reporter,sha256,ct);
        if(!File.Exists(destination)||new FileInfo(destination).Length==0)throw new InvalidDataException("下载文件为空："+destination);
    }

    private static async Task<bool> MatchesHash(string file,string expected,CancellationToken ct)
    {
        await using var stream=File.OpenRead(file);var actual=Convert.ToHexString(await SHA256.HashDataAsync(stream,ct));
        return actual.Equals(expected,StringComparison.OrdinalIgnoreCase);
    }

    private async Task VerifyPythonSignature(string installer,string root,NetworkSettings network,CancellationToken ct)
    {
        var powershell=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.System),@"WindowsPowerShell\v1.0\powershell.exe");
        var safe=installer.Replace("'","''",StringComparison.Ordinal);
        var script=$"$s=Get-AuthenticodeSignature -LiteralPath '{safe}'; if ($s.Status -ne 'Valid' -or $s.SignerCertificate.Subject -notmatch 'Python Software Foundation') {{ exit 23 }}; $s.Status";
        var result=await runner.RunAsync(new(powershell,["-NoProfile","-NonInteractive","-Command",script],root,RootEnvironment(root,network)),cancellationToken:ct);
        result.EnsureSuccess();if(!result.StandardOutput.Contains("Valid",StringComparison.Ordinal))throw new InvalidDataException("Python 安装器签名无法验证。");
    }

    internal async Task EnsurePython(string directory,string installer,string root,NetworkSettings network,Action<string>? log,CancellationToken ct,string? registeredDirectory=null,string? machineRegisteredDirectory=null)
    {
        var executable=Path.Combine(directory,"python.exe");
        var repair=!string.IsNullOrWhiteSpace(registeredDirectory);
        bool SameDirectory(string registered)=>Path.TrimEndingDirectorySeparator(Path.GetFullPath(registered)).Equals(Path.TrimEndingDirectorySeparator(Path.GetFullPath(directory)),StringComparison.OrdinalIgnoreCase);
        var registrations=new[]{registeredDirectory,machineRegisteredDirectory}.Where(x=>!string.IsNullOrWhiteSpace(x)).ToArray();
        var ownedRegistration=repair&&SameDirectory(registeredDirectory!)&&registrations.All(x=>SameDirectory(x!));
        if(File.Exists(executable))
        {
            try{await VerifyPython(executable,"3.13.11",root,ct);return;}
            catch(Exception ex)when(ownedRegistration&&ex is InvalidOperationException or InvalidDataException or System.ComponentModel.Win32Exception)
            {log?.Invoke("当前私有 Python 运行验证失败，准备修复："+ex.Message);}
        }
        foreach(var registered in registrations)
            if(!SameDirectory(registered!))throw new IOException("Python 3.13 已登记在其他目录，为保护已有环境已停止安装："+registered);
        if(!string.IsNullOrWhiteSpace(machineRegisteredDirectory))
            throw new IOException("当前目录属于系统级 Python 安装，为保护已有环境已停止自动安装或修复："+machineRegisteredDirectory);
        if(Directory.Exists(directory))
        {
            string[] knownFiles=["python.exe","pythonw.exe","python3.dll","python313.dll","vcruntime140.dll","vcruntime140_1.dll","LICENSE.txt","NEWS.txt"];
            string[] knownDirectories=["DLLs","Lib","libs","include","Scripts","Doc","tcl","Tools"];
            if(Directory.EnumerateFileSystemEntries(directory).Any(path=>!ownedRegistration||
                (File.GetAttributes(path)&FileAttributes.ReparsePoint)!=0||
                !(Directory.Exists(path)?knownDirectories:knownFiles).Contains(Path.GetFileName(path),StringComparer.OrdinalIgnoreCase)))
                throw new IOException("Python 目标目录已有未知文件，拒绝覆盖："+directory);
        }
        Directory.CreateDirectory(directory);log?.Invoke("将 Python 安装到 tools/python-3.13.11。");
        var logs=LauncherPaths.LogsRoot(LauncherPaths.DataRoot(root));Directory.CreateDirectory(logs);
        var installerLog=Path.Combine(logs,"python-3.13.11-"+DateTimeOffset.UtcNow.ToOffset(TimeSpan.FromHours(8)).ToString("yyyyMMdd-HHmmss-fff")+"-"+Guid.NewGuid().ToString("N")+".log");
        var args=new List<string>{"/quiet","/norestart","/log",installerLog,"InstallAllUsers=0","PrependPath=0","Include_launcher=0","Include_test=0","Include_doc=0","Include_tcltk=0","Include_dev=0","Include_pip=1","Include_exe=1","Include_lib=1","Include_symbols=0","Include_debug=0","Shortcuts=0","AssociateFiles=0","TargetDir="+directory};
        if(repair){args.Insert(0,"/repair");log?.Invoke("检测到当前私有 Python 已登记但文件缺失，正在修复安装。");}
        log?.Invoke("Python 安装日志："+installerLog);
        try
        {
            log?.Invoke((repair?"修复":"安装")+"私有 Python 运行时…");
            var result=await runner.RunAsync(new(installer,args,root,RootEnvironment(root,network)),log,ct);
            if(result.ExitCode==3010)log?.Invoke("Python 安装成功，Windows 提示需要重启；正在验证运行时是否可用。");
            else result.EnsureSuccess();
        }
        catch(InvalidOperationException ex){throw new InvalidOperationException(ex.Message+"\nPython 安装日志："+installerLog,ex);}
        if(!File.Exists(executable))throw new InvalidDataException("Python 安装结束后未找到 python.exe。安装日志："+installerLog);
        try{await VerifyPython(executable,"3.13.11",root,ct);}
        catch(Exception ex)when(ex is InvalidOperationException or InvalidDataException or System.ComponentModel.Win32Exception)
        {throw new InvalidDataException("Python 运行验证失败："+ex.Message+"\nPython 安装日志："+installerLog,ex);}
    }

    private static string? RegisteredPythonDirectory(bool machine=false)
    {
        if(!OperatingSystem.IsWindows())return null;
        using var rootKey=Microsoft.Win32.RegistryKey.OpenBaseKey(machine?Microsoft.Win32.RegistryHive.LocalMachine:Microsoft.Win32.RegistryHive.CurrentUser,Microsoft.Win32.RegistryView.Registry64);
        using var key=rootKey.OpenSubKey(@"Software\Python\PythonCore\3.13\InstallPath");
        return key?.GetValue("") as string;
    }

    private async Task VerifyPython(string python,string version,string root,CancellationToken ct)
    {
        var result=await runner.RunAsync(new(python,["-I","-B","-c","import sys; print(f'{sys.version_info.major}.{sys.version_info.minor}.{sys.version_info.micro}')"],root,LauncherPaths.ManagedProcessEnvironment(root)),cancellationToken:ct);
        result.EnsureSuccess();if(!result.StandardOutput.Trim().Equals(version,StringComparison.Ordinal))throw new InvalidDataException($"Python 版本不符；要求 {version}，实际 {result.StandardOutput.Trim()}。");
    }

    private async Task<string> EnsureGit(string directory,string archive,string root,NetworkSettings network,Action<string>? log,CancellationToken ct)
    {
        var executable=Path.Combine(directory,"cmd","git.exe");
        if(File.Exists(executable)){await VerifyGit(executable,root,network,ct);return executable;}
        if(Directory.Exists(directory)&&Directory.EnumerateFileSystemEntries(directory).Any())throw new IOException("Git 目标目录已有未知文件，拒绝覆盖："+directory);
        var staging=PrepareStaging(root,"git-2.39.2-staging");
        log?.Invoke("正在校验并解压 Git for Windows portable。");
        ZipFile.ExtractToDirectory(archive,staging);
        if(!File.Exists(Path.Combine(staging,"cmd","git.exe")))throw new InvalidDataException("Git portable 压缩包目录结构不正确。");
        File.Delete(Path.Combine(staging,".chuangjie-owned"));Directory.CreateDirectory(Path.GetDirectoryName(directory)!);Directory.Move(staging,directory);
        executable=Path.Combine(directory,"cmd","git.exe");await VerifyGit(executable,root,network,ct);return executable;
    }

    private async Task VerifyGit(string git,string root,NetworkSettings network,CancellationToken ct)
    {
        var result=await runner.RunAsync(new(git,["--version"],root,RootEnvironment(root,network)),cancellationToken:ct);
        result.EnsureSuccess();if(!result.StandardOutput.Contains("2.39.2.windows.1",StringComparison.Ordinal))throw new InvalidDataException("Git 版本不符："+result.StandardOutput.Trim());
    }

    private async Task EnsureComfyCheckout(string directory,string git,string root,NetworkSettings network,Action<string>? log,CancellationToken ct)
    {
        if(File.Exists(Path.Combine(directory,"main.py")))
        {
            var env=RootEnvironment(root,network);
            var verify=await runner.RunAsync(new(git,["-C",directory,"describe","--tags","--exact-match"],root,env),cancellationToken:ct);
            verify.EnsureSuccess();if(!verify.StandardOutput.Trim().Equals("v0.46.0",StringComparison.Ordinal))throw new InvalidDataException("已有 ComfyUI 目录版本不符，保留原目录并停止。");
            var dirty=await runner.RunAsync(new(git,["-C",directory,"status","--porcelain"],root,env),cancellationToken:ct);dirty.EnsureSuccess();
            if(!string.IsNullOrWhiteSpace(dirty.StandardOutput))throw new IOException("ComfyUI 目标目录含有用户修改，拒绝将其作为新环境使用。");return;
        }
        if(Directory.Exists(directory)&&Directory.EnumerateFileSystemEntries(directory).Any())throw new IOException("ComfyUI 目标目录已有未知文件，拒绝覆盖："+directory);
        var checkout=PrepareCloneStaging(root,"comfyui-0.46.0-staging");
        var staging=Path.GetDirectoryName(checkout)!;
        log?.Invoke("正在获取 ComfyUI v0.46.0 源码。");
        await Run(git,["clone","--depth","1","--branch","v0.46.0","--",ComfyRepository,checkout],root,RootEnvironment(root,network),log,ct,"下载 ComfyUI 源码",network:network);
        if(!File.Exists(Path.Combine(checkout,"main.py")))throw new InvalidDataException("ComfyUI 源码缺少 main.py。");
        var version=await runner.RunAsync(new(git,["-C",checkout,"describe","--tags","--exact-match"],root,RootEnvironment(root,network)),cancellationToken:ct);version.EnsureSuccess();
        if(version.StandardOutput.Trim()!="v0.46.0")throw new InvalidDataException("ComfyUI 标签版本校验失败。");
        var commit=await runner.RunAsync(new(git,["-C",checkout,"rev-parse","HEAD"],root,RootEnvironment(root,network)),cancellationToken:ct);commit.EnsureSuccess();
        if(commit.StandardOutput.Trim()!="a277b5bf213e8a44fa34817b7770b54f86ef4cea")throw new InvalidDataException("ComfyUI 源码提交校验失败，未激活此环境。");
        Directory.CreateDirectory(Path.GetDirectoryName(directory)!);
        if(Directory.Exists(directory))
        {
            if(Directory.EnumerateFileSystemEntries(directory).Any())throw new IOException("ComfyUI 目标目录已有未知文件，保留原目录并停止："+directory);
            Directory.Delete(directory);
        }
        Directory.Move(checkout,directory);
        File.Delete(Path.Combine(staging,".chuangjie-owned"));
        Directory.Delete(staging);
    }

    private async Task EnsureVenv(string environment,string seedPython,string root,NetworkSettings network,Action<string>? log,CancellationToken ct)
    {
        var python=Path.Combine(environment,"Scripts","python.exe");
        if(File.Exists(python))return;
        if(Directory.Exists(environment)&&Directory.EnumerateFileSystemEntries(environment).Any())throw new IOException("Python 虚拟环境目录已有未知文件，拒绝覆盖："+environment);
        Directory.CreateDirectory(Path.GetDirectoryName(environment)!);log?.Invoke("正在创建独立 Python 环境。");
        await Run(seedPython,["-m","venv",environment],root,RootEnvironment(root,network),log,ct,"创建独立 Python 环境");
        if(!File.Exists(python))throw new InvalidDataException("虚拟环境创建失败，缺少 Scripts/python.exe。");
    }

    private async Task VerifyPackages(string python,EnvironmentPaths paths,EnvironmentCatalogEntry catalog,IReadOnlyDictionary<string,string?> env,Action<string>? log,CancellationToken ct)
    {
        const string check="import importlib.metadata as m, torch; expected={'torch':EXPECTED_TORCH,'torchvision':EXPECTED_TV,'torchaudio':EXPECTED_TA}; actual={k:m.version(k) for k in expected}; assert actual==expected,(actual,expected); assert torch.version.cuda=='13.0',torch.version.cuda; print(actual); print('CUDA build',torch.version.cuda,'device available',torch.cuda.is_available())";
        var script=check.Replace("EXPECTED_TORCH",JsonSerializer.Serialize(catalog.TorchVersion),StringComparison.Ordinal)
            .Replace("EXPECTED_TV",JsonSerializer.Serialize(catalog.TorchVisionVersion),StringComparison.Ordinal)
            .Replace("EXPECTED_TA",JsonSerializer.Serialize(catalog.TorchAudioVersion),StringComparison.Ordinal);
        await Run(python,["-I","-B","-c",script],paths.VirtualEnvironment,env,log,ct,"验证 Python 包与 CUDA 版本");
        await Run(python,["-m","pip","check"],paths.VirtualEnvironment,env,log,ct,"检查依赖一致性");
    }

    internal static CommandSpec HealthCheckCommand(EnvironmentProfile profile,int port,IReadOnlyDictionary<string,string?> env)
    {
        var args=new List<string>{"-u","main.py",profile.Launch.Attention=="sage"?"--use-sage-attention":"--cpu",
            "--disable-auto-launch","--listen","127.0.0.1","--port",port.ToString()};
        return new(profile.PythonPath,args,profile.ComfyPath,env);
    }

    private async Task HealthCheck(EnvironmentProfile profile,IReadOnlyDictionary<string,string?> env,Action<string>? log,CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();var port=FreePort();var info=ProcessRunner.StartInfo(HealthCheckCommand(profile,port,env));
        using var process=new Process{StartInfo=info};process.OutputDataReceived+=(_,e)=>{if(e.Data!=null)log?.Invoke("ComfyUI: "+e.Data);};process.ErrorDataReceived+=(_,e)=>{if(e.Data!=null)log?.Invoke("ComfyUI: "+e.Data);};
        process.Start();process.BeginOutputReadLine();process.BeginErrorReadLine();
        try
        {
            using var probe=new HttpClient{Timeout=TimeSpan.FromSeconds(2)};var deadline=DateTime.UtcNow.AddMinutes(3);
            while(DateTime.UtcNow<deadline)
            {
                ct.ThrowIfCancellationRequested();if(process.HasExited)throw new InvalidOperationException("ComfyUI 健康检查启动失败，退出码 "+process.ExitCode);
                try{using var response=await probe.GetAsync($"http://127.0.0.1:{port}/system_stats",ct);if(response.IsSuccessStatusCode){log?.Invoke("ComfyUI 健康检查通过。");return;}}catch(HttpRequestException){}catch(TaskCanceledException) when(!ct.IsCancellationRequested){}
                await Task.Delay(500,ct);
            }
            throw new TimeoutException("ComfyUI 在 3 分钟内未通过本地健康检查。");
        }
        finally
        {try{if(!process.HasExited)process.Kill(entireProcessTree:true);await process.WaitForExitAsync();}catch(InvalidOperationException){}}
    }

    private static int FreePort()
    {var listener=new TcpListener(System.Net.IPAddress.Loopback,0);listener.Start();var port=((IPEndPoint)listener.LocalEndpoint).Port;listener.Stop();return port;}

    internal static string PrepareStaging(string root,string name)
    {
        var staging=Path.Combine(LauncherPaths.TempRoot(root),name);var marker=Path.Combine(staging,".chuangjie-owned");
        if(Directory.Exists(staging))
        {
            if(!File.Exists(marker)||File.ReadAllText(marker)!="ChuangJie Launcher managed staging")throw new IOException("临时目标目录已存在且无法确认归属，保留原文件并停止："+staging);
            Directory.Delete(staging,true);
        }
        Directory.CreateDirectory(staging);File.WriteAllText(marker,"ChuangJie Launcher managed staging");return staging;
    }

    internal static string PrepareCloneStaging(string root,string name)
    {
        var staging=PrepareStaging(root,name);
        return Path.Combine(staging,"checkout");
    }

    private static Dictionary<string,string?> RootEnvironment(string root,NetworkSettings network)
    {
        var env=LauncherPaths.ManagedProcessEnvironment(root);foreach(var (key,value) in NetworkEnvironment.Build(network))env[key]=value;return env;
    }

    private sealed class DownloadObserver(Action<DownloadProgress> report):IProgress<DownloadProgress>
    { public void Report(DownloadProgress value)=>report(value); }

    private async Task Run(string file,IReadOnlyList<string> args,string working,IReadOnlyDictionary<string,string?> env,Action<string>? log,CancellationToken ct,string step,Action<DownloadProgress>? downloadProgress=null,NetworkSettings? network=null)
    {
        log?.Invoke(step+"…");var result=await new NetworkCommandRunner(runner,channel:"kernel").RunAsync(new(file,args,working,env){OnDownloadProgress=downloadProgress},network,log,ct);result.EnsureSuccess();
    }
}
