namespace ChuangJie.Launcher.Core;

public interface ILauncherModule { string Id { get; } void Register(ModuleRegistry registry); }
public sealed record ModulePage(string Id,string Title,string Description);
public sealed record ModuleContext(EnvironmentProfile? Profile,string DataDirectory,Action<string> Log)
{
    public IReadOnlyDictionary<string,object> Services { get; init; } = new Dictionary<string,object>();
}
public sealed record ModuleCommand(string Id,string PageId,string Title,Func<ModuleContext,CancellationToken,Task> Execute);
public enum ModuleEvent { BeforeLaunch, AfterReady, BeforeStop }
public sealed record ModuleHook(string Id,ModuleEvent Event,Func<ModuleContext,CancellationToken,Task> Execute);
public sealed record ModuleArgumentProvider(string Id,Func<EnvironmentProfile,IReadOnlyList<string>> Arguments);
public sealed class ModuleRegistry
{
    private readonly List<ModulePage> pages=[];
    private readonly List<ModuleCommand> commands=[];
    private readonly List<ModuleHook> hooks=[];
    private readonly List<ModuleArgumentProvider> argumentProviders=[];
    private readonly Dictionary<string,object> services=new(StringComparer.Ordinal);
    public IReadOnlyList<ModulePage> Pages=>pages.AsReadOnly();
    public IReadOnlyList<ModuleCommand> Commands=>commands.AsReadOnly();
    public IReadOnlyList<ModuleHook> Hooks=>hooks.AsReadOnly();
    public IReadOnlyList<ModuleArgumentProvider> ArgumentProviders=>argumentProviders.AsReadOnly();
    public IReadOnlyDictionary<string,object> Services=>new System.Collections.ObjectModel.ReadOnlyDictionary<string,object>(services);
    public void AddPage(ModulePage page)
    { if(string.IsNullOrWhiteSpace(page.Id)||pages.Any(x=>x.Id==page.Id)||new[]{"home","advanced","environment","patches","diagnostics","versions","plugins","tools","community","lamp","console","settings","extensions"}.Contains(page.Id))throw new ArgumentException("扩展页面 ID 为空、重复或与内置页面冲突");pages.Add(page); }
    public void AddCommand(ModuleCommand command)
    { if(commands.Any(x=>x.Id==command.Id)||!pages.Any(x=>x.Id==command.PageId))throw new ArgumentException("扩展命令 ID 重复或页面未注册");commands.Add(command); }
    public void AddHook(ModuleHook hook)
    { if(string.IsNullOrWhiteSpace(hook.Id)||hooks.Any(x=>x.Id==hook.Id))throw new ArgumentException("扩展钩子 ID 为空或重复");hooks.Add(hook); }
    public void AddArgumentProvider(ModuleArgumentProvider provider)
    { if(string.IsNullOrWhiteSpace(provider.Id)||argumentProviders.Any(x=>x.Id==provider.Id))throw new ArgumentException("参数提供器 ID 为空或重复");argumentProviders.Add(provider); }
    public void AddService(string id,object service)
    { ArgumentNullException.ThrowIfNull(service);if(string.IsNullOrWhiteSpace(id)||!services.TryAdd(id,service))throw new ArgumentException("服务 ID 为空或重复"); }
}
