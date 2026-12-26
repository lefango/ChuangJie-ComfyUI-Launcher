namespace ChuangJie.Launcher.Core;

/// <summary>Recover network operations silently until success or caller cancellation.</summary>
public sealed class NetworkCommandRunner(IProcessRunner runner,TimeSpan? retryDelay=null,string channel="git")
{
    private static readonly string[] PyPiSources=[
        "https://mirrors.aliyun.com/pypi/simple",
        "https://mirrors.ustc.edu.cn/pypi/simple","https://repo.huaweicloud.com/repository/pypi/simple",
        "https://mirrors.cloud.tencent.com/pypi/simple","https://pypi.org/simple"];
    private static readonly string[] GitPrefixes=["https://gh-proxy.com/"];
    private static readonly string[] TransientMessages=[
        "connection reset","connection was reset","recv failure","remote end hung up","early eof","unexpected eof",
        "timed out","timeout","could not resolve host","failed to resolve","name resolution","getaddrinfo failed",
        "failed to establish a new connection","connection aborted","connection broken","connection refused",
        "failed to connect","network is unreachable","network is down","remote disconnected","remotedisconnected",
        "incomplete read","incompleteread","chunkedencodingerror","protocolerror","sslerror","ssl connection",
        "tls connection","tls handshake","unexpectedly closed","http/2 stream","http2 framing","http code 408",
        "error: 429","error: 500","error: 502","error: 503","error: 504","returned error: 5",
        "curl 18","curl 28","curl 35","curl 52","curl 55","curl 56","curl 92","ssl_error_syscall","winerror 10054","too many 503","too many 502","too many 429","proxyerror","readtimeouterror","connecttimeouterror","operation too slow","less than 1 bytes/sec","less than 1 byte/sec"];

    public async Task<CommandResult> RunAsync(CommandSpec command,NetworkSettings? network=null,Action<string>? log=null,CancellationToken ct=default)
    {
        if(!IsGitNetwork(command)||!command.Arguments.Contains("clone"))return await RunCore(command,network,log,ct);
        var target=Path.GetFullPath(command.Arguments[^1],command.WorkingDirectory??Environment.CurrentDirectory);
        if(File.Exists(target)||Directory.Exists(target)&&Directory.EnumerateFileSystemEntries(target).Any())throw new IOException("克隆目标已有文件，已保留原目录。");
        var parent=Path.GetDirectoryName(target)!;Directory.CreateDirectory(parent);
        var stage=Path.Combine(parent,".chuangjie-clone-"+Guid.NewGuid().ToString("N"));
        var args=command.Arguments.ToList();args[^1]=stage;
        try
        {
            var result=await RunCore(command with{Arguments=args},network,log,ct,()=>DeleteStage(stage));
            if(result.Success)
            {
                ct.ThrowIfCancellationRequested();
                if(!Directory.Exists(stage))throw new InvalidDataException("克隆结束后未找到源码目录。");
                if(Directory.Exists(target))
                    throw new IOException("克隆完成时目标目录已被创建，已保留目标目录和临时目录。");
                Directory.Move(stage,target);
            }
            return result;
        }
        finally{DeleteStage(stage);}
    }

    private static void DeleteStage(string stage)
    {
        if(!Directory.Exists(stage))return;
        var options=new EnumerationOptions{RecurseSubdirectories=true,AttributesToSkip=FileAttributes.ReparsePoint};
        foreach(var file in Directory.EnumerateFiles(stage,"*",options))File.SetAttributes(file,FileAttributes.Normal);
        Directory.Delete(stage,true);
    }

