using System.Collections.Concurrent;

namespace ChuangJie.Launcher.Core;

public sealed class KernelSwitcher(IProcessRunner runner,NetworkSettings? network=null)
{
    private static readonly ConcurrentDictionary<string,string> AuditedRequirements=new(StringComparer.OrdinalIgnoreCase);

    public async Task SwitchAsync(EnvironmentProfile source, GitReference selected,
        Func<IReadOnlyList<string>, Task> prepare, Action<string> log, CancellationToken ct)
    {
        var git = new GitService(runner,network,"kernel");
        var before = await git.StatusAsync(source, ct);
        var tag = await runner.RunAsync(new(source.GitPath,
            ["rev-parse", "--verify", "refs/tags/" + selected.Name + "^{commit}"], source.ComfyPath),
            cancellationToken: ct);
        if (!tag.Success || tag.StandardOutput.Trim() != selected.CommitHash)
            throw new InvalidDataException("正式版标签与缓存不一致，请刷新后重试。");
        if (before.Head == selected.CommitHash) return;

        string? recoveryStash = null;
        try
        {
            if (HasTrackedChanges(before))
            {
                recoveryStash = await StashTrackedChangesAsync(source, "before kernel switch", log, ct);
                var stashed = await git.StatusAsync(source, ct);
                if (stashed.Head != before.Head || stashed.Branch != before.Branch)
                    throw new InvalidOperationException("内核版本在准备本地恢复点时发生变化，已停止切换。");
                if (HasTrackedChanges(stashed))
                    throw new InvalidOperationException("无法安全保存内核目录中的已跟踪修改，已停止切换。");
                if (recoveryStash is null)
                    throw new InvalidOperationException("没有为内核目录修改创建 Git 恢复点，已停止切换。");

                await PreflightStashAsync(source, selected, recoveryStash, log, ct);
            }

            // Untracked files remain in place. Git checkout safely refuses only when a
            // destination file would overwrite one; it never packages or removes them.
            await CheckoutAsync(source, selected.CommitHash, log, ct);
            if (recoveryStash is not null)
            {
                await ApplyStashAsync(source, recoveryStash, log, ct);
                log($"已恢复内核目录的本地修改；Git 恢复点 {ShortHash(recoveryStash)} 保留。");
            }

            log("正在检查新版本依赖");
            var audit=new DependencyAuditService(runner);
            var stamp=DependencyAuditService.CreateStamp(source);
            var auditKey=Path.GetFullPath(source.PythonPath)+"\n"+Path.GetFullPath(source.ComfyPath);
            if(AuditedRequirements.TryGetValue(auditKey,out var audited)&&audited==stamp)
            {
                log("当前 Python 环境已验证该依赖清单，跳过重复检查");
            }
            else
            {
                var missing=await audit.FindMissingAsync(source,ct);
                ct.ThrowIfCancellationRequested();
                // Repair activates a separate Python. Only cache a clean audit of the source itself.
                if(missing.Count==0)AuditedRequirements[auditKey]=stamp;
                else await prepare(missing);
            }
        }
        catch (Exception cause)
        {
            try
            {
                await RestoreAsync(source, before, selected, recoveryStash, log);
            }
            catch (Exception rollback)
            {
                var checkpoint = recoveryStash is null ? "" : $"本地修改的 Git 恢复点为 {ShortHash(recoveryStash)}。";
                throw new InvalidOperationException($"切换失败，自动恢复未完成。{checkpoint}请核对原提交 {before.Head}。{rollback.Message}", cause);
            }
            throw;
        }
    }

    private async Task<string?> StashTrackedChangesAsync(EnvironmentProfile source, string purpose,
        Action<string> log, CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        var marker = Guid.NewGuid().ToString("N");
        var result = await runner.RunAsync(new(source.GitPath,
            ["stash", "push", "--message", $"ChuangJie kernel {purpose} {marker}"], source.ComfyPath),
            log, CancellationToken.None);
        result.EnsureSuccess();

        var list = await runner.RunAsync(new(source.GitPath,
            ["stash", "list", "--format=%H%x09%s"], source.ComfyPath), cancellationToken: CancellationToken.None);
        list.EnsureSuccess();
        var stash = list.StandardOutput.Split('\n', StringSplitOptions.RemoveEmptyEntries)
            .Select(line => line.TrimEnd('\r').Split('\t', 2))
            .FirstOrDefault(fields => fields.Length == 2 && fields[1].Contains(marker, StringComparison.Ordinal));
        if (stash is null) return null;
        log($"已在 Git 中保存内核目录本地修改（恢复点 {ShortHash(stash[0])}）。");
        return stash[0];
    }

