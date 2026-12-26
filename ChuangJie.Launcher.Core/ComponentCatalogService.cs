using System.Net;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Xml.Linq;

namespace ChuangJie.Launcher.Core;

/// <summary>
/// Read-only probes and official catalogs. No installation, registry, PATH or driver mutations.
/// Python's deliberately conservative adapter range is 3.10–3.13 (the launcher's validated
/// interpreter family); NuGet distributions must be unpacked side by side, using tools/python.exe.
/// They are CI distributions, not system installers. Each installation must still health-check
/// venv/ensurepip and its dependency set before activating a new environment.
/// A successful empty catalog is returned only after a successful, recognized source response;
/// network/schema/checksum failures propagate so the caller can preserve its persistent cache.
/// </summary>
public sealed class ComponentCatalogService(IProcessRunner runner,HttpClient? client=null) : IDisposable
{
    private readonly HttpClient http=client??new HttpClient{Timeout=TimeSpan.FromSeconds(60)};
    private readonly bool ownsClient=client is null;
    private readonly SemaphoreSlim pythonGate=new(1,1);
    private IReadOnlyList<ComponentOption>? pythonCatalog;
    private DateTimeOffset pythonCatalogExpires;
    private const string TorchPage="https://pytorch.org/get-started/previous-versions/";
    private const string MirrorTorchPage="https://mirrors.aliyun.com/pytorch-wheels/";
    private static string TransformTorchMirrorUrl(string url)
    {
        if(!Uri.TryCreate(url,UriKind.Absolute,out var uri)||uri.Host is not ("download.pytorch.org" or "download-r2.pytorch.org")||
            !Regex.IsMatch(uri.AbsolutePath,@"\A/whl/(cpu|cu[0-9]{2,3})/[A-Za-z0-9_.+-]+/\z",RegexOptions.IgnoreCase))
            throw new InvalidDataException("PyTorch wheel 地址不属于已核验官方源，无法使用镜像");
        var segments=uri.AbsolutePath.Trim('/').Split('/');
        return MirrorTorchPage+segments[1]+"/";
    }
    private const string NugetBase="https://api.nuget.org/v3-flatcontainer/python/";
    private static readonly TimeSpan RegexTimeout=TimeSpan.FromSeconds(5);
    private static Match Match(string text,string pattern,RegexOptions flags=RegexOptions.None)=>Regex.Match(text,pattern,flags,RegexTimeout);
    private static MatchCollection Matches(string text,string pattern,RegexOptions flags=RegexOptions.None)=>Regex.Matches(text,pattern,flags,RegexTimeout);
    private static string Strip(string html)=>WebUtility.HtmlDecode(Regex.Replace(html,"<[^>]+>","",RegexOptions.None,RegexTimeout));

    private const string DetectionScript="""
        import sys, sysconfig, json, platform, importlib.metadata as md
        result = dict(executable=sys.executable, version=platform.python_version(),
            base_executable=getattr(sys, '_base_executable', sys.executable),
            is_venv=sys.prefix != sys.base_prefix,
            python_tag='cp%d%d%s' % (sys.version_info.major, sys.version_info.minor, 't' if sysconfig.get_config_var('Py_GIL_DISABLED') else ''),
            platform=sysconfig.get_platform(), packages=[], warnings=[],
            torch_version='', torchvision_version='', torchaudio_version='',
            cuda_runtime='', cuda_available=False)
        try:
            result['packages'] = sorted([dict(name=d.metadata['Name'], version=d.version)
                for d in md.distributions() if d.metadata['Name']], key=lambda p:p['name'].lower())
        except Exception as e:
            result['warnings'].append('Python packages: ' + str(e))
        for name, key in [('torch','torch_version'), ('torchvision','torchvision_version'), ('torchaudio','torchaudio_version')]:
            try:
                result[key] = md.version(name)
            except md.PackageNotFoundError:
                pass
            except Exception as e:
                result['warnings'].append(name + ' metadata: ' + str(e))
        try:
            import torch
            result['cuda_runtime'] = torch.version.cuda or ''
            result['cuda_available'] = bool(torch.cuda.is_available())
            if result['torch_version'] and str(torch.__version__) != result['torch_version']:
                result['warnings'].append('torch import version differs from package metadata: ' + str(torch.__version__))
        except Exception as e:
            result['warnings'].append('torch import: ' + str(e))
        print('CJ_COMPONENT_DETECTION:' + json.dumps(result, ensure_ascii=True))
        """;

