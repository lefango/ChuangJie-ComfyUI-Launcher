using ChuangJie.Launcher.Core;
using System.Xml.Linq;

namespace ChuangJie.Launcher.Tests;

public static class StableVersionCatalogTests
{
    public static IEnumerable<TestCase> Cases =>
    [
        new("kernel version cache stays visible through refresh and network failures",CacheSurvivesRefreshFailure),
        new("kernel version list preserves tags with tabs in subjects and matching branch names",StableTagNames),
        new("kernel release feed supplies publication times and retains older cached dates",ReleaseFeed)
    ];

    private static Task ReleaseFeed()
    {
        var dates=new Dictionary<string,DateTimeOffset>(StringComparer.Ordinal)
        { ["v0.48.2"]=DateTimeOffset.Parse("2026-12-11T05:24:53Z") };
        var document=XDocument.Parse("""
            <feed xmlns="http://www.w3.org/2005/Atom">
              <entry><title>v0.49.1</title><updated>2026-12-15T02:51:13Z</updated></entry>
              <entry><title>v0.49.3-rc1</title><updated>2026-12-17T03:00:00Z</updated></entry>
            </feed>
            """);
        StableVersionCatalog.ApplyReleaseFeed(document,dates);
        Test.Equal(DateTimeOffset.Parse("2026-12-15T02:51:13Z"),dates["v0.49.1"]);
        Test.Equal(DateTimeOffset.Parse("2026-12-11T05:24:53Z"),dates["v0.48.2"]);
        Test.True(!dates.ContainsKey("v0.49.3-rc1"));
        return Task.CompletedTask;
    }

    private static async Task StableTagNames()
    {
        var root=Test.Fixture("kernel-stable-tags");
        var checkout=Path.Combine(root,"comfyui");
        await Git(root,"init","-b","main",checkout);
        await Git(checkout,"config","user.email","launcher-test@example.invalid");
        await Git(checkout,"config","user.name","Launcher Test");
        await Git(checkout,"config","core.warnAmbiguousRefs","true");
        await Git(checkout,"commit","--allow-empty","-m","installed version");
        await Git(checkout,"tag","v0.49.0");
        await Git(checkout,"branch","v0.49.1");
        await Git(checkout,"commit","--allow-empty","-m","patch one");
        await Git(checkout,"tag","v0.49.1");
        await Git(checkout,"commit","--allow-empty","-m","patch\ttwo");
        await Git(checkout,"tag","-a","v0.49.2","-m","release\tnotes");
        var patchCommit=(await Git(checkout,"rev-parse","HEAD")).Trim();
        await Git(checkout,"commit","--allow-empty","-m","patch three");
        await Git(checkout,"tag","v0.49.3");
        await Git(checkout,"tag","v0.50.0-rc1");
        await Git(checkout,"commit","--allow-empty","-m","next release");
        await Git(checkout,"tag","v0.50.0");
        await Git(checkout,"checkout","--detach","refs/tags/v0.49.0");

        var profile=new EnvironmentProfile{Id="stable-tags",ComfyPath=checkout};
        var runner=new ProcessRunner();
        var catalog=new StableVersionCatalog(runner,Path.Combine(root,"cache"));
        var versions=await catalog.RefreshFromCheckoutAsync(profile);
        string[] expected=["v0.50.0","v0.49.3","v0.49.2","v0.49.1","v0.49.0"];
        Test.True(versions.Select(item=>item.Name).SequenceEqual(expected),"刷新后应按版本号降序列出全部正式标签");
        Test.True(catalog.LoadCached(profile).Select(item=>item.Name).SequenceEqual(expected),"缓存应保留相同的正式版本顺序");
        Test.Equal("v0.49.0",versions.Single(item=>item.IsCurrent).Name);
        var annotated=versions.Single(item=>item.Name=="v0.49.2");
        Test.Equal(patchCommit,annotated.CommitHash);
        Test.Equal("patch\ttwo",annotated.Subject);

        var pluginRefs=await new GitService(runner,channel:"plugins").ReferencesAsync(profile);
        var shortName=await Git(checkout,"for-each-ref","--format=%(refname:short)","refs/tags/v0.49.1");
        Test.True(pluginRefs.Any(item=>item.Kind=="稳定版" && item.Name==shortName.Trim()),"插件应保留 Git 的消歧短名称");
    }

