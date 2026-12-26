namespace ChuangJie.Launcher.Core;

public sealed class ComponentProfileCommitter(ConfigStore store)
{
    public async Task CommitAsync(AppSettings settings,EnvironmentProfile original,EnvironmentProfile prepared,CancellationToken ct=default)
    {
        var current=settings.Profiles.SingleOrDefault(p=>p.Id==original.Id);
        if(current==null||settings.ActiveProfileId!=original.Id||current.PythonPath!=original.PythonPath||current.GitPath!=original.GitPath||current.ComfyPath!=original.ComfyPath)
            throw new InvalidOperationException("当前环境已改变，已保留准备好的新环境，未切换配置。");
        if(prepared.Id!=original.Id||prepared.ComfyPath!=original.ComfyPath||prepared.RootPath!=original.RootPath)
            throw new InvalidOperationException("环境组件操作不能改变环境身份或 ComfyUI 目录。");
        var previous=new Dictionary<string,EnvironmentProfile>(settings.PreviousComponents??[]){[original.Id]=original with{}};
        var profiles=settings.Profiles.Select(p=>p.Id==original.Id?prepared:p).ToList();
        var staged=settings with{Profiles=profiles,PreviousComponents=previous};
        // Persist first. Cancellation or a failed write cannot expose an uncommitted path to launch/UI.
        await store.SaveAsync(staged,ct);
        settings.Profiles=profiles;settings.PreviousComponents=previous;
    }
}