    private async Task<CommandResult> RunCore(CommandSpec command,NetworkSettings? network,Action<string>? log,CancellationToken ct,Action? beforeRetry=null)
    {
        var original=command.Arguments.ToList();
        var pip=original.Count>=3&&original[0]=="-m"&&original[1]=="pip"&&original[2]=="install";
        var git=IsGitNetwork(command);
        if(!pip&&!git)return await runner.RunAsync(command,log,ct);
        var sources=PyPiSources.ToList();var configured=network?.PipIndexUrl;
        var index=original.IndexOf("--index-url");
        if(index>=0&&index+1<original.Count&&!PipMirrorSelector.IsPyTorchIndex(original[index+1]))configured=original[index+1];
        if(!string.IsNullOrWhiteSpace(configured)&&Uri.TryCreate(configured,UriKind.Absolute,out var preferred)&&preferred.Scheme=="https")
        {sources.RemoveAll(x=>x.TrimEnd('/').Equals(configured.TrimEnd('/'),StringComparison.OrdinalIgnoreCase));sources.Insert(0,configured);}
        else if(index<0)sources.Insert(0,"https://pypi.org/simple");
        var routed=network?.Mirrors!=null;
        MirrorRoutes.Source[] gitSources=[],wheels=[];
        if(routed && git)
        {
            var url=original.FirstOrDefault(x=>x.StartsWith("https://",StringComparison.OrdinalIgnoreCase));
            if(url==null && !original.Contains("clone"))
            {
                var remote=await runner.RunAsync(command with{Arguments=["config","--get","remote.origin.url"]},cancellationToken:ct);
                url=remote.StandardOutput.Trim();
            }
            if(url!=null && System.Text.RegularExpressions.Regex.IsMatch(url,@"\Ahttps://github\.com/[\w.-]+/[\w.-]+/?\z"))
                gitSources=await MirrorRoutes.OrderAsync(network!,channel,ct);
        }
        var torchIndex=original.FindIndex(x=>x.StartsWith("https://download.pytorch.org/whl/",StringComparison.Ordinal));
        var indexedPip=pip&&!original.Contains("--no-index");
        var torchVariant=torchIndex>0?original[torchIndex].TrimEnd('/').Split('/').Last():null;
        if(routed && indexedPip)
        {
            var pypiRoutes=MirrorRoutes.OrderAsync(network!,"pip",ct);
            if(torchVariant!=null)
            {
                var id=original.Contains("--upgrade")?"torch":"cuda";
                var torchRoutes=MirrorRoutes.OrderAsync(network!,id,ct,torchVariant);
                await Task.WhenAll(pypiRoutes,torchRoutes);
                wheels=await torchRoutes;
            }
            sources=(await pypiRoutes).Select(s=>s.Url).ToList();
        }
        var attempts=git?Math.Max(1,gitSources.Length):indexedPip?Math.Max(wheels.Length,sources.Count):1;
        var failures=0;
        while(true)
        {
            ct.ThrowIfCancellationRequested();var args=original.ToList();
            var env=command.Environment==null?new Dictionary<string,string?>():new Dictionary<string,string?>(command.Environment);
            var hasAlternate=failures+1<attempts;
            if(pip)
            {
                env["PIP_DEFAULT_TIMEOUT"]="120";env["PIP_RETRIES"]="5";env["PIP_RESUME_RETRIES"]="10";
                if(routed&&indexedPip)
                {
                    // Give the next source a chance before pip repeats every failed HTTP request.
                    env["PIP_TIMEOUT"]=env["PIP_DEFAULT_TIMEOUT"]=hasAlternate?"15":"120";
                    env["PIP_RETRIES"]=hasAlternate?"0":"5";
                    env["PIP_RESUME_RETRIES"]=hasAlternate?"1":"10";
                    var current=sources[Math.Min(failures,sources.Count-1)];
                    var mainTorch=torchIndex>=0 && torchIndex==index+1;
                    SetOption(args,mainTorch?"--extra-index-url":"--index-url",current);
                    if(wheels.Length>0)
                    {
                        var source=wheels[Math.Min(failures,wheels.Length-1)];
                        var variant=torchVariant;
                        var link=source.Url+"/"+variant+"/";
                        if(source.Key=="ali" && variant!="cpu")
                        {
                            args.RemoveRange(torchIndex-1,2);
                            if(mainTorch)args[args.IndexOf("--extra-index-url")]="--index-url";
                            SetOption(args,"--find-links",link);
                        }
                        else if(source.Key!="ali")
                        {
                            args[torchIndex]=link;
                            if(args.Contains("--find-links"))SetOption(args,"--find-links",link);
                        }
                    }
                }
                else if(failures>0&&!args.Contains("--no-index"))
                {
                    var current=sources[failures%sources.Count];
                    var main=args.IndexOf("--index-url");
                    if(main>=0&&main+1<args.Count&&PipMirrorSelector.IsPyTorchIndex(args[main+1]))
                    {
                        SetOption(args,"--extra-index-url",current);
                        // Only the exact tested CUDA channel and explicit +cu130 pins may use this flat wheel mirror.
                        var torchPins=args.Where(x=>x.StartsWith("torch==",StringComparison.Ordinal)||x.StartsWith("torchvision==",StringComparison.Ordinal)||x.StartsWith("torchaudio==",StringComparison.Ordinal)).ToArray();
                        if(torchPins.Length>0&&failures%2==1)
                        {
                            var cudaTag=args[main+1].TrimEnd('/').Split('/').Last();
                            SetOption(args,"--index-url",current);
                            if(cudaTag!="cpu")SetOption(args,"--find-links","https://mirrors.aliyun.com/pytorch-wheels/"+cudaTag+"/");
                        }
                    }
                    else if(main>=0)SetOption(args,"--index-url",current);
                }
            }
            if(git)
            {
                // Per-command config only: preserve official origin and the user's global Git settings.
                var config=new List<string>{"-c",routed&&hasAlternate?"http.lowSpeedLimit=8192":"http.lowSpeedLimit=1",
                    "-c",routed&&gitSources.Length>0&&hasAlternate?"http.lowSpeedTime=15":"http.lowSpeedTime=120"};
                string? prefix=failures==0?network?.GitMirrorPrefix:failures%3==0?null:GitPrefixes[(failures-1)%GitPrefixes.Length];
                if(routed)
                {
                    var route=gitSources.ElementAtOrDefault(failures);
                    if(route?.Key=="jihulab")
                    {
                        prefix=null;
                        config.AddRange(["-c","url."+route.Url.TrimEnd('/')+".insteadOf=https://github.com/Comfy-Org/ComfyUI"]);
                    }
                    else prefix=route==null||route.Key=="official"?null:route.Url;
                    if(prefix!=null)
                    {
                        config.AddRange(["-c","credential.helper=","-c","http.extraHeader="]);
                        env["GIT_TERMINAL_PROMPT"]="0";
                        env["GCM_INTERACTIVE"]="Never";
                    }
                }
                if(!string.IsNullOrWhiteSpace(prefix))
                {
                    if(!Uri.TryCreate(prefix,UriKind.Absolute,out var uri)||uri.Scheme!="https")throw new ArgumentException("Git 镜像地址必须为 HTTPS");
                    config.AddRange(["-c","url."+prefix.TrimEnd('/')+"/https://github.com/.insteadOf=https://github.com/"]);
                }
                args.InsertRange(0,config);
            }
            // Failed transport diagnostics and mirror addresses stay out of the product's progress/log UI.
            var result=await runner.RunAsync(command with{Arguments=args,Environment=env},line=>
            {
                if(!IsTransportFailure(line)&&!line.Contains("https://",StringComparison.OrdinalIgnoreCase)&&
                    !line.StartsWith("fatal:",StringComparison.OrdinalIgnoreCase)&&!line.StartsWith("error:",StringComparison.OrdinalIgnoreCase)&&!line.StartsWith("Looking in ",StringComparison.OrdinalIgnoreCase)&&!line.Contains("Retrying",StringComparison.OrdinalIgnoreCase))log?.Invoke(line);
            },ct);
            var detail=result.StandardError+"\n"+result.StandardOutput;
            var missing=indexedPip&&detail.Contains("No matching distribution found",StringComparison.OrdinalIgnoreCase);
            if(routed)
            {
                if(result.Success||failures+1>=attempts||(!git&&!missing&&!IsTransportFailure(detail)
                    &&!detail.Contains("403")&&!detail.Contains("404")&&!detail.Contains("Could not find a version")))return result;
                beforeRetry?.Invoke();failures++;
                continue;
            }
            if(result.Success||!IsTransportFailure(detail)&&(!missing||failures>=sources.Count-1))return result;
            beforeRetry?.Invoke();failures++;
            if(!missing||IsTransportFailure(detail))await Task.Delay(retryDelay??TimeSpan.FromSeconds(Math.Min(30,failures*2)),ct);
        }
    }

    internal static bool IsTransportFailure(string text)=>TransientMessages.Any(x=>text.Contains(x,StringComparison.OrdinalIgnoreCase));
    internal static bool IsGitNetwork(CommandSpec command)
    {
        var name=Path.GetFileNameWithoutExtension(command.FileName);
        return name.Equals("git",StringComparison.OrdinalIgnoreCase)&&command.Arguments.Any(x=>x is "clone" or "fetch" or "pull" or "ls-remote");
    }
    private static void SetOption(List<string> args,string name,string value)
    {var index=args.IndexOf(name);if(index>=0&&index+1<args.Count)args[index+1]=value;else args.AddRange([name,value]);}
}
