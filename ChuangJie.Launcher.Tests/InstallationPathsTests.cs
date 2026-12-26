using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class InstallationPathsTests
{
    public static IEnumerable<TestCase> Cases => [
        new("installation/fresh layout uses English directory names", Fresh),
        new("installation/legacy data extensions and logs migrate without content changes", Legacy),
        new("installation/conflicting directories remain untouched", Conflict)
        ,new("installation/legacy material library moves as one directory",LegacyMaterials)
        ,new("installation/conflicting material libraries remain untouched",MaterialConflict)
        ,new("installation/executable under app resolves the launcher root",ExecutableRoot),
        new("installation/data root resolves the shared mods folder",DataRootMods),
        new("installation/registered root matches executable under app",RegisteredRootMatches),
        new("installation/update accepts an installed copy despite another installation registration",InstalledCopyUpdate),
        new("installation WebView2 runtime bootstrapper is grouped under app dependencies",RuntimeDependencyPath),
        new("installation/tool caches and process paths are rooted",ProcessPaths),
        new("installation/rejects C drive roots",RejectCDrive)
    ];
    private static Task Fresh()
    {
        var root=Test.Fixture("english-layout");
        LauncherPaths.MigrateLegacyLayout(root);
        Test.Equal(Path.Combine(root,"data"),LauncherPaths.DataRoot(root));
        Test.Equal(Path.Combine(root,"extensions"),LauncherPaths.ExtensionsRoot(root));
        Test.Equal(Path.Combine(root,"data","logs"),LauncherPaths.LogsRoot(LauncherPaths.DataRoot(root)));
        Test.True(!Directory.EnumerateFileSystemEntries(root).Any());
        return Task.CompletedTask;
    }
    private static Task Legacy()
    {
        var root=Test.Fixture("legacy-layout");
        Directory.CreateDirectory(Path.Combine(root,"数据","日志"));Directory.CreateDirectory(Path.Combine(root,"扩展"));
        File.WriteAllText(Path.Combine(root,"数据","settings.json"),"{\"SchemaVersion\":1}");
        File.WriteAllBytes(Path.Combine(root,"数据","日志","old.log"),[0,1,2,255]);
        File.WriteAllText(Path.Combine(root,"扩展","custom.txt"),"preserve extensions");
        LauncherPaths.MigrateLegacyLayout(root);LauncherPaths.MigrateLegacyLayout(root);
        Test.Equal("{\"SchemaVersion\":1}",File.ReadAllText(Path.Combine(root,"data","settings.json")));
        Test.True(File.ReadAllBytes(Path.Combine(root,"data","logs","old.log")).SequenceEqual(new byte[]{0,1,2,255}));
        Test.Equal("preserve extensions",File.ReadAllText(Path.Combine(root,"extensions","custom.txt")));
        Test.True(!Directory.Exists(Path.Combine(root,"数据"))&&!Directory.Exists(Path.Combine(root,"扩展"))&&!Directory.Exists(Path.Combine(root,"data","日志")));
        return Task.CompletedTask;
    }
    private static async Task Conflict()
    {
        foreach(var conflict in new[]{"data","extensions","logs"})
        {
            var root=Test.Fixture("layout-conflict-"+conflict);
            Directory.CreateDirectory(Path.Combine(root,"数据","日志"));Directory.CreateDirectory(Path.Combine(root,"扩展"));
            File.WriteAllText(Path.Combine(root,"数据","settings.json"),"legacy");
            var target=conflict=="logs"?Path.Combine(root,"数据","logs"):Path.Combine(root,conflict);
            Directory.CreateDirectory(target);File.WriteAllText(Path.Combine(target,"keep.txt"),"current");
            await Test.ThrowsAsync<IOException>(()=>{LauncherPaths.MigrateLegacyLayout(root);return Task.CompletedTask;});
            Test.Equal("legacy",File.ReadAllText(Path.Combine(root,"数据","settings.json")));
            Test.Equal("current",File.ReadAllText(Path.Combine(target,"keep.txt")));
            Test.True(Directory.Exists(Path.Combine(root,"扩展")));
        }
    }
    private static Task LegacyMaterials()
    {
        var root=Test.Fixture("legacy-material-layout");
        var old=LauncherPaths.LegacyMaterialLibraryRoot(root);
        Directory.CreateDirectory(Path.Combine(old,"风景","图片"));
        File.WriteAllText(Path.Combine(old,".library.json"),"legacy-index");
        var bytes=new byte[]{0,1,2,255};
        File.WriteAllBytes(Path.Combine(old,"风景","图片","图片.png"),bytes);
        LauncherPaths.MigrateLegacyLayout(root);
        LauncherPaths.MigrateLegacyLayout(root);
        var current=LauncherPaths.ImageLibraryRoot(root);
        Test.True(!Directory.Exists(old));
        Test.Equal("legacy-index",File.ReadAllText(Path.Combine(current,".library.json")));
        Test.True(File.ReadAllBytes(Path.Combine(current,"风景","图片","图片.png")).SequenceEqual(bytes));
        Test.Equal(Path.Combine(root,"materials"),LauncherPaths.MaterialsRoot(root));
        Test.Equal(Path.Combine(root,"materials","output_images"),LauncherPaths.OutputImagesRoot(root));
        return Task.CompletedTask;
    }
    private static async Task MaterialConflict()
    {
        var root=Test.Fixture("material-layout-conflict");
        var old=LauncherPaths.LegacyMaterialLibraryRoot(root);
        var current=LauncherPaths.ImageLibraryRoot(root);
        Directory.CreateDirectory(old);File.WriteAllText(Path.Combine(old,"old.txt"),"old");
        Directory.CreateDirectory(current);File.WriteAllText(Path.Combine(current,"new.txt"),"new");
        await Test.ThrowsAsync<IOException>(()=>{LauncherPaths.MigrateLegacyLayout(root);return Task.CompletedTask;});
        Test.Equal("old",File.ReadAllText(Path.Combine(old,"old.txt")));
        Test.Equal("new",File.ReadAllText(Path.Combine(current,"new.txt")));
    }
    private static Task ProcessPaths()
    {
        var root=Test.Fixture("managed-paths");var env=LauncherPaths.ManagedProcessEnvironment(root);
        foreach(var key in new[]{"TEMP","TMP","PIP_CACHE_DIR","PIP_CONFIG_FILE","TORCH_HOME","HF_HOME","HF_HUB_CACHE","XDG_CACHE_HOME","TORCHINDUCTOR_CACHE_DIR","TRITON_CACHE_DIR","CUDA_CACHE_PATH","TORCH_EXTENSIONS_DIR"})
        {var value=env[key];if(key!="PIP_CONFIG_FILE")Test.True(Path.GetFullPath(value!).StartsWith(Path.GetFullPath(root)+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase),key+" escaped installation root");}
        Test.Equal("NUL",env["PIP_CONFIG_FILE"]);
        return Task.CompletedTask;
    }
    private static Task ExecutableRoot()
    {
        var root=Test.Fixture("nested-launcher-layout");
        Test.Equal(Path.GetFullPath(root),LauncherPaths.InstallationRootFromExecutable(Path.Combine(root,"app")));
        Test.Equal(Path.GetFullPath(root),LauncherPaths.InstallationRootFromExecutable(root));
        return Task.CompletedTask;
    }
    private static Task DataRootMods()
    {
        var root=Test.Fixture("data-root-mods");
        var data=Path.Combine(root,"data");
        Test.Equal(Path.GetFullPath(root),LauncherPaths.InstallationRootFromData(data));
        Test.Equal(Path.Combine(Path.GetFullPath(root),"mods"),ModsLibrary.Root(LauncherPaths.InstallationRootFromData(data)));
        return Task.CompletedTask;
    }
    private static Task RegisteredRootMatches()
    {
        var root=Test.Fixture("registered-app-root");
        Test.True(LauncherPaths.RegisteredRootMatches(root,Path.Combine(root,"app")));
        Test.True(!LauncherPaths.RegisteredRootMatches(Path.Combine(root,"other"),Path.Combine(root,"app")));
        Test.True(!LauncherPaths.RegisteredRootMatches(null,Path.Combine(root,"app")));
        return Task.CompletedTask;
    }
    private static Task InstalledCopyUpdate()
    {
        var method=typeof(LauncherPaths).GetMethod("CanUpdateInstalledCopy");
        Test.True(method!=null,"更新不能只依赖可能被另一安装覆盖的单一注册表路径");
        var root=Test.Fixture("installed-copy-update");
        var app=Path.Combine(root,"app");Directory.CreateDirectory(app);
        bool Can(string? registration)=>(bool)method!.Invoke(null,[registration,app])!;
        Test.True(Can(root));
        Test.True(!Can(null));Test.True(!Can(Path.Combine(root,"other")));
        File.WriteAllBytes(Path.Combine(app,"unins000.exe"),[77,90]);
        Test.True(!Can(null),"残缺卸载信息不能视为正式安装");
        File.WriteAllText(Path.Combine(app,"unins000.dat"),"installer data");
        Test.True(Can(null));Test.True(Can(Path.Combine(root,"other")));
        Test.True(!(bool)method!.Invoke(null,[null,root])!,"开发目录不能仅因子目录中有卸载器而自动安装");
        return Task.CompletedTask;
    }
    private static Task RuntimeDependencyPath()
    {
        var root=Test.Fixture("runtime-dependency-layout");
        Test.Equal(Path.Combine(root,"app","dependencies","MicrosoftEdgeWebView2Setup.exe"),LauncherPaths.WebView2BootstrapperPath(root));
        return Task.CompletedTask;
    }
    private static Task RejectCDrive()
    {
        Test.ThrowsAsync<ArgumentException>(()=>{LauncherPaths.EnsureNonCDrive(@"C:\ChuangJie");return Task.CompletedTask;}).GetAwaiter().GetResult();
        LauncherPaths.EnsureNonCDrive(@"E:\ChuangJie");
        return Task.CompletedTask;
    }
}