    public async Task<ComponentDetection> DetectAsync(EnvironmentProfile p,CancellationToken ct=default)
    {
        ArgumentNullException.ThrowIfNull(p);ct.ThrowIfCancellationRequested();
        if(string.IsNullOrWhiteSpace(p.PythonPath))throw new InvalidOperationException("当前环境没有配置 Python 解释器");
        var result=await runner.RunAsync(new(p.PythonPath,["-c",DetectionScript],string.IsNullOrWhiteSpace(p.ComfyPath)?null:p.ComfyPath),cancellationToken:ct);
        result.EnsureSuccess();
        var json=result.StandardOutput.Trim();var marker=json.LastIndexOf("CJ_COMPONENT_DETECTION:",StringComparison.Ordinal);
        if(marker>=0)json=json[(marker+"CJ_COMPONENT_DETECTION:".Length)..].Split('\n')[0].Trim();
        using var document=JsonDocument.Parse(json);var root=document.RootElement;
        var warnings=root.GetProperty("warnings").EnumerateArray().Select(x=>x.GetString()??"").ToList();
        string Read(string name)=>root.GetProperty(name).GetString()??"";
        var executable=Read("executable");var version=Read("version");
        if(string.IsNullOrWhiteSpace(executable)||!Version.TryParse(version,out _))throw new InvalidDataException("Python 主检测未返回有效解释器路径或版本");
        var packages=root.GetProperty("packages").EnumerateArray().Select(x=>new PythonPackage(x.GetProperty("name").GetString()!,x.GetProperty("version").GetString()!)).ToArray();
        var gitPath="";var gitVersion="";var driverVersion="";var driverCuda="";var toolkit="";
        string? smiPath=null;string[] gpuNames=[];string[] gpuCaps=[];
        async Task Probe(string name,Func<Task> action)
        {
            try{await action();}
            catch(OperationCanceledException) when(ct.IsCancellationRequested){throw;}
            catch(Exception ex){warnings.Add(name+"："+ex.Message);}
        }
        await Probe("Git",async()=>
        {
            var configured=string.IsNullOrWhiteSpace(p.GitPath)?"git":p.GitPath;
            string resolved;
            if(Path.IsPathFullyQualified(configured))resolved=Path.GetFullPath(configured);
            else
            {
                var lookup=await runner.RunAsync(new(OperatingSystem.IsWindows()?"where.exe":"which",[configured],string.IsNullOrWhiteSpace(p.ComfyPath)?null:p.ComfyPath),cancellationToken:ct);
                lookup.EnsureSuccess();resolved=lookup.StandardOutput.Split(['\r','\n'],StringSplitOptions.RemoveEmptyEntries).FirstOrDefault()?.Trim()??"";
                if(!Path.IsPathFullyQualified(resolved))throw new InvalidDataException("无法解析实际 Git 可执行路径");
            }
            var git=await runner.RunAsync(new(resolved,["--version"]),cancellationToken:ct);git.EnsureSuccess();
            var found=Match(git.StandardOutput,@"\bgit version (\d+\.\d+[^\s]*)");
            if(!found.Success)throw new InvalidDataException("无法解析 Git 版本");
            gitPath=resolved;gitVersion=found.Groups[1].Value;
        });
        await Probe("NVIDIA 驱动（可选）",async()=>
        {
            var candidates=new List<string>{"nvidia-smi"};
            // Resolve PATH once, then use the same selected binary for both driver and GPU
            // queries. Old drivers may not support compute_cap; never infer it from a name.
            try
            {
                var lookup=await runner.RunAsync(new(OperatingSystem.IsWindows()?"where.exe":"which",["nvidia-smi"]),cancellationToken:ct);
                if(lookup.Success)
                {
                    var resolved=lookup.StandardOutput.Split(['\r','\n'],StringSplitOptions.RemoveEmptyEntries).FirstOrDefault()?.Trim();
                    if(resolved is not null&&Path.IsPathFullyQualified(resolved)&&
                        Path.GetFileNameWithoutExtension(resolved).Equals("nvidia-smi",StringComparison.OrdinalIgnoreCase))candidates.Insert(0,resolved);
                }
            }
            catch(OperationCanceledException) when(ct.IsCancellationRequested){throw;}
            catch(Exception){ /* Fall through to the executable name and known vendor paths. */ }
            if(OperatingSystem.IsWindows())
            {
                candidates.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.System),"nvidia-smi.exe"));
                candidates.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),"NVIDIA Corporation","NVSMI","nvidia-smi.exe"));
            }
            CommandResult? smi=null;Exception? lastFailure=null;
            foreach(var path in candidates.Distinct(StringComparer.OrdinalIgnoreCase))
            {
                if(path!="nvidia-smi"&&!File.Exists(path))continue;
                try{smi=await runner.RunAsync(new(path,[]),cancellationToken:ct);smi.EnsureSuccess();smiPath=path;break;}
                catch(OperationCanceledException) when(ct.IsCancellationRequested){throw;}
                catch(Exception ex){lastFailure=ex;smi=null;}
            }
            if(smi is null)throw new InvalidOperationException("找不到可用的 nvidia-smi（已检查 PATH、System32 和 NVSMI）",lastFailure);
            var driver=Match(smi.StandardOutput,@"(?:Driver|KMD) Version:\s*([\d.]+)");
            var cuda=Match(smi.StandardOutput,@"CUDA(?: UMD)? Version:\s*(\d+\.\d+)");
            driverVersion=driver.Groups[1].Value;driverCuda=cuda.Groups[1].Value;
            if(!driver.Success||!cuda.Success)throw new InvalidDataException("未取得驱动版本或驱动最大 CUDA 版本");
        });
        await Probe("GPU 计算能力（可选；未知时仅提供 CPU 组合）",async()=>
        {
            if(smiPath is null)throw new InvalidOperationException("没有可用的 nvidia-smi");
            var query=await runner.RunAsync(new(smiPath,["--query-gpu=name,compute_cap","--format=csv,noheader"]),cancellationToken:ct);
            query.EnsureSuccess();
            var names=new List<string>();var caps=new List<string>();
            static string CsvField(string value)
            {
                value=value.Trim();
                return value.Length>=2&&value[0]=='"'&&value[^1]=='"'?value[1..^1].Replace("\"\"","\""):value;
            }
            foreach(var row in query.StandardOutput.Split(['\r','\n'],StringSplitOptions.RemoveEmptyEntries))
            {
                if(string.IsNullOrWhiteSpace(row))continue;
                var comma=row.LastIndexOf(',');
                if(comma<=0)throw new InvalidDataException("无法解析 GPU 名称和计算能力");
                names.Add(CsvField(row[..comma]));caps.Add(CsvField(row[(comma+1)..]));
            }
            gpuNames=names.ToArray();gpuCaps=caps.ToArray();
            if(gpuCaps.Length==0||gpuCaps.Any(x=>!KnownCapability(x)))
                warnings.Add("GPU 计算能力未知或尚未适配；仅提供 CPU 组合，不按显卡名称猜测架构");
        });
        await Probe("系统 CUDA Toolkit（可选，仅检测）",async()=>
        {
            var nvcc=await runner.RunAsync(new("nvcc",["--version"]),cancellationToken:ct);nvcc.EnsureSuccess();
            var found=Match(nvcc.StandardOutput,@"release\s+(\d+\.\d+)");
            if(!found.Success)throw new InvalidDataException("无法解析 nvcc 版本");toolkit=found.Groups[1].Value;
        });
        return new(){PythonPath=executable,PythonVersion=version,BasePythonPath=Read("base_executable"),
            PythonTag=Read("python_tag"),Platform=Read("platform"),IsVenv=root.GetProperty("is_venv").GetBoolean(),
            TorchVersion=Read("torch_version"),TorchVisionVersion=Read("torchvision_version"),TorchAudioVersion=Read("torchaudio_version"),
            CudaRuntime=Read("cuda_runtime"),CudaAvailable=root.GetProperty("cuda_available").GetBoolean(),
            Packages=packages,GitPath=gitPath,GitVersion=gitVersion,DriverVersion=driverVersion,DriverCuda=driverCuda,
            GpuNames=gpuNames,GpuComputeCapabilities=gpuCaps,ToolkitVersion=toolkit,Warnings=warnings.ToArray()};
    }

    public Task<IReadOnlyList<ComponentOption>> GetOptionsAsync(string component,ComponentDetection detection,CancellationToken ct=default)
    {
        ArgumentNullException.ThrowIfNull(detection);ct.ThrowIfCancellationRequested();
        return component.ToLowerInvariant() switch
        {
            "python"=>PythonOptionsAsync(detection,ct),
            "torch" or "pytorch" or "cuda"=>TorchOptionsAsync(detection,ct),
            "git"=>GitOptionsAsync(detection,ct),
            _=>throw new ArgumentException("未知组件："+component,nameof(component))
        };
    }
    private async Task<HttpResponseMessage> SendAsync(string url,HttpMethod method,CancellationToken ct)
    {
        using var request=new HttpRequestMessage(method,url);
        request.Headers.UserAgent.ParseAdd("ChuangJie-Launcher/ComponentCatalog");
        var response=await http.SendAsync(request,HttpCompletionOption.ResponseHeadersRead,ct);
        try{response.EnsureSuccessStatusCode();return response;}catch{response.Dispose();throw;}
    }
    private async Task<string> TextAsync(string url,CancellationToken ct)
    {using var response=await SendAsync(url,HttpMethod.Get,ct);return await response.Content.ReadAsStringAsync(ct);}
    private static bool WindowsX64(ComponentDetection d)=>d.Platform.Equals("win-amd64",StringComparison.OrdinalIgnoreCase)||d.Platform.Equals("win_amd64",StringComparison.OrdinalIgnoreCase);

    private async Task<IReadOnlyList<ComponentOption>> PythonOptionsAsync(ComponentDetection d,CancellationToken ct)
    {
        if(!WindowsX64(d))return [];
        // This source is platform/range-only, independent of environment identity or installed
        // state. Share a short successful catalog within this service; never cache failures.
        await pythonGate.WaitAsync(ct);
        try
        {
        if(pythonCatalog is not null&&DateTimeOffset.UtcNow<pythonCatalogExpires)return pythonCatalog;
        using var doc=JsonDocument.Parse(await TextAsync(NugetBase+"index.json",ct));
        var versions=doc.RootElement.GetProperty("versions").EnumerateArray().Select(x=>x.GetString()??"")
            .Where(x=>Match(x,@"^3\.(?:10|11|12|13)\.\d+$").Success).Distinct().OrderByDescending(x=>Version.Parse(x)).ToArray();
        var options=new ComponentOption[versions.Length];
        await Parallel.ForEachAsync(Enumerable.Range(0,versions.Length),new ParallelOptions{MaxDegreeOfParallelism=6,CancellationToken=ct},async(i,token)=>
        {
            var version=versions[i];var url=NugetBase+version+"/python."+version+".nupkg";
            using var response=await SendAsync(url,HttpMethod.Head,token);
            var hash=response.Headers.TryGetValues("x-ms-meta-SHA512",out var values)?values.SingleOrDefault():null;
            try{if(hash is null||Convert.FromBase64String(hash).Length!=64)throw new FormatException();}
            catch(FormatException){throw new InvalidDataException("官方 NuGet 未提供有效 SHA-512："+version);}
            options[i]=new("python-"+version,version,"官方 NuGet win-x64 私有 CI 发行包；解压 tools/python.exe；适配范围 3.10–3.13，激活前必须验收 venv/ensurepip 与依赖",NugetBase+"index.json")
            {DownloadUrl=url,Sha512=hash,PythonTag="cp3"+Version.Parse(version).Minor};
        });
        pythonCatalog=options;pythonCatalogExpires=DateTimeOffset.UtcNow.AddMinutes(10);return options;
        }
        finally{pythonGate.Release();}
    }

    private async Task<IReadOnlyList<ComponentOption>> GitOptionsAsync(ComponentDetection d,CancellationToken ct)
    {
        if(!WindowsX64(d))return [];
        var options=new List<ComponentOption>();
        // At most 200 releases, including maintenance updates, rather than only /latest.
        for(var page=1;page<=10;page++)
        {
            var source=$"https://api.github.com/repos/git-for-windows/git/releases?per_page=20&page={page}";
            string json;
            try{json=await TextAsync(source,ct);}
            catch(HttpRequestException ex) when(ex.StatusCode is HttpStatusCode.Forbidden or HttpStatusCode.TooManyRequests)
            {
                try
                {
                    options.AddRange(await GitWebOptionsAsync(ct));
                    return options.DistinctBy(x=>x.Id).Select(x=>x with{Detail=x.Detail+"；API 限流，官网 Atom 回退目录有限，仅含已核验标签"}).ToArray();
                }
                catch(OperationCanceledException) when(ct.IsCancellationRequested){throw;}
                catch(Exception fallback) when(options.Count>0)
                {
                    return options.DistinctBy(x=>x.Id).Select(x=>x with{Detail=x.Detail+$"；目录有限：API 第 {page} 页限流，网页回退失败（{fallback.Message}），保留此前已核验版本"}).ToArray();
                }
            }
            using var doc=JsonDocument.Parse(json);
            if(doc.RootElement.ValueKind!=JsonValueKind.Array)throw new InvalidDataException("GitHub releases 响应格式错误");
            if(doc.RootElement.GetArrayLength()==0)break;
            foreach(var release in doc.RootElement.EnumerateArray())
            {
                if(release.GetProperty("draft").GetBoolean()||release.GetProperty("prerelease").GetBoolean())continue;
                var tag=release.GetProperty("tag_name").GetString()??"";
                if(!Match(tag,@"^v\d+\.\d+\.\d+\.windows\.\d+$").Success)continue;
                var body=release.GetProperty("body").GetString()??"";
                foreach(var asset in release.GetProperty("assets").EnumerateArray())
                {
                    var name=asset.GetProperty("name").GetString()??"";
                    if(!Match(name,@"^MinGit-\d+\.\d+\.\d+(?:\.\d+)?-64-bit\.zip$").Success)continue;
                    var url=asset.GetProperty("browser_download_url").GetString()??"";
                    if(!Uri.TryCreate(url,UriKind.Absolute,out var uri)||uri.Scheme!="https"||uri.Host!="github.com"||
                        !uri.AbsolutePath.StartsWith("/git-for-windows/git/releases/download/"+tag+"/",StringComparison.Ordinal))throw new InvalidDataException("MinGit 下载地址不属于官方发行");
                    var digest=asset.TryGetProperty("digest",out var dig)?dig.GetString():null;
                    string? hash=digest is not null&&Match(digest,@"^sha256:[a-fA-F0-9]{64}$").Success?digest[7..]:null;
                    var bodyHash=ReleaseBodyHash(body,name);
                    if(hash is not null&&bodyHash is not null&&!hash.Equals(bodyHash,StringComparison.OrdinalIgnoreCase))throw new InvalidDataException("GitHub API 与 release 校验值冲突："+name);
                    hash??=bodyHash;
                    // Old releases without an official checksum are not safe install candidates.
                    if(hash is null)continue;
                    options.Add(new("git-"+tag[1..],tag[1..],"官方 MinGit win-x64；仅供启动器私有工具目录",source){DownloadUrl=url,Sha256=hash.ToLowerInvariant()});
                }
            }
        }
        return options.DistinctBy(x=>x.Id).ToArray();
    }
    private async Task<IReadOnlyList<ComponentOption>> GitWebOptionsAsync(CancellationToken ct)
    {
        const string prefix="https://github.com/git-for-windows/git/releases/";
        var feed=XDocument.Parse(await TextAsync(prefix.TrimEnd('/')+".atom",ct));
        XNamespace atom="http://www.w3.org/2005/Atom";
        if(feed.Root?.Name!=atom+"feed")throw new InvalidDataException("GitHub Atom 响应格式错误");
        var releases=feed.Root.Elements(atom+"entry").SelectMany(x=>x.Elements(atom+"link"))
            .Where(x=>(string?)x.Attribute("rel")=="alternate").Select(x=>(string?)x.Attribute("href")??"")
            .Where(x=>x.StartsWith(prefix+"tag/",StringComparison.Ordinal))
            .Select(x=>x[(prefix+"tag/").Length..]).Where(x=>Match(x,@"^v\d+\.\d+\.\d+\.windows\.\d+$").Success).Distinct().Take(20).ToArray();
        var options=new System.Collections.Concurrent.ConcurrentBag<ComponentOption>();
        await Parallel.ForEachAsync(releases,new ParallelOptions{MaxDegreeOfParallelism=3,CancellationToken=ct},async(tag,token)=>
        {
            var releaseUrl=prefix+"tag/"+tag;
            var body=await TextAsync(releaseUrl,token);
            var assets=await TextAsync(prefix+"expanded_assets/"+tag,token);
            if(!Match(assets,@"<a\b|<ul\b",RegexOptions.IgnoreCase).Success)throw new InvalidDataException("GitHub expanded_assets 格式错误");
            foreach(Match link in Matches(assets,"href\\s*=\\s*[\"']([^\"']+)[\"']",RegexOptions.IgnoreCase))
            {
                if(!Uri.TryCreate(new Uri("https://github.com"),WebUtility.HtmlDecode(link.Groups[1].Value),out var download)||
                    download.Scheme!="https"||download.Host!="github.com"||
                    !download.AbsolutePath.StartsWith("/git-for-windows/git/releases/download/"+tag+"/",StringComparison.Ordinal))continue;
                var name=Uri.UnescapeDataString(download.Segments[^1]);
                if(!Match(name,@"^MinGit-\d+\.\d+\.\d+(?:\.\d+)?-64-bit\.zip$").Success)continue;
                var hash=ReleaseBodyHash(body,name);
                if(hash is null)continue;
                // Expanded assets may expose its own digest. If present it must agree with
                // the filename-bound release checksum row; never use adjacent assets' digests.
                foreach(Match copy in Matches(assets,@"<clipboard-copy\b[^>]*>",RegexOptions.IgnoreCase))
                {
                    var label=Match(copy.Value,"aria-label=[\"']([^\"']*)[\"']").Groups[1].Value;
                    if(WebUtility.HtmlDecode(label)!="Copy to clipboard digest for "+name)continue;
                    var digest=Match(copy.Value,"\\bvalue=[\"']sha256:([a-fA-F0-9]{64})[\"']");
                    if(digest.Success&&!digest.Groups[1].Value.Equals(hash,StringComparison.OrdinalIgnoreCase))throw new InvalidDataException("GitHub 附件与 release 校验值冲突："+name);
                }
                options.Add(new("git-"+tag[1..],tag[1..],"官方 MinGit win-x64；官网校验表与附件链接核验；目录有限（Atom）",releaseUrl)
                {DownloadUrl=download.AbsoluteUri,Sha256=hash.ToLowerInvariant()});
            }
        });
        return options.DistinctBy(x=>x.Id).OrderByDescending(x=>Version.Parse(x.Version.Replace(".windows.","."))).ToArray();
    }
    private static string? ReleaseBodyHash(string body,string name)
    {
        // GitHub renders markdown tables across multiple HTML lines. Treat a table row as
        // one unit, preserving the exact association between filename and checksum.
        var rows=Matches(body,@"<tr\b[^>]*>.*?</tr>",RegexOptions.Singleline|RegexOptions.IgnoreCase).Cast<Match>()
            .Select(x=>Strip(Regex.Replace(x.Value,@"</?t[dh]\b[^>]*>"," ",RegexOptions.IgnoreCase,RegexTimeout))).ToList();
        rows.AddRange(Strip(body).Split('\n'));
        foreach(var line in rows)
        {
            // Bind checksum to the exact filename, never to a nearby unrelated asset.
            var file=Regex.Escape(name);
            var match=Match(line,@"(?<![A-Za-z0-9_.-])"+file+@"(?![A-Za-z0-9_.-])");
            if(!match.Success)continue;
            var hashes=Matches(line,@"(?<![a-fA-F0-9])[a-fA-F0-9]{64}(?![a-fA-F0-9])");
            if(hashes.Count==1)return hashes[0].Value;
        }
        return null;
    }

    private sealed record TorchCommand(string[] Packages,string Index,string Cuda);
    private static IReadOnlyList<TorchCommand> ParseTorchCommands(string html)
    {
        var commands=new List<TorchCommand>();var section="";var recognized=false;
        foreach(Match token in Matches(html,@"<h[1-6]\b[^>]*>.*?</h[1-6]>|<pre\b[^>]*>.*?</pre>",RegexOptions.Singleline|RegexOptions.IgnoreCase))
        {
            if(!token.Value.StartsWith("<pre",StringComparison.OrdinalIgnoreCase))
            {section=Strip(token.Value).Trim();continue;}
            var text=Strip(token.Value);if(text.Contains("pip install torch==",StringComparison.Ordinal)||text.Contains("pip3 install torch==",StringComparison.Ordinal))recognized=true;
            if(Match(section,@"OSX|macOS|Linux only",RegexOptions.IgnoreCase).Success)continue;
            var linuxOnly=false;
            foreach(var raw in text.Split('\n'))
            {
                var line=raw.Trim();
                if(line.StartsWith('#')){linuxOnly=line.Contains("Linux only",StringComparison.OrdinalIgnoreCase);continue;}
                if(linuxOnly||!Match(line,@"^(?:pip|pip3) install ").Success)continue;
                var index=Match(line,@"(?:^|\s)--index-url\s+(https://download\.pytorch\.org/whl/(cpu|cu\d{2,3}))/?(?:\s|$)");
                if(!index.Success)continue;
                var channel=index.Groups[2].Value;var cuda=channel=="cpu"?"cpu":CudaVersion(channel);
                var packages=Matches(line,@"(?:^|\s)(torch|torchvision|torchaudio)==(\d+\.\d+\.\d+(?:\+(?:cpu|cu\d{2,3}))?)(?=\s|$)")
                    .Cast<Match>().ToDictionary(x=>x.Groups[1].Value,x=>x.Groups[2].Value);
                if(packages.Count!=3||!new[]{"torch","torchvision","torchaudio"}.All(packages.ContainsKey))continue;
                commands.Add(new(new[]{"torch","torchvision","torchaudio"}.Select(p=>p+"=="+packages[p]).ToArray(),index.Groups[1].Value,cuda));
            }
        }
        if(!recognized)throw new InvalidDataException("PyTorch 官方页面缺少可识别的 pip 安装指令，不能覆盖已有目录缓存");
        return commands.DistinctBy(x=>string.Join(" ",x.Packages)+x.Index).ToArray();
    }
    private static string CudaVersion(string channel)=>channel[2..^1]+"."+channel[^1];

    private static bool KnownCapability(string value)=>value is
        "5.0" or "5.2" or "5.3" or "6.0" or "6.1" or "6.2" or "7.0" or "7.5" or
        "8.0" or "8.6" or "8.9" or "9.0" or "10.0" or "12.0";

    // Conservative necessary conditions for official binaries, not a promise that every
    // kernel/library supports every device. Keep post-install tensor execution on each GPU.
    // Official policy evidence:
    // https://pytorch.org/blog/pytorch-2-7/ (Blackwell, CUDA 12.8, Torch 2.7)
    // https://docs.nvidia.com/cuda/cuda-features-archive/index.html (architecture introductions/removals)
    // https://dev-discuss.pytorch.org/t/3128 (Torch 2.8 cu128/cu129 removes Maxwell/Pascal)
    // https://github.com/pytorch/pytorch/releases/tag/v2.11.0 (cu128/cu129 removes Volta)
    private static bool SupportsHardware(TorchCommand command,ComponentDetection detection)
    {
        if(command.Cuda=="cpu")return true;
        if(!Version.TryParse(detection.DriverCuda,out var driver)||!Version.TryParse(command.Cuda,out var cuda)||cuda>driver||
            detection.GpuComputeCapabilities.Length==0||detection.GpuComputeCapabilities.Any(c=>!KnownCapability(c)))return false;
        if(!Version.TryParse(command.Packages[0].Split("==")[1].Split('+')[0],out var torch))return false;
        foreach(var cap in detection.GpuComputeCapabilities)
        {
            var minimumCuda=cap switch
            {
                "10.0" or "12.0"=>new Version(12,8),
                "9.0" or "8.9"=>new Version(11,8),
                "8.6"=>new Version(11,1),
                "8.0"=>new Version(11,0),
                "7.5"=>new Version(10,0),
                _=>new Version(0,0)
            };
            if(cuda<minimumCuda)return false;
            if(cap is "10.0" or "12.0"&&torch<new Version(2,7,0))return false;
            if(cap=="9.0"&&torch<new Version(2,0,0))return false;
            if(Version.Parse(cap)<new Version(7,5)&&cuda>=new Version(13,0))return false;
            if(cap=="7.0"&&torch>=new Version(2,11,0)&&cuda>=new Version(12,8))return false;
            if(cap[0] is '5' or '6'&&torch>=new Version(2,8,0)&&cuda>=new Version(12,8))return false;
        }
        return true;
    }

    private async Task<IReadOnlyList<ComponentOption>> TorchOptionsAsync(ComponentDetection d,CancellationToken ct)
    {
        if(!WindowsX64(d)||!Match(d.PythonTag,@"^cp3\d{2}$").Success)return [];
        IReadOnlyList<TorchCommand> commands;
        string catalogSource;var catalogMirrorNote=new System.Text.StringBuilder();
        try
        {
            commands=ParseTorchCommands(await TextAsync(TorchPage,ct));catalogSource="PyTorch 官方";
        }
        catch(OperationCanceledException) when(ct.IsCancellationRequested){throw;}
        catch(Exception ex)
        {
            commands=ParseTorchCommands(await TextAsync(MirrorTorchPage,ct));
            catalogSource="阿里云镜像";
            catalogMirrorNote.Append("官方目录加载失败后使用阿里云镜像；").Append(ex.Message);
        }
        var candidates=commands.Where(x=>SupportsHardware(x,d)).ToArray();
        // Fetch each wheel index once per query, limiting parallelism. A failed index is a failed
        // refresh, whereas a successful index without the requested wheel is an incompatible set.
        var indices=candidates.SelectMany(c=>c.Packages.Select(p=>c.Index+"/"+p.Split("==")[0]+"/")).Distinct().ToArray();
        var pages=new System.Collections.Concurrent.ConcurrentDictionary<string,string>();
        await Parallel.ForEachAsync(indices,new ParallelOptions{MaxDegreeOfParallelism=6,CancellationToken=ct},async(url,token)=>
        {
            string html;
            try{html=await TextAsync(url,token);}
            catch(OperationCanceledException) when(token.IsCancellationRequested&&!ct.IsCancellationRequested){throw;}
            catch(Exception)
            {
                html=await TextAsync(TransformTorchMirrorUrl(url),token);
                catalogMirrorNote.Append(" 官方 wheel 索引加载失败后使用阿里云镜像。");
            }
            if(!Match(html,@"Links for\s+|href\s*=\s*[""'][^""']*\.whl",RegexOptions.IgnoreCase).Success)throw new InvalidDataException("PyTorch wheel 索引格式错误："+url);
            pages[url]=html;
        });
        var options=new List<ComponentOption>();
        foreach(var c in candidates)
        {
            ct.ThrowIfCancellationRequested();var exact=new List<string>();
            foreach(var package in c.Packages)
            {
                var split=package.Split("==");var name=split[0];var requested=split[1];var index=c.Index+"/"+name+"/";
                var channel=c.Index.Split('/')[^1];var versions=new List<string>();
                foreach(Match anchor in Matches(pages[index],"href\\s*=\\s*[\"']([^\"']+)[\"']",RegexOptions.IgnoreCase))
                {
                    var href=WebUtility.HtmlDecode(anchor.Groups[1].Value);
                    if(Uri.TryCreate(new Uri(index+"/"),href,out var wheel)&&wheel.Host is not ("download.pytorch.org" or "download-r2.pytorch.org"))continue;
                    var filename=Uri.UnescapeDataString(href.Split('#')[0].Split('?')[0].Split('/')[^1]);
                    var match=Match(filename,"^"+Regex.Escape(name)+@"-(\d+\.\d+\.\d+(?:\+(?:cpu|cu\d{2,3}))?)-"+Regex.Escape(d.PythonTag)+"-"+Regex.Escape(d.PythonTag)+@"-win_amd64\.whl$");
                    if(!match.Success)continue;var found=match.Groups[1].Value;
                    if(requested.Contains('+')?found!=requested:found!=requested&&found!=requested+"+"+channel)continue;
                    versions.Add(found);
                }
                var selected=versions.Distinct().OrderByDescending(v=>v.Contains('+')).ThenBy(v=>v,StringComparer.Ordinal).FirstOrDefault();
                if(selected is null)break;exact.Add(name+"=="+selected);
            }
            if(exact.Count!=3)continue;
            var version=exact[0].Split("==")[1];
            var detail=string.Join(" / ",exact)+"；"+(c.Cuda=="cpu"?"CPU":"PyTorch 配套 CUDA "+c.Cuda+
                "；保守硬件策略：全部 GPU 的计算能力（"+string.Join(", ",d.GpuComputeCapabilities)+
                "）均须满足架构引入/移除边界与驱动上限；安装后仍须逐卡 GPU 张量验收，不修改系统 Toolkit 或驱动；目录来源："+catalogSource
                +(catalogMirrorNote.Length>0?"；"+catalogMirrorNote:""));
            options.Add(new("torch-"+version+"-"+d.PythonTag+"-"+c.Cuda,version,detail,TorchPage)
            {Packages=exact.ToArray(),IndexUrl=c.Index,Cuda=c.Cuda,PythonTag=d.PythonTag});
        }
        return options.DistinctBy(x=>x.Id).OrderByDescending(x=>Version.Parse(x.Version.Split('+')[0])).ThenBy(x=>x.Cuda).ToArray();
    }
    public void Dispose(){if(ownsClient)http.Dispose();}
}