    private static async Task CacheSurvivesRefreshFailure()
    {
        var root=Test.Fixture("kernel-version-cache");
        var seed=Path.Combine(root,"seed");Directory.CreateDirectory(seed);
        await Git(seed,"init","-b","main");
        await Git(seed,"config","user.email","launcher-test@example.invalid");
        await Git(seed,"config","user.name","Launcher Test");
        File.WriteAllText(Path.Combine(seed,"README.md"),"first");
        await Git(seed,"add","README.md");await Git(seed,"commit","-m","first stable release");
        await Git(seed,"tag","v1.0.0");await Git(seed,"tag","v2.0.0rc1");
        var remote=Path.Combine(root,"remote.git");await Git(root,"init","--bare",remote);
        await Git(seed,"remote","add","origin",remote);await Git(seed,"push","--set-upstream","origin","main","--tags");
        var checkout=Path.Combine(root,"comfyui");await Git(root,"clone","--branch","main",remote,checkout);
        var profile=new EnvironmentProfile{Id="profile-1",ComfyPath=checkout};
        var catalog=new StableVersionCatalog(new ProcessRunner(),Path.Combine(root,"data","kernel-cache"));

        Test.Equal(0,catalog.LoadCached(profile).Count);
        var first=await catalog.RefreshAsync(profile);
        Test.Equal("v1.0.0",first.Single().Name);
        Test.Equal("v1.0.0",catalog.LoadCached(profile).Single().Name);

        File.WriteAllText(Path.Combine(seed,"README.md"),"second");
        await Git(seed,"commit","-am","second stable release");await Git(seed,"tag","v1.1.0");await Git(seed,"push","origin","main","--tags");
        var cachedWhileOffline=catalog.LoadCached(profile);
        Test.True(cachedWhileOffline.Select(x=>x.Name).SequenceEqual(["v1.0.0"]),"打开页面时旧缓存必须可立即显示");
        var badRemote=Path.Combine(root,"not-a-git-remote");Directory.CreateDirectory(badRemote);
        await Git(checkout,"remote","set-url","origin",badRemote);
        await Test.ThrowsAsync<InvalidOperationException>(()=>catalog.RefreshAsync(profile));
        Test.True(catalog.LoadCached(profile).Select(x=>x.Name).SequenceEqual(["v1.0.0"]),"刷新失败不得覆盖缓存");

        await Git(checkout,"remote","set-url","origin",remote);
        var refreshed=await catalog.RefreshAsync(profile);
        Test.True(refreshed.Select(x=>x.Name).SequenceEqual(["v1.1.0","v1.0.0"]),"手动或后台刷新应缓存全部稳定标签");
        Test.True(!catalog.LoadCached(profile).Any(x=>x.Name.Contains("rc",StringComparison.OrdinalIgnoreCase)),"预发布标签不得进入稳定版列表");

        await Git(checkout,"remote","set-url","origin",badRemote);
        await Git(checkout,"checkout","v1.0.0");
        var local=await catalog.RefreshFromCheckoutAsync(profile);
        Test.Equal("v1.0.0",local.Single(x=>x.IsCurrent).Name);
        Test.Equal("v1.0.0",catalog.LoadCached(profile).Single(x=>x.IsCurrent).Name);
        Test.Equal(2,local.Count);
        Test.True(local.All(x=>DateTimeOffset.TryParse(x.Date,out _)),"稳定标签必须保留 Git 提交时间供离线显示");
    }

    private static async Task<string> Git(string directory,params string[] arguments)
    {
        var result=await new ProcessRunner().RunAsync(new("git",arguments,directory));
        result.EnsureSuccess();return result.StandardOutput;
    }
}
