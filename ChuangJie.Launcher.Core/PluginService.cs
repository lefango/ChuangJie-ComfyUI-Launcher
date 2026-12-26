namespace ChuangJie.Launcher.Core;

using System.Globalization;

public sealed class PluginService(IProcessRunner runner,TimeSpan? remoteCheckTimeout=null,NetworkSettings? settings=null)
{
    public const string RequiredPluginName="ComfyUI-ChuangJie";
    public const string RequiredPluginRepository="https://github.com/lefango/ComfyUI-ChuangJie.git";
    private readonly TimeSpan remoteCheckTimeout=remoteCheckTimeout??TimeSpan.FromSeconds(8);
    private static string Base(EnvironmentProfile p)=>Path.Combine(p.ComfyPath,"custom_nodes");
    private static bool IsRequired(string name)=>name.Equals(RequiredPluginName,StringComparison.OrdinalIgnoreCase)
        ||name.Equals(RequiredPluginName+".disabled",StringComparison.OrdinalIgnoreCase);
    private static string Child(EnvironmentProfile p,string name)
    {
        if(string.IsNullOrWhiteSpace(name)||name is "." or ".."||name.IndexOfAny(Path.GetInvalidFileNameChars())>=0||name.Contains('/')||name.Contains('\\')) throw new ArgumentException("插件名称必须为 custom_nodes 的直接子目录名");
        var target=Path.Combine(Base(p),name);
        if(Directory.Exists(target)&&(new DirectoryInfo(target).Attributes&FileAttributes.ReparsePoint)!=0)throw new ArgumentException("不操作指向外部的插件目录链接");
        return target;
    }
    public async Task<IReadOnlyList<PluginInfo>> ListAsync(EnvironmentProfile p,CancellationToken ct=default)
    {
        try
        {
            if((File.GetAttributes(Base(p))&FileAttributes.Directory)==0)throw new IOException("插件路径不是目录");
        }
        catch(Exception ex)when(ex is DirectoryNotFoundException or FileNotFoundException)
        {
            // A detached drive or inaccessible environment is a failed scan, not an empty list.
            if((File.GetAttributes(p.ComfyPath)&FileAttributes.Directory)==0)throw new IOException("ComfyUI 环境路径不是目录",ex);
            return [];
        }
        var result=new List<PluginInfo>();
        foreach(var path in Directory.GetDirectories(Base(p)).Where(x=>!Path.GetFileName(x).StartsWith('.')&&!Path.GetFileName(x).StartsWith("__")))
        {
            ct.ThrowIfCancellationRequested();var git=IsGit(path);var remote="";var updated=git?"未知":"—";
            if(git)
            {
                var r=await runner.RunAsync(new(p.GitPath,["config","--get","remote.origin.url"],path),cancellationToken:ct);remote=r.StandardOutput.Trim();
                var updateRef=await ResolveUpdateRefAsync(p,path,IsRequired(Path.GetFileName(path)),ct);
                if(updateRef!=null)
                {
                    var date=await runner.RunAsync(new(p.GitPath,["log","-1","--format=%cI",updateRef],path),cancellationToken:ct);
                    if(date.Success&&DateTimeOffset.TryParse(date.StandardOutput.Trim(),CultureInfo.InvariantCulture,DateTimeStyles.AssumeUniversal,out var parsed))
                        updated=parsed.ToLocalTime().ToString("yyyy-MM-dd HH:mm",CultureInfo.InvariantCulture);
                }
            }
            result.Add(new(Path.GetFileName(path),path,!path.EndsWith(".disabled",StringComparison.OrdinalIgnoreCase),git,remote){UpdatedAt=updated});
        }
        return result.OrderBy(x=>x.Name,StringComparer.OrdinalIgnoreCase).ToArray();
    }
    public async Task<IReadOnlyList<GitReference>> VersionsAsync(EnvironmentProfile p,string name,bool fetch=true,Action<string>? log=null,CancellationToken ct=default)
    {
        var path=Child(p,name);RequireGit(path);var git=new GitService(runner,settings,"plugins");var plugin=p with{ComfyPath=path};
        if(fetch)await git.FetchAsync(plugin,log,ct);
        return await git.ReferencesAsync(plugin,ct);
    }
    public async Task SwitchVersionAsync(EnvironmentProfile p,string name,string revision,Action<string>? log=null,CancellationToken ct=default)
    {var path=Child(p,name);RequireGit(path);await new GitService(runner,settings,"plugins").CheckoutAsync(p with{ComfyPath=path},revision,log,ct);}
    public async Task InstallAsync(EnvironmentProfile p,string repository,NetworkSettings network,Action<string>? log=null,CancellationToken ct=default)
    {
        GitService.ValidateRepository(repository);
        var name=Path.GetFileName((Uri.TryCreate(repository,UriKind.Absolute,out var uri)&&uri.Scheme!="file"?uri.AbsolutePath:repository).TrimEnd('/','\\'));
        if(name.EndsWith(".git",StringComparison.OrdinalIgnoreCase))name=name[..^4];
        var target=Child(p,name);if(Directory.Exists(target)||Directory.Exists(target+".disabled"))throw new IOException("该插件已存在");Directory.CreateDirectory(Base(p));
        (await new NetworkCommandRunner(runner,channel:"plugins").RunAsync(new(p.GitPath,["clone","--progress","--",repository,target],Base(p),NetworkEnvironment.Build(network)),network,log,ct)).EnsureSuccess();
        log?.Invoke("插件代码已安装。若有 requirements.txt，请在环境维护中安装其依赖后重启 ComfyUI。");
    }
    public Task SetEnabledAsync(EnvironmentProfile p,string name,bool enabled,CancellationToken ct=default)
    {
        if(IsRequired(name)&&!enabled)throw new InvalidOperationException("创界插件是启动器的必需组件，不能停用。");
        ct.ThrowIfCancellationRequested();var source=Child(p,name);if(!Directory.Exists(source))throw new DirectoryNotFoundException(source);
        var disabled=name.EndsWith(".disabled",StringComparison.OrdinalIgnoreCase);if(enabled==!disabled)return Task.CompletedTask;
        var target=enabled?source[..^9]:source+".disabled";if(Directory.Exists(target))throw new IOException("目标插件目录已存在，未覆盖");Directory.Move(source,target);return Task.CompletedTask;
    }
    public async Task EnsureRequiredPluginAsync(EnvironmentProfile p,NetworkSettings network,Action<string>? log=null,CancellationToken ct=default,string repository=RequiredPluginRepository)
    {
        var active=Child(p,RequiredPluginName);var disabled=Child(p,RequiredPluginName+".disabled");
        var installed=Directory.Exists(active)?active:Directory.Exists(disabled)?disabled:null;
        if(installed==null)
        {
            log?.Invoke("正在安装启动器必需的创界插件。");
            await InstallAsync(p,repository,network,log,ct);
            installed=active;
        }
        else if(installed==disabled)
        {
            log?.Invoke("正在启用启动器必需的创界插件。");
            Directory.Move(disabled,active);
            installed=active;
        }
        RequireGit(installed);
        var remote=await runner.RunAsync(new(p.GitPath,["config","--get","remote.origin.url"],installed),cancellationToken:ct);
        remote.EnsureSuccess();
        if(!SameRepository(remote.StandardOutput.Trim(),repository))
            throw new InvalidOperationException("ComfyUI-ChuangJie 目录已存在，但来源不是创界官方仓库；已保留原文件并停止自动更新。");
        log?.Invoke("正在检查创界插件最新版。");
        await new GitService(runner,settings,"plugins").UpdateDefaultAsync(p with{ComfyPath=installed},log,ct);
    }
    public async Task UpdateAsync(EnvironmentProfile p,string name,Action<string>? log=null,CancellationToken ct=default)
    {
        var path=Child(p,name);RequireGit(path);var plugin=p with{ComfyPath=path};var git=new GitService(runner,settings,"plugins");
        var state=await git.StatusAsync(plugin,ct);if(state.IsDirty)throw new InvalidOperationException("仓库有未提交修改，已停止版本操作；请先保存你的修改。");
        await git.FetchAsync(plugin,log,ct);
        if(state.Branch!="HEAD")
        {
            var target="origin/"+state.Branch;
            var exists=await runner.RunAsync(new(p.GitPath,["rev-parse","--verify",target+"^{commit}"],path),cancellationToken:ct);
            if(exists.Success){await git.FastForwardAsync(plugin,target,log,ct);return;}
            await git.UpdateAsync(plugin,log,ct);return;
        }
        var head=await runner.RunAsync(new(p.GitPath,["symbolic-ref","--quiet","--short","refs/remotes/origin/HEAD"],path),cancellationToken:ct);
        var revision=head.Success?head.StandardOutput.Trim():"";
        if(string.IsNullOrWhiteSpace(revision))
        {
            var refs=await git.ReferencesAsync(plugin,ct);
            var remoteBranches=refs.Where(x=>x.IsRemote&&x.Name.StartsWith("origin/",StringComparison.Ordinal)&&!x.Name.EndsWith("/HEAD",StringComparison.Ordinal)).ToArray();
            revision=remoteBranches.FirstOrDefault(x=>x.Name=="origin/main")?.Name
                ??remoteBranches.FirstOrDefault(x=>x.Name=="origin/master")?.Name
                ??remoteBranches.FirstOrDefault()?.Name??"";
        }
        if(string.IsNullOrWhiteSpace(revision))throw new InvalidOperationException("未找到 origin 的默认分支，无法更新此插件。");
        await git.CheckoutAsync(plugin,revision,log,ct);
    }
    public async Task<int> UpdateAllAsync(EnvironmentProfile p,Action<string>? log=null,CancellationToken ct=default)
    {
        var plugins=await ListAsync(p,ct);var updated=0;
        foreach(var plugin in plugins.Where(x=>x.IsGit))
        {
            ct.ThrowIfCancellationRequested();
            try{log?.Invoke($"正在更新插件：{plugin.DisplayName}");await UpdateAsync(p,plugin.Name,log,ct);updated++;}
            catch(OperationCanceledException){throw;}
            catch(Exception ex){log?.Invoke($"插件 {plugin.DisplayName} 更新失败：{ex.Message}");}
        }
        return updated;
    }
    public async Task<IReadOnlyList<PluginInfo>> RefreshListAsync(EnvironmentProfile p,NetworkSettings network,CancellationToken ct=default)
    {
        var plugins=await ListAsync(p,ct);
        await Parallel.ForEachAsync(plugins.Where(x=>x.IsGit&&!string.IsNullOrWhiteSpace(x.Remote)),
            new ParallelOptions{MaxDegreeOfParallelism=4,CancellationToken=ct},
            async (plugin,token)=>{await TryFetchAsync(p,plugin,network,token);});
        return await ListAsync(p,ct);
    }
    private async Task<bool> TryFetchAsync(EnvironmentProfile p,PluginInfo plugin,NetworkSettings network,CancellationToken ct)
    {
        using var remoteCheck=CancellationTokenSource.CreateLinkedTokenSource(ct);
        remoteCheck.CancelAfter(remoteCheckTimeout);
        try
        {
            var path=Child(p,plugin.Name);
            var environment=NetworkEnvironment.Build(network);
            environment["GIT_TERMINAL_PROMPT"]="0";
            environment["GCM_INTERACTIVE"]="Never";
            var args=new List<string>();
            if(network.Mirrors==null&&Uri.TryCreate(network.GitMirrorPrefix,UriKind.Absolute,out var mirror)&&mirror.Scheme=="https")
                args.AddRange(["-c","url."+network.GitMirrorPrefix.TrimEnd('/')+"/https://github.com/.insteadOf=https://github.com/"]);
            args.AddRange(["fetch","--quiet","--prune","--no-tags","origin"]);
            if(network.Mirrors!=null)
                return (await new NetworkCommandRunner(runner,channel:"plugins").RunAsync(new(p.GitPath,args,path,environment),network,ct:remoteCheck.Token)).Success;
            return (await runner.RunAsync(new(p.GitPath,args,path,environment),cancellationToken:remoteCheck.Token)).Success;
        }
        catch(OperationCanceledException) when(!ct.IsCancellationRequested){return false;}
        catch(Exception ex) when(ex is IOException or UnauthorizedAccessException or ArgumentException or System.ComponentModel.Win32Exception){return false;}
    }
    public async Task<IReadOnlyList<PluginUpdateCandidate>> CheckForUpdatesAsync(EnvironmentProfile p,NetworkSettings network,Action<string>? log=null,CancellationToken ct=default)
    {
        var plugins=await ListAsync(p,ct);
        var updates=new System.Collections.Concurrent.ConcurrentBag<PluginUpdateCandidate>();
        await Parallel.ForEachAsync(plugins.Where(x=>x.IsGit&&!IsRequired(x.Name)&&!string.IsNullOrWhiteSpace(x.Remote)),
            new ParallelOptions{MaxDegreeOfParallelism=4,CancellationToken=ct},async (plugin,token)=>
        {
            try
            {
                Child(p,plugin.Name);
                var pluginProfile=p with{ComfyPath=plugin.Path};var git=new GitService(runner,settings,"plugins");
                var state=await git.StatusAsync(pluginProfile,token);
                if(!await TryFetchAsync(p,plugin,network,token)||state.IsDirty)return;
                var target=await ResolveUpdateRefAsync(p,plugin.Path,false,token);
                if(target==null)return;
                var result=await runner.RunAsync(new(p.GitPath,["rev-parse","--verify",target+"^{commit}"],plugin.Path),cancellationToken:token);
                var commit=result.StandardOutput.Trim();
                if(!result.Success||commit.Equals(state.Head,StringComparison.OrdinalIgnoreCase))return;
                var ancestor=await runner.RunAsync(new(p.GitPath,["merge-base","--is-ancestor",state.Head,commit],plugin.Path),cancellationToken:token);
                if(ancestor.Success)updates.Add(new(plugin.Name,state.Head,state.Branch,commit));
            }
            catch(Exception ex) when(ex is not OperationCanceledException)
            {
                log?.Invoke($"插件 {plugin.DisplayName} 更新检查失败，已保留当前版本：{ex.Message}");
            }
        });
        return updates.OrderBy(x=>x.Name,StringComparer.OrdinalIgnoreCase).ToArray();
    }
    public async Task<int> ApplyUpdatesAsync(EnvironmentProfile p,IReadOnlyList<PluginUpdateCandidate> updates,Action<string>? log=null,CancellationToken ct=default)
    {
        var updated=0;
        foreach(var candidate in updates)
        {
            ct.ThrowIfCancellationRequested();
            try
            {
                if(IsRequired(candidate.Name))continue;
                var path=Child(p,candidate.Name);RequireGit(path);
                var plugin=p with{ComfyPath=path};var git=new GitService(runner,settings,"plugins");
                var state=await git.StatusAsync(plugin,ct);
                if(state.IsDirty||state.Head!=candidate.Head||state.Branch!=candidate.Branch)continue;
                log?.Invoke($"正在更新插件：{candidate.Name}");
                if(state.Branch!="HEAD")await git.FastForwardAsync(plugin,candidate.TargetCommit,log,ct);
                else await git.CheckoutAsync(plugin,candidate.TargetCommit,log,ct);
                updated++;
            }
            catch(OperationCanceledException){throw;}
            catch(Exception ex){log?.Invoke($"插件 {candidate.Name} 更新失败：{ex.Message}");}
        }
        return updated;
    }
    public Task UninstallAsync(EnvironmentProfile p,string name,CancellationToken ct=default)
    {
        if(IsRequired(name))throw new InvalidOperationException("创界插件是启动器的必需组件，不能卸载或停用。");
        ct.ThrowIfCancellationRequested();var path=Child(p,name);
        if(!Directory.Exists(path))throw new DirectoryNotFoundException(path);
        DeletePluginDirectory(path,ct);return Task.CompletedTask;
    }
    private static bool IsGit(string path)=>Directory.Exists(Path.Combine(path,".git"))||File.Exists(Path.Combine(path,".git"));
    private async Task<string?> ResolveUpdateRefAsync(EnvironmentProfile p,string path,bool required,CancellationToken ct)
    {
        var branch=await runner.RunAsync(new(p.GitPath,["rev-parse","--abbrev-ref","HEAD"],path),cancellationToken:ct);
        var branchName=branch.Success?branch.StandardOutput.Trim():"";
        if(!required&&!string.IsNullOrWhiteSpace(branchName)&&branchName!="HEAD")
        {
            var sameBranch="refs/remotes/origin/"+branchName;
            if(await RefExistsAsync(p,path,sameBranch,ct))return sameBranch;
            var upstream=await runner.RunAsync(new(p.GitPath,["rev-parse","--abbrev-ref","--symbolic-full-name","@{upstream}"],path),cancellationToken:ct);
            var upstreamRef=upstream.Success?upstream.StandardOutput.Trim():"";
            return upstreamRef.StartsWith("origin/",StringComparison.Ordinal)&&await RefExistsAsync(p,path,"refs/remotes/"+upstreamRef,ct)
                ? "refs/remotes/"+upstreamRef : null;
        }
        var defaultBranch=await runner.RunAsync(new(p.GitPath,["symbolic-ref","--quiet","refs/remotes/origin/HEAD"],path),cancellationToken:ct);
        var defaultRef=defaultBranch.Success?defaultBranch.StandardOutput.Trim():"";
        if(defaultRef.StartsWith("refs/remotes/origin/",StringComparison.Ordinal)&&await RefExistsAsync(p,path,defaultRef,ct))
            return defaultRef;
        foreach(var candidate in new[]{"refs/remotes/origin/main","refs/remotes/origin/master"})
            if(await RefExistsAsync(p,path,candidate,ct))return candidate;
        if(required)return null;
        var refs=await runner.RunAsync(new(p.GitPath,["for-each-ref","--format=%(refname)","refs/remotes/origin"],path),cancellationToken:ct);
        if(!refs.Success)return null;
        return refs.StandardOutput.Split('\n',StringSplitOptions.RemoveEmptyEntries)
            .Select(x=>x.Trim()).FirstOrDefault(x=>x.StartsWith("refs/remotes/origin/",StringComparison.Ordinal)&&!x.EndsWith("/HEAD",StringComparison.Ordinal));
    }
    private async Task<bool> RefExistsAsync(EnvironmentProfile p,string path,string reference,CancellationToken ct)
    {
        var result=await runner.RunAsync(new(p.GitPath,["rev-parse","--verify",reference+"^{commit}"],path),cancellationToken:ct);
        return result.Success;
    }
    private static bool SameRepository(string actual,string expected)
    {
        static string Normalize(string value)
        {
            value=value.Trim().TrimEnd('/');
            if(value.StartsWith("git@github.com:",StringComparison.OrdinalIgnoreCase))value="https://github.com/"+value[15..];
            if(value.EndsWith(".git",StringComparison.OrdinalIgnoreCase))value=value[..^4];
            return value.TrimEnd('/');
        }
        return Normalize(actual).Equals(Normalize(expected),StringComparison.OrdinalIgnoreCase);
    }
    private static void RequireGit(string path)
    {if(!Directory.Exists(path))throw new DirectoryNotFoundException(path);if(!IsGit(path))throw new InvalidOperationException("该插件不是 Git 仓库，无法切换版本或更新。");}
    private static void DeletePluginDirectory(string path,CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        foreach(var entry in Directory.EnumerateFileSystemEntries(path))
        {
            ct.ThrowIfCancellationRequested();var attributes=File.GetAttributes(entry);
            if((attributes&FileAttributes.ReparsePoint)!=0)
            {
                if((attributes&FileAttributes.Directory)!=0)Directory.Delete(entry,false);
                else{File.SetAttributes(entry,FileAttributes.Normal);File.Delete(entry);}
            }
            else if((attributes&FileAttributes.Directory)!=0)DeletePluginDirectory(entry,ct);
            else{File.SetAttributes(entry,FileAttributes.Normal);File.Delete(entry);}
        }
        File.SetAttributes(path,FileAttributes.Normal);Directory.Delete(path,false);
    }
}
