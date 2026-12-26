using System.Collections;
using System.IO.Compression;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ChuangJie.Launcher.Core;

/// <summary>Prepares an independently verified candidate. The caller owns active-profile commit and running-task guards.</summary>
public sealed class ComponentEnvironmentService(IProcessRunner runner,string installationRoot,HttpClient? client=null)
{
    private static readonly string[] TorchNames=["torch","torchvision","torchaudio"];
    private static readonly Regex PackageSpec=new(@"\A(?<name>[A-Za-z0-9][A-Za-z0-9_.-]*)(?:==(?<version>[A-Za-z0-9][A-Za-z0-9.!+_-]*))?\z",RegexOptions.CultureInvariant);
    private static readonly Regex TorchPin=new(@"\A(torch|torchvision|torchaudio)==([A-Za-z0-9][A-Za-z0-9.!+_-]*)\z",RegexOptions.IgnoreCase|RegexOptions.CultureInvariant);
    private readonly string root=Path.GetFullPath(installationRoot);

    // A nested venv's --system-site-packages sees the base interpreter, not the source venv.
    // Capture the source's effective package order, including earlier kernel patches, in a flat path file.
    private const string InheritKernelPackages="""
        import pathlib, sys
        paths = [pathlib.Path(p) for p in sys.path]
        packages = [p for p in paths if p.name.lower() == 'site-packages' and p.is_absolute() and p.is_dir()]
        if not packages:
            raise RuntimeError('No site-packages directory found in the source Python environment')
        with open(sys.argv[1], 'x', encoding='ascii') as link:
            for path in packages:
                print('import site; site.addsitedir(' + ascii(str(path)) + ')', file=link)
        """;

    public async Task<EnvironmentProfile> PrepareKernelEnvironmentAsync(EnvironmentProfile source,NetworkSettings network,
        Action<string>? log=null,IProgress<DownloadProgress>? progress=null,CancellationToken ct=default)
    {
        ArgumentNullException.ThrowIfNull(source);ArgumentNullException.ThrowIfNull(network);ct.ThrowIfCancellationRequested();
        var requirements=Path.GetFullPath(Path.Combine(source.ComfyPath,"requirements.txt"));
        if(!File.Exists(requirements))throw new FileNotFoundException("当前 ComfyUI 版本缺少 requirements.txt，已保留原环境。",requirements);
        RequireExecutable(source.PythonPath);

        var gitDirectory=ResolveGitDirectory(source);
        var frozen=await Run(source.PythonPath,["-m","pip","freeze","--all","--disable-pip-version-check"],
            source.ComfyPath,network,null,progress,ct,gitDirectory);
        var installed=FreezeLines(frozen.StandardOutput);
        var torchConstraints=TorchEntries(installed);
        var environmentRoot=NewDirectory(LauncherPaths.EnvironmentsRoot(root),"kernel-");
        var python=Path.Combine(environmentRoot,"Scripts","python.exe");

        log?.Invoke("正在建立复用已有软件包的轻量环境");
        await Run(source.PythonPath,["-I","-m","venv",environmentRoot],
            source.ComfyPath,network,log,progress,ct,gitDirectory);
        RequireExecutable(python);
        var packages=Path.Combine(environmentRoot,"Lib","site-packages");
        EnsureSafeDirectory(packages);
        var inherited=Path.Combine(packages,"chuangjie-kernel.pth");
        await Run(source.PythonPath,["-I","-B","-c",InheritKernelPackages,inherited],
            source.ComfyPath,network,log,progress,ct,gitDirectory);

        var arguments=new List<string>{"-m","pip","install","--disable-pip-version-check","--no-input","-r",requirements};
        AddIndex(arguments,network);
        AddTorchIndexes(arguments,installed);
        if(torchConstraints.Count>0)
        {
            var constraintPath=Path.Combine(environmentRoot,"torch-constraints.txt");
            await File.WriteAllLinesAsync(constraintPath,torchConstraints,new UTF8Encoding(false),ct);
            arguments.AddRange(["--constraint",constraintPath]);
        }

        log?.Invoke("正在按目标 ComfyUI 版本补齐缺失依赖");
        await Run(python,arguments,source.ComfyPath,network,log,progress,ct,gitDirectory);
        var candidate=source with{PythonPath=python};
        var remaining=await new DependencyAuditService(runner).FindMissingAsync(candidate,ct);
        if(remaining.Count>0)throw new InvalidOperationException("目标版本依赖未满足："+string.Join(", ",remaining));
        await Run(python,["-m","pip","check","--disable-pip-version-check"],source.ComfyPath,network,log,progress,ct,gitDirectory);
        return candidate;
    }