    private async Task PreflightStashAsync(EnvironmentProfile source, GitReference selected,
        string stash, Action<string> log, CancellationToken ct)
    {
        var tempRoot = Path.GetFullPath(Path.GetTempPath());
        var separator = Path.DirectorySeparatorChar;
        var tempPath = Path.GetFullPath(Path.Combine(tempRoot, "chuangjie-kernel-" + Guid.NewGuid().ToString("N")));
        var prefix = Path.TrimEndingDirectorySeparator(tempRoot) + separator;
        if (!tempPath.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) || Directory.Exists(tempPath) || File.Exists(tempPath))
            throw new InvalidOperationException("无法创建隔离的内核修改预检目录。");

        var added = false;
        try
        {
            var add = await runner.RunAsync(new(source.GitPath,
                ["worktree", "add", "--quiet", "--detach", tempPath, selected.CommitHash], source.ComfyPath),
                log, ct);
            add.EnsureSuccess();
            added = true;

            var apply = await runner.RunAsync(new(source.GitPath,
                ["stash", "apply", "--index", stash], tempPath), log, ct);
            if (!apply.Success)
            {
                var details = string.Join(Environment.NewLine,
                    new[] { apply.StandardError.Trim(), apply.StandardOutput.Trim() }.Where(value => value.Length > 0));
                throw new InvalidOperationException(
                    $"目标内核与本地修改存在冲突，原内核未切换。原修改已恢复到当前目录，Git 恢复点 {ShortHash(stash)} 也已保留。{details}");
            }
            log("已在隔离工作区验证本地修改可应用到目标内核。");
        }
        finally
        {
            if (added)
            {
                var remove = await runner.RunAsync(new(source.GitPath,
                    ["worktree", "remove", "--force", tempPath], source.ComfyPath),
                    cancellationToken: CancellationToken.None);
                remove.EnsureSuccess();
                if (Directory.Exists(tempPath))
                    throw new IOException($"隔离预检工作区未能清理：{tempPath}");
            }
        }
    }

    private async Task RestoreAsync(EnvironmentProfile source, GitState before, GitReference selected,
        string? recoveryStash, Action<string> log)
    {
        var git = new GitService(runner);
        var now = await git.StatusAsync(source, CancellationToken.None);
        if (now.Head != before.Head)
        {
            if (now.Head != selected.CommitHash)
                throw new InvalidOperationException("检测到外部版本变更；为保护当前内核，未执行自动回退。");

            if (HasTrackedChanges(now))
            {
                var rollbackStash = await StashTrackedChangesAsync(source, "rollback checkpoint", log, CancellationToken.None);
                var clean = await git.StatusAsync(source, CancellationToken.None);
                if (rollbackStash is null || HasTrackedChanges(clean))
                    throw new InvalidOperationException("回退前无法安全保存当前本地修改。");
                log($"回退保护点 {ShortHash(rollbackStash)} 保留。");
            }

            var restoreRevision = before.Branch == "HEAD" ? before.Head : before.Branch;
            await CheckoutAsync(source, restoreRevision, log, CancellationToken.None);
            var restored = await git.StatusAsync(source, CancellationToken.None);
            if (restored.Head != before.Head) throw new InvalidOperationException("回退后提交不匹配。");
            log("已恢复原内核版本。");
        }

        if (recoveryStash is not null)
        {
            var restored = await git.StatusAsync(source, CancellationToken.None);
            if (HasTrackedChanges(restored))
                throw new InvalidOperationException("原内核已恢复，但检测到新的目录修改；未覆盖这些修改，原 Git 恢复点仍保留。");
            await ApplyStashAsync(source, recoveryStash, log, CancellationToken.None);
            log("已恢复切换前的内核目录修改。");
        }
    }

    private async Task CheckoutAsync(EnvironmentProfile source, string revision, Action<string> log, CancellationToken ct)
    {
        var result = await runner.RunAsync(new(source.GitPath, ["checkout", revision], source.ComfyPath), log, ct);
        result.EnsureSuccess();
    }

    private async Task ApplyStashAsync(EnvironmentProfile source, string stash, Action<string> log, CancellationToken ct)
    {
        var result = await runner.RunAsync(new(source.GitPath, ["stash", "apply", "--index", stash], source.ComfyPath), log, ct);
        result.EnsureSuccess();
    }

    private static bool HasTrackedChanges(GitState state)
        => state.Changes.Any(change => !change.StartsWith("??", StringComparison.Ordinal));

    private static string ShortHash(string value) => value.Length <= 7 ? value : value[..7];
}
