namespace ChuangJie.Launcher.Core;

public sealed class GitService(IProcessRunner runner,NetworkSettings? network=null,string channel="git")
{
    private async Task<string> Run(EnvironmentProfile p,IReadOnlyList<string> args,Action<string>? log=null,CancellationToken ct=default)
    { var r=await new NetworkCommandRunner(runner,channel:channel).RunAsync(new(p.GitPath,args,p.ComfyPath,network==null?null:NetworkEnvironment.Build(network)),network,log,ct); r.EnsureSuccess(); return r.StandardOutput.Trim(); }
    public async Task<GitState> StatusAsync(EnvironmentProfile p,CancellationToken ct=default)
    {
        var branch=await Run(p,["rev-parse","--abbrev-ref","HEAD"],ct:ct);
        var head=await Run(p,["rev-parse","HEAD"],ct:ct);
        var changes=(await Run(p,["status","--porcelain=v1","--untracked-files=normal"],ct:ct)).Split('\n',StringSplitOptions.RemoveEmptyEntries);
        var remote=await runner.RunAsync(new(p.GitPath,["config","--get","remote.origin.url"],p.ComfyPath),cancellationToken:ct);
        return new(branch,head,changes.Length>0,remote.StandardOutput.Trim(),changes);
    }
    public async Task<IReadOnlyList<GitRevision>> HistoryAsync(EnvironmentProfile p,int count=50,CancellationToken ct=default)
    {
        if(count is <1 or >1000) throw new ArgumentOutOfRangeException(nameof(count));
        var text=await Run(p,["log",$"-{count}","--date=short","--pretty=format:%H%x1f%s%x1f%ad%x1f%D%x1e"],ct:ct);
        return text.Split('\x1e',StringSplitOptions.RemoveEmptyEntries).Select(x=>x.Trim().Split('\x1f')).Where(x=>x.Length==4).Select(x=>new GitRevision(x[0],x[1],x[2],x[3])).ToArray();
    }
    public async Task<IReadOnlyList<GitReference>> ReferencesAsync(EnvironmentProfile p,CancellationToken ct=default)
    {
        // Commit and annotated tag subjects may contain tabs. Git emits a NUL for %00.
        const string format="%(refname:short)%00%(objectname)%00%(*objectname)%00%(subject)%00%(*subject)%00%(committerdate:iso8601-strict)%00%(*committerdate:iso8601-strict)%00%(refname)";
        const string tagPrefix="refs/tags/";
        var state=await StatusAsync(p,ct);
        var tags=await Run(p,["for-each-ref","--sort=-version:refname","--format="+format,"refs/tags"],ct:ct);
        var branches=await Run(p,["for-each-ref","--sort=refname","--format="+format,"refs/heads","refs/remotes"],ct:ct);
        var all=new List<GitReference>();
        foreach(var entry in (tags+"\n"+branches).Split('\n',StringSplitOptions.RemoveEmptyEntries))
        {
            var fields=entry.TrimEnd('\r').Split('\0');
            if(fields.Length!=8)continue;
            var fullRef=fields[7];
            var isTag=fullRef.StartsWith(tagPrefix,StringComparison.Ordinal);
            // The kernel resolves refs/tags/<name> explicitly. Other callers need Git's disambiguated short name.
            var name=channel=="kernel" && isTag ? fullRef[tagPrefix.Length..] : fields[0];
            if(name.EndsWith("/HEAD",StringComparison.Ordinal))continue;
            var commit=string.IsNullOrWhiteSpace(fields[2])?fields[1]:fields[2];
            if(commit.Length==0)continue;
            var subject=string.IsNullOrWhiteSpace(fields[4])?fields[3]:fields[4];
            var date=string.IsNullOrWhiteSpace(fields[6])?fields[5]:fields[6];
            var kind=isTag?"稳定版":"开发版";
            var current=kind=="稳定版"?commit.Equals(state.Head,StringComparison.OrdinalIgnoreCase):name.Equals(state.Branch,StringComparison.Ordinal);
            all.Add(new GitReference(name,commit,subject,date,kind,current){IsRemote=fullRef.StartsWith("refs/remotes/",StringComparison.Ordinal)});
        }
        return all;
    }
    public async Task<IReadOnlyList<string>> BranchesAsync(EnvironmentProfile p,CancellationToken ct=default)
        => (await Run(p,["for-each-ref","--format=%(refname:short)","refs/heads","refs/remotes","refs/tags"],ct:ct)).Split('\n',StringSplitOptions.RemoveEmptyEntries);
    public async Task FetchAsync(EnvironmentProfile p,Action<string>? log=null,CancellationToken ct=default)
        => await Run(p,["fetch","--progress","--prune","--tags","origin"],log,ct);
    public async Task UpdateAsync(EnvironmentProfile p,Action<string>? log=null,CancellationToken ct=default)
    { await RequireClean(p,ct); await Run(p,["pull","--ff-only"],log,ct); }
    public async Task UpdateDefaultAsync(EnvironmentProfile p,Action<string>? log=null,CancellationToken ct=default)
    {
        await RequireClean(p,ct);await FetchAsync(p,log,ct);
        var head=await runner.RunAsync(new(p.GitPath,["symbolic-ref","--quiet","--short","refs/remotes/origin/HEAD"],p.ComfyPath),cancellationToken:ct);
        var target=head.Success?head.StandardOutput.Trim():"";
        if(string.IsNullOrWhiteSpace(target))
        {
            foreach(var candidate in new[]{"origin/main","origin/master"})
            {
                var exists=await runner.RunAsync(new(p.GitPath,["rev-parse","--verify",candidate+"^{commit}"],p.ComfyPath),cancellationToken:ct);
                if(exists.Success){target=candidate;break;}
            }
        }
        if(string.IsNullOrWhiteSpace(target))throw new InvalidOperationException("未找到 origin 的默认分支，无法自动更新。");
        var valid=await runner.RunAsync(new(p.GitPath,["rev-parse","--verify",target+"^{commit}"],p.ComfyPath),cancellationToken:ct);
        if(!valid.Success)throw new InvalidOperationException("origin 默认分支无效，已保留当前版本。");
        var state=await StatusAsync(p,ct);
        if(state.Branch.Equals(target[(target.IndexOf('/')+1)..],StringComparison.Ordinal))
            await FastForwardAsync(p,target,log,ct);
        else
            await CheckoutAsync(p,target,log,ct);
    }
    public async Task FastForwardAsync(EnvironmentProfile p,string revision,Action<string>? log=null,CancellationToken ct=default)
    {
        if(string.IsNullOrWhiteSpace(revision)||revision.StartsWith('-')||revision.Any(char.IsControl))throw new ArgumentException("无效版本名称");
        await RequireClean(p,ct);await Run(p,["rev-parse","--verify",revision+"^{commit}"],ct:ct);await Run(p,["merge","--ff-only",revision],log,ct);
    }
    public async Task CheckoutAsync(EnvironmentProfile p,string revision,Action<string>? log=null,CancellationToken ct=default)
    {
        if(string.IsNullOrWhiteSpace(revision)||revision.StartsWith('-')||revision.Any(char.IsControl)) throw new ArgumentException("无效版本名称");
        await RequireClean(p,ct); await Run(p,["rev-parse","--verify",revision+"^{commit}"],ct:ct); await Run(p,["checkout",revision],log,ct);
    }
    public async Task SwitchBranchAsync(EnvironmentProfile p,string branchOrRemote,Action<string>? log=null,CancellationToken ct=default)
    {
        if(string.IsNullOrWhiteSpace(branchOrRemote)||branchOrRemote.StartsWith('-')||branchOrRemote.Any(char.IsControl))throw new ArgumentException("无效分支名称");
        await RequireClean(p,ct);
        var local=(await Run(p,["for-each-ref","--format=%(refname:short)","refs/heads"],ct:ct)).Split('\n',StringSplitOptions.RemoveEmptyEntries).Select(x=>x.Trim()).ToArray();
        if(local.Contains(branchOrRemote,StringComparer.Ordinal))
        {await Run(p,["switch",branchOrRemote],log,ct);return;}
        var remote=(await Run(p,["for-each-ref","--format=%(refname:short)","refs/remotes"],ct:ct)).Split('\n',StringSplitOptions.RemoveEmptyEntries).Select(x=>x.Trim()).ToArray();
        if(!remote.Contains(branchOrRemote,StringComparer.Ordinal)||branchOrRemote.EndsWith("/HEAD",StringComparison.Ordinal))throw new ArgumentException("分支不存在或已过期");
        var separator=branchOrRemote.IndexOf('/');if(separator<=0||separator==branchOrRemote.Length-1)throw new ArgumentException("远程分支名称无效");
        var localName=branchOrRemote[(separator+1)..];
        if((await runner.RunAsync(new(p.GitPath,["check-ref-format","--branch",localName],p.ComfyPath),cancellationToken:ct)).ExitCode!=0)throw new ArgumentException("远程分支名称无效");
        if(local.Contains(localName,StringComparer.Ordinal)){await Run(p,["switch",localName],log,ct);return;}
        await Run(p,["switch","--track","--create",localName,branchOrRemote],log,ct);
    }
    private async Task RequireClean(EnvironmentProfile p,CancellationToken ct)
    { if((await StatusAsync(p,ct)).IsDirty) throw new InvalidOperationException("仓库有未提交修改，已停止版本操作；请先保存你的修改。"); }
    public static void ValidateRepository(string repository)
    {
        if(string.IsNullOrWhiteSpace(repository)||repository.StartsWith('-')||repository.Any(char.IsControl)) throw new ArgumentException("仓库地址无效");
        if(Path.IsPathRooted(repository)&&Directory.Exists(repository))return;
        if(!Uri.TryCreate(repository,UriKind.Absolute,out var u)||u.Scheme is not ("https" or "ssh")||string.IsNullOrWhiteSpace(u.Host)) throw new ArgumentException("请填写 HTTPS / SSH 仓库地址或现有本地仓库路径");
    }
}