    public async Task<EnvironmentProfile> PrepareAsync(EnvironmentProfile source,string component,ComponentOption? option,
        NetworkSettings network,string? package=null,string? action=null,Action<string>? log=null,
        IProgress<DownloadProgress>? progress=null,CancellationToken ct=default)
    {
        ct.ThrowIfCancellationRequested();ArgumentNullException.ThrowIfNull(source);ArgumentNullException.ThrowIfNull(network);
        source=source with{Launch=source.Launch with{ExtraArguments=[..source.Launch.ExtraArguments]}};
        network=network with{};if(option!=null)option=option with{Packages=[..option.Packages]};
        component=component.ToLowerInvariant();if(component=="packages")component="package";
        if(component is not ("python" or "git" or "torch" or "package"))throw new ArgumentException("未知环境组件");
        action=(action??"install").ToLowerInvariant();
        if(component=="package")ValidatePackage(source,package,action);
        if(component=="torch")ValidateTorch(option);
        if(component is "python" or "git")ValidateDownload(option);
        var candidate=source with{Launch=source.Launch with{ExtraArguments=[..source.Launch.ExtraArguments]}};
        if(component=="git")
        {
            candidate.GitPath=await PrepareTool("git",option!,network,log,progress,ct);
            ct.ThrowIfCancellationRequested();return candidate;
        }
        RequireExecutable(source.PythonPath);
        if(!Directory.Exists(source.ComfyPath))throw new DirectoryNotFoundException("当前 ComfyUI 工作目录不存在");
        var gitDirectory=ResolveGitDirectory(source);
        // Snapshot is read-only and includes pip/build tools and PEP 610 direct/editable requirements.
        log?.Invoke("正在读取现有环境的依赖清单");
        var frozen=await Run(source.PythonPath,["-m","pip","freeze","--all","--disable-pip-version-check"],source.ComfyPath,network,null,progress,ct,gitDirectory);
        var original=FreezeLines(frozen.StandardOutput);
        if(gitDirectory==null&&original.Any(x=>x.Contains("git+",StringComparison.OrdinalIgnoreCase)))
            throw new InvalidDataException("原环境包含 Git VCS 依赖，但配置的 Git 不可用；请先在 Git 页准备私有工具");
        var torchConstraints=action=="requirements"?RequiredTorchConstraints(original):[];
        string basePython;
        if(component=="python")basePython=await PrepareTool("python",option!,network,log,progress,ct,gitDirectory);
        else
        {
            var detected=await Run(source.PythonPath,["-I","-c","import sys,json; print(json.dumps(sys._base_executable,ensure_ascii=True))"],source.ComfyPath,network,null,progress,ct,gitDirectory);
            basePython=JsonSerializer.Deserialize<string>(detected.StandardOutput.Trim())??throw new InvalidDataException("基解释器路径为空");RequireExecutable(basePython);
        }
        // venv scripts embed this absolute directory. Never rename the directory after creation.
        var envRoot=NewDirectory(LauncherPaths.EnvironmentsRoot(root),"component-");
        log?.Invoke($"准备独立环境：{envRoot}；原环境保持可用");
        log?.Invoke("正在创建独立候选环境");
        var requirements=Path.Combine(envRoot,"source-requirements.txt");
        await File.WriteAllTextAsync(requirements,Regex.Replace(frozen.StandardOutput,@"(?m)^[^\r\n]+",m=>CanonicalRequirement(m.Value)),new UTF8Encoding(false),ct);
        await Run(basePython,["-I","-m","venv",envRoot],source.ComfyPath,network,log,progress,ct,gitDirectory);
        var python=Path.Combine(envRoot,"Scripts","python.exe");RequireExecutable(python);
        var isolation="import sys, pathlib; assert sys.prefix != sys.base_prefix; assert pathlib.Path(sys.prefix).resolve() == pathlib.Path("+JsonSerializer.Serialize(envRoot)+").resolve()";
        await Run(python,["-I","-c",isolation],source.ComfyPath,network,log,progress,ct,gitDirectory);
        if(original.Count>0)
        {
            log?.Invoke("正在恢复现有依赖到候选环境");
            var restore=new List<string>{"-m","pip","install","--disable-pip-version-check","--no-input","--no-deps","-r",requirements};
            AddIndex(restore,network);AddTorchIndexes(restore,original);
            await Run(python,restore,source.ComfyPath,network,log,progress,ct,gitDirectory);
        }
        var restored=await Run(python,["-m","pip","freeze","--all","--disable-pip-version-check"],source.ComfyPath,network,null,progress,ct,gitDirectory);
        if(!original.SetEquals(FreezeLines(restored.StandardOutput)))
            throw new InvalidDataException("新环境未精确保留原依赖（含直接 URL / 可编辑依赖），已中止切换，原环境未修改");
        if(component=="torch")
        {
            log?.Invoke("正在安装所选的 PyTorch 组合");
            var args=new List<string>{"-m","pip","install","--disable-pip-version-check","--no-input","--upgrade","--index-url",option!.IndexUrl!,"--extra-index-url",Index(network)};
            args.AddRange(option.Packages);await Run(python,args,source.ComfyPath,network,log,progress,ct,gitDirectory);
        }
        else if(component=="package")
        {
            log?.Invoke(action=="uninstall"?"正在从候选环境卸载所选依赖":"正在处理所选依赖及其兼容版本");
            List<string> args;
            if(action=="uninstall")args=["-m","pip","uninstall","--disable-pip-version-check","--no-input","-y",package!];
            else
            {
                args=["-m","pip","install","--disable-pip-version-check","--no-input"];
                AddIndex(args,network);AddTorchIndexes(args,original);
                if(action=="requirements")
                {
                    var constraints=Path.Combine(envRoot,"torch-constraints.txt");
                    await File.WriteAllLinesAsync(constraints,torchConstraints,new UTF8Encoding(false),ct);
                    args.AddRange(["-r",Path.GetFullPath(package!),"-c",constraints]);
                }
                else{if(action=="update")args.Add("--upgrade");args.Add(package!);}
            }
            await Run(python,args,source.ComfyPath,network,log,progress,ct,gitDirectory);
        }
        log?.Invoke("正在验证候选环境及依赖兼容性");
        await Run(python,["-m","pip","check","--disable-pip-version-check"],source.ComfyPath,network,log,progress,ct,gitDirectory);
        // Even ordinary package operations must not silently replace an existing torch combination.
        var finalFreeze=await Run(python,["-m","pip","freeze","--all","--disable-pip-version-check"],source.ComfyPath,network,null,progress,ct,gitDirectory);
        var final=FreezeLines(finalFreeze.StandardOutput);
        if(component=="package"&&!TorchEntries(original).SetEquals(TorchEntries(final)))
            throw new InvalidDataException("依赖操作改变了 PyTorch 配套包，请使用 PyTorch / CUDA 组合页；原环境未修改");
        if(component=="torch"||TorchEntries(original).Count>0)
            await CheckTorch(python,source.ComfyPath,component=="torch"?option:null,network,log,progress,ct,gitDirectory,component=="torch"?"auto":source.Launch.Device);
        ct.ThrowIfCancellationRequested();
        await File.WriteAllTextAsync(Path.Combine(envRoot,".chuangjie-component.json"),JsonSerializer.Serialize(new
            {Component=component,SourceProfile=source.Id,SourcePython=source.PythonPath,PythonPath=python,PreparedAt=DateTimeOffset.UtcNow}),ct);
        ct.ThrowIfCancellationRequested();candidate.PythonPath=python;return candidate;
    }

