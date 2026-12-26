using System.Globalization;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class PluginManagementTests
{
    public static IEnumerable<TestCase> Cases => [
        new("plugin page service exposes metadata, versions and uninstall",MetadataAndActions),
        new("plugin auto-update preference persists and older config gets default",PreferenceRoundTrip),
        new("startup update candidates detect and apply only eligible third-party git plugins",StartupUpdateCandidates),
        new("required ChuangJie plugin cannot be uninstalled",RequiredPluginCannotBeRemoved),
        new("required ChuangJie plugin installs, updates and re-enables a disabled copy",EnsureRequiredPlugin)
    ];

    private static async Task PreferenceRoundTrip()
    {
        var file=Path.Combine(Test.Fixture("plugin-settings"),"settings.json");var store=new ConfigStore(file);
        await store.SaveAsync(new AppSettings{AutoUpdatePlugins=false});
        Test.True(!(await store.LoadAsync()).AutoUpdatePlugins,"自动更新开关应保存用户设置");
        File.WriteAllText(file,"{\"SchemaVersion\":1,\"Profiles\":[],\"Network\":{}}");
        Test.True((await store.LoadAsync()).AutoUpdatePlugins,"旧配置缺少该字段时应使用默认值");
    }

    private static async Task MetadataAndActions()
    {
        var root=Test.Fixture("plugin-page");
        var plugin=Path.Combine(root,"custom_nodes","sample-plugin");
        var sibling=Path.Combine(root,"custom_nodes","keep-plugin");
        Directory.CreateDirectory(plugin);Directory.CreateDirectory(sibling);
        await Git(plugin,"init","-b","main");
        await Git(plugin,"config","user.email","launcher-test@example.invalid");
        await Git(plugin,"config","user.name","Launcher Test");
        File.WriteAllText(Path.Combine(plugin,"README.md"),"first");
        await Git(plugin,"add","README.md");await CommitAt(plugin,"2026-01-01T10:03:00Z","-m","first version");
        var first=(await Git(plugin,"rev-parse","HEAD")).Trim();
        await Git(plugin,"tag","v1.0");
        File.WriteAllText(Path.Combine(plugin,"README.md"),"second");
        await CommitAt(plugin,"2026-01-02T11:04:00Z","-am","second version");
        var latest=(await Git(plugin,"rev-parse","HEAD")).Trim();
        var latestDate=Minute(await Git(plugin,"log","-1","--format=%cI",latest));
        var remote=Path.Combine(root,"remote.git");await Git(root,"init","--bare",remote);
        await Git(plugin,"remote","add","origin",remote);await Git(plugin,"push","--set-upstream","origin","main","--tags");

        var profile=new EnvironmentProfile{ComfyPath=root};
        var service=new PluginService(new ProcessRunner());
        var listed=(await service.ListAsync(profile)).Single(x=>x.Name=="sample-plugin");
        Test.Equal(remote,listed.Remote);
        Test.Equal("sample-plugin",typeof(PluginInfo).GetProperty("DisplayName")?.GetValue(listed) as string);
        var date=typeof(PluginInfo).GetProperty("UpdatedAt")?.GetValue(listed) as string;
        Test.Equal(latestDate,date);

        var versions=await (Task<IReadOnlyList<GitReference>>)typeof(PluginService).GetMethod("VersionsAsync")!
            .Invoke(service,[profile,"sample-plugin",false,null,CancellationToken.None])!;
        Test.True(versions.Any(x=>x.Name=="v1.0"&&x.CommitHash==first),"版本菜单应包含已安装的标签");
        await (Task)typeof(PluginService).GetMethod("SwitchVersionAsync")!
            .Invoke(service,[profile,"sample-plugin","v1.0",null,CancellationToken.None])!;
        var checkedOut=(await Git(plugin,"rev-parse","HEAD")).Trim();
        Test.Equal(first,checkedOut);
        var behind=(await service.ListAsync(profile)).Single(x=>x.Name=="sample-plugin");
        Test.True(behind.UpdatedAt==latestDate,"更新日期应取远程跟踪分支，而不是本地检出提交");
        await service.UpdateAsync(profile,"sample-plugin");
        Test.Equal(latest,(await Git(plugin,"rev-parse","HEAD")).Trim());
        var updateSource=Path.Combine(root,"update-source");await Git(root,"clone","--branch","main",remote,updateSource);
        await Git(updateSource,"config","user.email","launcher-test@example.invalid");await Git(updateSource,"config","user.name","Launcher Test");
        File.WriteAllText(Path.Combine(updateSource,"README.md"),"third");await Git(updateSource,"commit","-am","third version");await Git(updateSource,"push","origin","main");
        var automatic=await service.UpdateAllAsync(profile);
        Test.Equal(1,automatic);Test.Equal((await Git(updateSource,"rev-parse","HEAD")).Trim(),(await Git(plugin,"rev-parse","HEAD")).Trim());

        await (Task)typeof(PluginService).GetMethod("UninstallAsync")!
            .Invoke(service,[profile,"sample-plugin",CancellationToken.None])!;
        Test.True(!Directory.Exists(plugin),"卸载应删除选中的插件目录");
        Test.True(Directory.Exists(sibling),"卸载不得影响其他插件目录");
        var output=new List<string>();await service.InstallAsync(profile,remote,new NetworkSettings(),output.Add);
        Test.True(Directory.Exists(Path.Combine(root,"custom_nodes","remote")),"安装应克隆到 custom_nodes");
        Test.True(output.Any(x=>x.Contains("插件代码已安装",StringComparison.Ordinal)),"安装结果应通过现有日志回调显示");
    }

    private static async Task StartupUpdateCandidates()
    {
        var root=Test.Fixture("plugin-startup-updates");
        async Task<(string Local,string Remote,string Seed)> Seed(string name)
        {
            var seed=Path.Combine(root,"seeds",name);var remote=Path.Combine(root,name+".git");var local=Path.Combine(root,"custom_nodes",name);
            Directory.CreateDirectory(seed);await Git(seed,"init","-b","main");await Git(seed,"config","user.email","launcher-test@example.invalid");await Git(seed,"config","user.name","Launcher Test");
            File.WriteAllText(Path.Combine(seed,"revision.txt"),"first");await Git(seed,"add","revision.txt");await CommitAt(seed,"2026-01-01T10:03:00Z","-m","first");
            await Git(root,"init","--bare",remote);await Git(seed,"remote","add","origin",remote);await Git(seed,"push","--set-upstream","origin","main");
            await Git(remote,"symbolic-ref","HEAD","refs/heads/main");await Git(root,"clone",remote,local);
            return(local,remote,seed);
        }
        var required=await Seed(PluginService.RequiredPluginName);var thirdParty=await Seed("third-party-plugin");
        Directory.CreateDirectory(Path.Combine(root,"custom_nodes","plain-plugin"));
        foreach(var item in new[]{required,thirdParty})
        {
            File.WriteAllText(Path.Combine(item.Seed,"revision.txt"),"second");await CommitAt(item.Seed,"2026-01-02T11:04:00Z","-am","second");await Git(item.Seed,"push","origin","main");
        }
        var requiredRemote=Minute(await Git(required.Seed,"log","-1","--format=%cI"));
        var thirdPartyRemote=Minute(await Git(thirdParty.Seed,"log","-1","--format=%cI"));
        var profile=new EnvironmentProfile{ComfyPath=root};var service=new PluginService(new ProcessRunner(),TimeSpan.FromSeconds(5));
        var candidates=await service.CheckForUpdatesAsync(profile,new());
        Test.Equal(1,candidates.Count);Test.Equal("third-party-plugin",candidates[0].Name);
        Test.Equal("first",File.ReadAllText(Path.Combine(thirdParty.Local,"revision.txt")));
        var updated=await service.ApplyUpdatesAsync(profile,candidates);
        Test.Equal(1,updated);
        Test.Equal("second",File.ReadAllText(Path.Combine(thirdParty.Local,"revision.txt")));
        Test.Equal("first",File.ReadAllText(Path.Combine(required.Local,"revision.txt")));
        var listed=await service.ListAsync(profile);
        Test.Equal(thirdPartyRemote,listed.Single(x=>x.Name=="third-party-plugin").UpdatedAt);
        Test.True(requiredRemote!=listed.Single(x=>x.Name==PluginService.RequiredPluginName).UpdatedAt);
        await service.EnsureRequiredPluginAsync(profile,new NetworkSettings(),repository:required.Remote);
        Test.Equal("second",File.ReadAllText(Path.Combine(required.Local,"revision.txt")));
        Test.Equal(requiredRemote,(await service.ListAsync(profile)).Single(x=>x.Name==PluginService.RequiredPluginName).UpdatedAt);
        Test.Equal(0,(await service.CheckForUpdatesAsync(profile,new())).Count);
        await Git(thirdParty.Local,"remote","set-url","origin",Path.Combine(root,"offline.git"));
        var offline=await service.CheckForUpdatesAsync(profile,new());
        Test.True(offline.Count==0,"离线检查应返回空候选而不是失败");
        Test.Equal(thirdPartyRemote,(await service.ListAsync(profile)).Single(x=>x.Name=="third-party-plugin").UpdatedAt);
    }

    private static async Task RequiredPluginCannotBeRemoved()
    {
        var root=Test.Fixture("required-plugin-protection");
        var required=Path.Combine(root,"custom_nodes","ComfyUI-ChuangJie");
        Directory.CreateDirectory(required);
        File.WriteAllText(Path.Combine(required,"keep.txt"),"launcher integration");
        var service=new PluginService(new ProcessRunner());
        await Test.ThrowsAsync<InvalidOperationException>(()=>service.UninstallAsync(new EnvironmentProfile{ComfyPath=root},"ComfyUI-ChuangJie"));
        await Test.ThrowsAsync<InvalidOperationException>(()=>service.SetEnabledAsync(new EnvironmentProfile{ComfyPath=root},"ComfyUI-ChuangJie",false));
        Test.Equal("launcher integration",File.ReadAllText(Path.Combine(required,"keep.txt")));
    }

    private static async Task EnsureRequiredPlugin()
    {
        var root=Test.Fixture("required-plugin-update");
        var seed=Path.Combine(root,"seed");Directory.CreateDirectory(seed);
        await Git(seed,"init","-b","main");await Git(seed,"config","user.email","launcher-test@example.invalid");await Git(seed,"config","user.name","Launcher Test");
        File.WriteAllText(Path.Combine(seed,"revision.txt"),"first");await Git(seed,"add","revision.txt");await Git(seed,"commit","-m","first");
        var remote=Path.Combine(root,"ComfyUI-ChuangJie.git");await Git(root,"init","--bare",remote);
        await Git(seed,"remote","add","origin",remote);await Git(seed,"push","--set-upstream","origin","main");
        await Git(remote,"symbolic-ref","HEAD","refs/heads/main");
        var profile=new EnvironmentProfile{ComfyPath=root};var service=new PluginService(new ProcessRunner());
        await service.EnsureRequiredPluginAsync(profile,new NetworkSettings(),repository:remote);
        var required=Path.Combine(root,"custom_nodes","ComfyUI-ChuangJie");
        Test.Equal("first",File.ReadAllText(Path.Combine(required,"revision.txt")));

        File.WriteAllText(Path.Combine(seed,"revision.txt"),"latest");await Git(seed,"commit","-am","latest");await Git(seed,"push","origin","main");
        var disabled=required+".disabled";Directory.Move(required,disabled);
        await service.EnsureRequiredPluginAsync(profile,new NetworkSettings(),repository:remote);
        Test.Equal("latest",File.ReadAllText(Path.Combine(required,"revision.txt")));
        Test.True(!Directory.Exists(disabled),"必需插件应默认启用并自动更新到最新版");
        await Test.ThrowsAsync<InvalidOperationException>(()=>service.UninstallAsync(profile,"ComfyUI-ChuangJie.disabled"));
        Test.True(Directory.Exists(required),"禁卸载保护也必须覆盖必需插件");
    }

    private static async Task<string> Git(string directory,params string[] arguments)
    {
        var result=await new ProcessRunner().RunAsync(new("git",arguments,directory));
        result.EnsureSuccess();return result.StandardOutput;
    }
    private static string Minute(string value)
        =>DateTimeOffset.Parse(value.Trim(),CultureInfo.InvariantCulture,DateTimeStyles.AssumeUniversal).ToLocalTime().ToString("yyyy-MM-dd HH:mm",CultureInfo.InvariantCulture);
    private static async Task CommitAt(string directory,string date,params string[] arguments)
    {
        var environment=new Dictionary<string,string?>{["GIT_COMMITTER_DATE"]=date,["GIT_AUTHOR_DATE"]=date};
        (await new ProcessRunner().RunAsync(new("git",["commit",..arguments],directory,environment))).EnsureSuccess();
    }
}