    private static void ValidatePackage(EnvironmentProfile source,string? package,string action)
    {
        if(action=="wheel")
        {
            if(string.IsNullOrWhiteSpace(package)||!Path.IsPathFullyQualified(package)||!File.Exists(package)
                ||!string.Equals(Path.GetExtension(package),".whl",StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException("请选择现有的本地 Wheel 文件。");
            var distribution=Normalize(Path.GetFileName(package).Split('-',2)[0]);
            if(TorchNames.Contains(distribution)||new[]{"pip","setuptools","wheel","distribute","ensurepip","virtualenv"}.Contains(distribution))
                throw new ArgumentException("请选择普通依赖的 Wheel 文件。");
            return;
        }
        if(action=="requirements")
        {
            if(string.IsNullOrWhiteSpace(package)||!Path.IsPathFullyQualified(package)||
                !Path.GetFullPath(package).Equals(Path.GetFullPath(Path.Combine(source.ComfyPath,"requirements.txt")),StringComparison.OrdinalIgnoreCase)||!File.Exists(package))
                throw new ArgumentException("只能安装当前 ComfyUI 目录的 requirements.txt");
            return;
        }
        if(action is not ("install" or "update" or "uninstall"))throw new ArgumentException("未知依赖操作");
        var match=PackageSpec.Match(package??"");
        if(!match.Success||package!.EndsWith(".whl",StringComparison.OrdinalIgnoreCase))throw new ArgumentException("仅支持包名或 name==version，不接受命令选项、URL 或 wheel");
        var name=Normalize(match.Groups["name"].Value);
        if(TorchNames.Contains(name))throw new ArgumentException("PyTorch 配套包必须在 PyTorch / CUDA 组合页操作");
        if(new[]{"pip","setuptools","wheel","distribute","ensurepip","virtualenv"}.Contains(name))throw new ArgumentException("不能通过依赖页修改环境管理工具");
        if(action is "uninstall" or "update"&&match.Groups["version"].Success)throw new ArgumentException("更新或卸载时只接受包名");
    }
    private static void ValidateTorch(ComponentOption? option)
    {
        if(option==null||option.Packages.Length!=3||!IsTorchIndex(option.IndexUrl))throw new ArgumentException("需要已核验的官方 PyTorch 三包组合");
        var matches=option.Packages.Select(x=>TorchPin.Match(x)).ToArray();
        if(matches.Any(x=>!x.Success)||!matches.Select(x=>Normalize(x.Groups[1].Value)).ToHashSet().SetEquals(TorchNames))
            throw new ArgumentException("PyTorch 组合必须包含 torch / torchvision / torchaudio 的精确版本");
    }
    private static bool IsTorchIndex(string? value)=>Uri.TryCreate(value,UriKind.Absolute,out var u)&&u.Scheme=="https"&&u.Host=="download.pytorch.org"&&
        u.IsDefaultPort&&u.UserInfo==""&&u.Query==""&&u.Fragment==""&&Regex.IsMatch(u.AbsolutePath,@"\A/whl/(cpu|cu[0-9]{2,3})/?\z");
    private static void ValidateDownload(ComponentOption? option)
    {
        if(option==null||string.IsNullOrWhiteSpace(option.Version)||!Uri.TryCreate(option.DownloadUrl,UriKind.Absolute,out var u)||u.Scheme!="https")
            throw new ArgumentException("需要带版本的 HTTPS 组件下载地址");
        if(option.Sha256==null&&option.Sha512==null)throw new ArgumentException("缺少可信 SHA-256 / SHA-512 摘要，拒绝下载和安装");
        if(option.Sha256!=null&&(option.Sha256.Length!=64||!option.Sha256.All(Uri.IsHexDigit)))throw new ArgumentException("SHA-256 摘要格式无效");
        if(option.Sha512!=null)_=Sha512Hex(option.Sha512);
    }
    // NuGet's x-ms-meta-SHA512 is standard Base64; GitHub supplies hexadecimal digests.
    private static string Sha512Hex(string digest)
    {
        if(digest.Length==128&&digest.All(Uri.IsHexDigit))return digest.ToUpperInvariant();
        try{var bytes=Convert.FromBase64String(digest);if(bytes.Length==64&&Convert.ToBase64String(bytes)==digest)return Convert.ToHexString(bytes);}
        catch(FormatException){}
        throw new ArgumentException("SHA-512 必须为 128 位十六进制或 64 字节摘要的标准 Base64");
    }
    private static string Normalize(string name)=>Regex.Replace(name.ToLowerInvariant(),"[-_.]+","-");
    private static string CanonicalRequirement(string line)
    {
        // Some pip freeze releases decode PEP 610 file/VCS URLs containing spaces.
        // Percent-escape the same URL rather than changing its origin or revision.
        var match=Regex.Match(line,@"\A([A-Za-z0-9][A-Za-z0-9_.-]*\s*@\s*)(.+)\z");
        return match.Success&&Uri.TryCreate(match.Groups[2].Value,UriKind.Absolute,out var uri)
            ?match.Groups[1].Value+uri.AbsoluteUri:line;
    }
    private static HashSet<string> FreezeLines(string text)
    {
        var lines=text.Split(['\r','\n'],StringSplitOptions.RemoveEmptyEntries).Select(x=>CanonicalRequirement(x.Trim())).Where(x=>x.Length>0&&!x.StartsWith('#')).ToHashSet(StringComparer.Ordinal);
        if(lines.Any(x=>x.StartsWith('-')&&!x.StartsWith("-e ",StringComparison.Ordinal)&&!x.StartsWith("--editable ",StringComparison.Ordinal)))
            throw new InvalidDataException("原环境 freeze 包含不支持的命令选项，无法安全迁移");
        return lines;
    }
    private static HashSet<string> TorchEntries(IEnumerable<string> lines)=>lines.Where(x=>Regex.IsMatch(x,@"\A(torch|torchvision|torchaudio)(?:==|\s*@\s*)",RegexOptions.IgnoreCase)).ToHashSet(StringComparer.Ordinal);
    private static string[] RequiredTorchConstraints(HashSet<string> lines)
    {
        var pins=lines.Where(x=>TorchPin.IsMatch(x)).ToArray();
        if(pins.Length!=3||!pins.Select(x=>Normalize(TorchPin.Match(x).Groups[1].Value)).ToHashSet().SetEquals(TorchNames))
            throw new InvalidDataException("安装 ComfyUI 依赖前需要完整、精确版本的 PyTorch 三包；请先在 PyTorch / CUDA 组合页安装");
        return pins;
    }
    private static void AddTorchIndexes(List<string> args,IEnumerable<string> frozen)
    {
        foreach(var channel in frozen.Where(x=>TorchPin.IsMatch(x)).Select(x=>Regex.Match(x,@"\+(cu[0-9]{2,3}|cpu)(?:\z|\.)",RegexOptions.IgnoreCase))
                    .Where(x=>x.Success).Select(x=>x.Groups[1].Value.ToLowerInvariant()).Distinct())
            args.AddRange(["--extra-index-url","https://download.pytorch.org/whl/"+channel]);
    }
    private static string Index(NetworkSettings network)
    {
        var index=string.IsNullOrWhiteSpace(network.PipIndexUrl)?"https://pypi.org/simple":network.PipIndexUrl;
        if(!Uri.TryCreate(index,UriKind.Absolute,out var u)||u.Scheme!="https")throw new ArgumentException("pip 源必须为 HTTPS 地址");return index;
    }
    private static void AddIndex(List<string> args,NetworkSettings network)=>args.AddRange(["--index-url",Index(network)]);

    private static string? ResolveGitDirectory(EnvironmentProfile profile)
    {
        var configured=string.IsNullOrWhiteSpace(profile.GitPath)?"git":profile.GitPath;
        string? executable=null;
        if(Path.IsPathFullyQualified(configured))executable=configured;
        else if(configured.IndexOfAny([Path.DirectorySeparatorChar,Path.AltDirectorySeparatorChar])>=0)
            executable=Path.GetFullPath(configured,profile.ComfyPath);
        else
        {
            var suffixes=OperatingSystem.IsWindows()?new[]{"",".exe",".cmd",".bat",".com"}:new[]{""};
            foreach(var part in (Environment.GetEnvironmentVariable("PATH")??"").Split(Path.PathSeparator))
            {
                var directory=part.Trim().Trim('"');if(!Path.IsPathFullyQualified(directory))continue;
                foreach(var suffix in suffixes)
                {var path=Path.Combine(directory,configured+suffix);if(File.Exists(path)){executable=path;break;}}
                if(executable!=null)break;
            }
        }
        if(executable==null)return null;
        RequireExecutable(executable);return Path.GetDirectoryName(Path.GetFullPath(executable));
    }

    private async Task<CommandResult> Run(string executable,IReadOnlyList<string> args,string working,NetworkSettings network,
        Action<string>? log,IProgress<DownloadProgress>? progress,CancellationToken ct,string? gitDirectory=null)
    {
        ct.ThrowIfCancellationRequested();
        var env=new Dictionary<string,string?>();
        // ProcessRunner inherits the parent environment: explicitly clear external pip/Python injection.
        foreach(DictionaryEntry entry in Environment.GetEnvironmentVariables())
        {
            var key=(string)entry.Key;
            if(key.StartsWith("PIP_",StringComparison.OrdinalIgnoreCase)||key.StartsWith("PYTHON",StringComparison.OrdinalIgnoreCase)||
                key.Equals("VIRTUAL_ENV",StringComparison.OrdinalIgnoreCase)||key.Equals("CONDA_PREFIX",StringComparison.OrdinalIgnoreCase))env[key]=null;
        }
        foreach(var (key,value) in LauncherPaths.ManagedProcessEnvironment(root))env[key]=value;
        foreach(var (key,value) in NetworkEnvironment.Build(network))env[key]=value;
        env["PIP_CONFIG_FILE"]=OperatingSystem.IsWindows()?"NUL":"/dev/null";env["PYTHONNOUSERSITE"]="1";
        env["PYTHONPATH"]=null;env["PYTHONHOME"]=null;env["PIP_NO_INPUT"]="1";env["PIP_DISABLE_PIP_VERSION_CHECK"]="1";
        env["PYTHONSAFEPATH"]="1";
        if(gitDirectory!=null)
        {env["PATH"]=gitDirectory+Path.PathSeparator+(Environment.GetEnvironmentVariable("PATH")??"");env["GIT_EXEC_PATH"]=null;}
        env["PIP_DEFAULT_TIMEOUT"]="120";env["PIP_RETRIES"]="5";env["PYTHONIOENCODING"]="utf-8";
        var installing=args.Count>=3&&args[0]=="-m"&&args[1]=="pip"&&args[2]=="install";
        using var inactivity=new CancellationTokenSource();
        using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct,inactivity.Token);
        var idleLimit=TimeSpan.FromMinutes(10);
        timeout.CancelAfter(TimeSpan.FromMinutes(installing?90:30));
        if(installing)inactivity.CancelAfter(idleLimit);
        try
        {
            var result=await new NetworkCommandRunner(runner).RunAsync(new(executable,args,working,env)
            {
                OnDownloadProgress=item=>
                {
                    if(installing)inactivity.CancelAfter(idleLimit);
                    progress?.Report(item);
                }
            },network,line=>
            {
                if(installing)inactivity.CancelAfter(idleLimit);
                log?.Invoke(line);
            },timeout.Token);
            timeout.Token.ThrowIfCancellationRequested();
            ct.ThrowIfCancellationRequested();result.EnsureSuccess();return result;
        }
        catch(OperationCanceledException)when(!ct.IsCancellationRequested&&timeout.IsCancellationRequested)
        {
            var reason=inactivity.IsCancellationRequested?"依赖安装连续 10 分钟没有输出或下载进展":"组件命令执行超时";
            throw new TimeoutException(reason+"，已停止操作。原环境未修改，候选目录保留用于诊断。");
        }
    }
    private async Task CheckTorch(string python,string working,ComponentOption? option,NetworkSettings network,Action<string>? log,IProgress<DownloadProgress>? progress,CancellationToken ct,string? gitDirectory,string device)
    {
        var script="import sys; import torch, torchvision, torchaudio, importlib.metadata as m; torch.zeros(1); ";
        if(option!=null)
        {
            foreach(var pin in option.Packages)
            {
                var match=TorchPin.Match(pin);var name=match.Groups[1].Value.ToLowerInvariant();var version=match.Groups[2].Value;
                script+=$"assert m.version({JsonSerializer.Serialize(name)})"+(version.Contains('+')?"":".split('+')[0]")+" == "+JsonSerializer.Serialize(version)+", 'PyTorch package version mismatch'; ";
            }
            var channel=new Uri(option.IndexUrl!).AbsolutePath.TrimEnd('/').Split('/').Last();
            script+=channel=="cpu"?"assert torch.version.cuda is None, 'Expected CPU runtime'; ":
                "assert torch.version.cuda is not None and 'cu' + torch.version.cuda.replace('.', '') == "+JsonSerializer.Serialize(channel)+", 'CUDA runtime mismatch'; ";
        }
        script+="\nif torch.version.cuda is not None and sys.argv[1] not in ('cpu', 'directml'):\n"+
            "    assert torch.cuda.is_available() and torch.cuda.device_count() > 0, 'CUDA GPU unavailable; choose a CPU combination'\n"+
            "    for device in range(torch.cuda.device_count()):\n"+
            "        with torch.cuda.device(device):\n"+
            "            x = torch.ones((16, 16), device='cuda'); y = x @ x\n"+
            "            torch.cuda.synchronize(device)\n"+
            "            assert y.sum().item() == 4096, 'CUDA tensor health check failed'\n"+
            "print(torch.__version__, torchvision.__version__, torchaudio.__version__, torch.version.cuda)";
        await Run(python,["-I","-c",script,device],working,network,log,progress,ct,gitDirectory);
    }

    private sealed record ToolReceipt(string Component,string Version,string Url,string? Sha256,string? Sha512,string Executable,string ExecutableSha256);
    private async Task<string> PrepareTool(string component,ComponentOption option,NetworkSettings network,Action<string>? log,IProgress<DownloadProgress>? progress,CancellationToken ct,string? gitDirectory=null)
    {
        var parent=Path.Combine(LauncherPaths.ToolsRoot(root),"components",component);EnsureSafeDirectory(parent);
        foreach(var directory in Directory.EnumerateDirectories(parent))
        {
            ct.ThrowIfCancellationRequested();var receiptPath=Path.Combine(directory,".chuangjie-tool.json");
            try
            {
                EnsureSafeDirectory(directory);if(!File.Exists(receiptPath))continue;RejectReparse(receiptPath);
                var receipt=JsonSerializer.Deserialize<ToolReceipt>(await File.ReadAllTextAsync(receiptPath,ct));
                if(receipt==null||receipt.Component!=component||receipt.Version!=option.Version||receipt.Url!=option.DownloadUrl||
                    !string.Equals(receipt.Sha256,option.Sha256,StringComparison.OrdinalIgnoreCase)||
                    !string.Equals(receipt.Sha512==null?null:Sha512Hex(receipt.Sha512),option.Sha512==null?null:Sha512Hex(option.Sha512),StringComparison.Ordinal))continue;
                var executable=Path.GetFullPath(Path.Combine(directory,receipt.Executable));
                if(!executable.StartsWith(directory+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase))continue;
                RequireExecutable(executable);if(!string.Equals(await Hash(executable,false,ct),receipt.ExecutableSha256,StringComparison.OrdinalIgnoreCase))continue;
                await VerifyTool(component,executable,option,network,log,progress,ct,gitDirectory);return executable;
            }
            catch(Exception ex)when(ex is IOException or UnauthorizedAccessException or JsonException or InvalidOperationException or ArgumentException)
            {log?.Invoke("跳过不可复用的私有工具："+ex.Message);}
        }
        var downloadDirectory=NewDirectory(LauncherPaths.DownloadsRoot(root),"component-");var archive=Path.Combine(downloadDirectory,"package.zip");
        using var handler=client==null?new HttpClientHandler():null;
        if(handler!=null&&!string.IsNullOrWhiteSpace(network.ProxyAddress))handler.Proxy=new WebProxy(network.ProxyAddress);
        using var owned=handler!=null?new HttpClient(handler){Timeout=Timeout.InfiniteTimeSpan}:null;
        using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);
        try
        {
            await new DownloadService(client??owned!,network:network).DownloadAsync(new Uri(option.DownloadUrl!),archive,progress,option.Sha256,timeout.Token);
            if(option.Sha512!=null&&!string.Equals(await Hash(archive,true,timeout.Token),Sha512Hex(option.Sha512),StringComparison.Ordinal))throw new InvalidDataException("SHA-512 校验失败");
        }
        catch(OperationCanceledException)when(!ct.IsCancellationRequested){throw new TimeoutException("组件下载超时，原工具未修改");}
        ct.ThrowIfCancellationRequested();var target=NewDirectory(parent,"tool-");await ExtractZip(archive,target,ct);
        var exe=component=="python"?Path.Combine(target,"tools","python.exe"):Path.Combine(target,"cmd","git.exe");
        RequireExecutable(exe);
        if(component=="python"&&!File.Exists(Path.Combine(target,"tools","Lib","venv","__init__.py")))throw new InvalidDataException("Python 包缺少 Lib/venv，不能安全创建虚拟环境");
        await VerifyTool(component,exe,option,network,log,progress,ct,gitDirectory);
        var metadata=new ToolReceipt(component,option.Version,option.DownloadUrl!,option.Sha256,option.Sha512,Path.GetRelativePath(target,exe),await Hash(exe,false,ct));
        var temp=Path.Combine(target,".chuangjie-tool.json.part");await File.WriteAllTextAsync(temp,JsonSerializer.Serialize(metadata),ct);
        ct.ThrowIfCancellationRequested();File.Move(temp,Path.Combine(target,".chuangjie-tool.json"));return exe;
    }
    private async Task VerifyTool(string component,string exe,ComponentOption option,NetworkSettings network,Action<string>? log,IProgress<DownloadProgress>? progress,CancellationToken ct,string? gitDirectory)
    {
        var result=await Run(exe,component=="python"?["-I","-c","import platform, venv, ensurepip; print(platform.python_version())"]:["--version"],Path.GetDirectoryName(exe)!,network,log,progress,ct,gitDirectory);
        var version=result.StandardOutput.Trim();var expected=option.Version.TrimStart('v','V');
        if(component=="git")version=version.StartsWith("git version ",StringComparison.Ordinal)?version[12..]:"";
        if(version!=expected&&!(component=="git"&&version.StartsWith(expected+".windows.",StringComparison.Ordinal)))
            throw new InvalidDataException($"私有 {component} 版本验证失败：需要 {expected}，实际 {version}");
    }
    private static async Task<string> Hash(string path,bool sha512,CancellationToken ct)
    {await using var stream=File.OpenRead(path);return Convert.ToHexString(sha512?await SHA512.HashDataAsync(stream,ct):await SHA256.HashDataAsync(stream,ct));}
    private static void RequireExecutable(string path)
    {
        if(!Path.IsPathFullyQualified(path)||!File.Exists(path)||new FileInfo(path).Length==0)throw new InvalidDataException("组件解释器或工具可执行文件不存在或为空："+path);
        for(var p=Path.GetFullPath(path);p!=null;p=Path.GetDirectoryName(p))RejectReparse(p);
    }
    private static void RejectReparse(string path)
    {if((File.GetAttributes(path)&FileAttributes.ReparsePoint)!=0)throw new InvalidDataException("不允许通过符号链接或重解析点写入工具目录："+path);}
    private static void EnsureSafeDirectory(string path)
    {
        for(var p=Path.GetFullPath(path);p!=null;p=Path.GetDirectoryName(p))
        {if(File.Exists(p))throw new IOException("工具目录被已有文件占用："+p);if(Directory.Exists(p))RejectReparse(p);}
        Directory.CreateDirectory(path);
    }
    private static string NewDirectory(string parent,string prefix)
    {
        EnsureSafeDirectory(parent);var directory=Path.Combine(parent,prefix+Guid.NewGuid().ToString("N"));
        if(File.Exists(directory)||Directory.Exists(directory))throw new IOException("候选目录已存在，拒绝覆盖");Directory.CreateDirectory(directory);return directory;
    }
    private static async Task ExtractZip(string archive,string target,CancellationToken ct)
    {
        using var zip=ZipFile.OpenRead(archive);var names=new HashSet<string>(StringComparer.OrdinalIgnoreCase);long total=0;
        foreach(var entry in zip.Entries)
        {
            ct.ThrowIfCancellationRequested();var name=entry.FullName.Replace('\\','/');
            var kind=(entry.ExternalAttributes>>16)&0xF000;
            if(kind!=0&&kind!=0x8000&&kind!=0x4000||(entry.ExternalAttributes&(int)FileAttributes.ReparsePoint)!=0)
                throw new InvalidDataException("ZIP 包含符号链接或特殊文件");
            if(name.StartsWith('/')||name.Contains(':')||name.Contains('\0')||name.Any(char.IsControl))throw new InvalidDataException("ZIP 路径不安全");
            var parts=name.TrimEnd('/').Split('/');
            if(parts.Any(x=>x is "" or "." or ".."||x.EndsWith(' ')||x.EndsWith('.')||x.IndexOfAny(['<','>','"','|','?','*'])>=0||
                Regex.IsMatch(x,@"\A(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|\z)",RegexOptions.IgnoreCase)))throw new InvalidDataException("ZIP 路径不安全");
            var destination=Path.GetFullPath(Path.Combine(target,Path.Combine(parts)));
            if(!destination.StartsWith(target+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase)||!names.Add(destination))throw new InvalidDataException("ZIP 路径越界或重复");
            total=checked(total+entry.Length);if(total>8L*1024*1024*1024||zip.Entries.Count>100000)throw new InvalidDataException("ZIP 展开大小超出安全限制");
            if(name.EndsWith('/')){EnsureSafeDirectory(destination);continue;}
            EnsureSafeDirectory(Path.GetDirectoryName(destination)!);
            await using var input=entry.Open();await using var output=new FileStream(destination,FileMode.CreateNew,FileAccess.Write,FileShare.None,81920,true);
            await input.CopyToAsync(output,ct);
        }
    }
}
