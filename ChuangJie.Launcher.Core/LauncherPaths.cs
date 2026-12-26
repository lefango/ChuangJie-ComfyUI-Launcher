using System.Diagnostics;

namespace ChuangJie.Launcher.Core;

public static class LauncherPaths
{
    public static string ToolsRoot(string root)=>Path.Combine(root,"tools");
    public static string DataRoot(string root)=>Path.Combine(root,"data");
    public static string ExtensionsRoot(string root)=>Path.Combine(root,"extensions");
    /// <summary>Root for launcher-owned media. Fixed directory names are English so installed paths are stable.</summary>
    public static string MaterialsRoot(string root)=>Path.Combine(root,"materials");
    public static string ImageLibraryRoot(string root)=>Path.Combine(MaterialsRoot(root),"image_library");
    public static string MediaLibraryRoot(string root)=>Path.Combine(MaterialsRoot(root),"media_library");
    public static string OutputImagesRoot(string root)=>Path.Combine(MaterialsRoot(root),"output_images");
    public static string OutputMediaRoot(string root)=>Path.Combine(MaterialsRoot(root),"output_media");
    public static string LegacyMaterialLibraryRoot(string root)=>Path.Combine(root,"素材库");
    public static string WebView2BootstrapperPath(string root)=>Path.Combine(root,"app","dependencies","MicrosoftEdgeWebView2Setup.exe");
    public static string LogsRoot(string dataRoot)=>Path.Combine(dataRoot,"logs");
    public static string KernelCacheRoot(string dataRoot)=>Path.Combine(dataRoot,"cache","kernels");
    public static string DownloadsRoot(string root)=>Path.Combine(ToolsRoot(root),"downloads");
    public static string CacheRoot(string root)=>Path.Combine(ToolsRoot(root),"cache");
    public static string TempRoot(string root)=>Path.Combine(ToolsRoot(root),"temp");
    public static string EnvironmentsRoot(string root)=>Path.Combine(ToolsRoot(root),"envs");
    public static string InstallationRootFromData(string dataRoot)=>Directory.GetParent(Path.GetFullPath(dataRoot))?.FullName??throw new IOException("无法确定启动器安装根目录");
    public static string InstallationRootFromExecutable(string baseDirectory)
    {
        var full=Path.TrimEndingDirectorySeparator(Path.GetFullPath(baseDirectory));
        return Path.GetFileName(full).Equals("app",StringComparison.OrdinalIgnoreCase)
            ?Directory.GetParent(full)?.FullName??throw new IOException("无法确定启动器安装根目录")
            :full;
    }
    public static bool RegisteredRootMatches(string? registeredRoot,string executableBaseDirectory)
    {
        if(string.IsNullOrWhiteSpace(registeredRoot))return false;
        try
        {
            var registered=Path.TrimEndingDirectorySeparator(Path.GetFullPath(registeredRoot));
            var executable=Path.TrimEndingDirectorySeparator(InstallationRootFromExecutable(executableBaseDirectory));
            return registered.Equals(executable,StringComparison.OrdinalIgnoreCase);
        }
        catch(Exception ex)when(ex is ArgumentException or IOException or NotSupportedException)
        {return false;}
    }
    public static bool CanUpdateInstalledCopy(string? registeredRoot,string executableBaseDirectory)
    {
        if(RegisteredRootMatches(registeredRoot,executableBaseDirectory))return true;
        // A second per-user installation can replace the shared uninstall registration.
        // The running copy still owns its local installer files; development builds do not.
        var app=Path.TrimEndingDirectorySeparator(Path.GetFullPath(executableBaseDirectory));
        return Path.GetFileName(app).Equals("app",StringComparison.OrdinalIgnoreCase)
            &&File.Exists(Path.Combine(app,"unins000.exe"))&&File.Exists(Path.Combine(app,"unins000.dat"));
    }
    public static void EnsureNonCDrive(string root)
    {
        var full=Path.GetFullPath(root);
        if(string.Equals(Path.GetPathRoot(full),"C:\\",StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("启动器必须安装到非 C 盘，依赖、缓存和日志会保存在安装目录内。",nameof(root));
    }

    public static Dictionary<string,string?> ManagedProcessEnvironment(string root)
    {
        var tools=ToolsRoot(root);var temp=TempRoot(root);var cache=CacheRoot(root);
        foreach(var path in new[]{temp,Path.Combine(cache,"pip"),Path.Combine(cache,"torch"),Path.Combine(cache,"huggingface"),Path.Combine(tools,"extensions")})Directory.CreateDirectory(path);
        return new Dictionary<string,string?>
        { ["TEMP"]=temp,["TMP"]=temp,["PIP_CACHE_DIR"]=Path.Combine(cache,"pip"),["PIP_CONFIG_FILE"]="NUL",
          ["TORCH_HOME"]=Path.Combine(cache,"torch"),["HF_HOME"]=Path.Combine(cache,"huggingface"),["HF_HUB_CACHE"]=Path.Combine(cache,"huggingface","hub"),
          ["XDG_CACHE_HOME"]=Path.Combine(cache,"xdg"),["TORCHINDUCTOR_CACHE_DIR"]=Path.Combine(cache,"torchinductor"),["TRITON_CACHE_DIR"]=Path.Combine(cache,"triton"),
          ["CUDA_CACHE_PATH"]=Path.Combine(cache,"cuda"),["TORCH_EXTENSIONS_DIR"]=Path.Combine(tools,"extensions") };
    }
    public static void MigrateLegacyLayout(string root)
    {
        var legacyData=Path.Combine(root,"数据");
        var pairs=new[]{(Old:legacyData,New:DataRoot(root)),(Old:Path.Combine(root,"扩展"),New:ExtensionsRoot(root))};
        var originalData=Directory.Exists(legacyData)?legacyData:DataRoot(root);
        Check(Path.Combine(originalData,"日志"),LogsRoot(originalData));
        foreach(var pair in pairs)Check(pair.Old,pair.New);
        foreach(var pair in pairs)if(Directory.Exists(pair.Old))Directory.Move(pair.Old,pair.New);
        var oldLogs=Path.Combine(DataRoot(root),"日志");
        if(Directory.Exists(oldLogs))Directory.Move(oldLogs,LogsRoot(DataRoot(root)));
        MigrateLegacyMaterials(root);
    }

    /// <summary>
    /// Moves the former Chinese-named material library as one directory. It deliberately does not
    /// merge trees, because merging could make an index reference a different file after an upgrade.
    /// </summary>
    private static void MigrateLegacyMaterials(string root)
    {
        var oldPath=LegacyMaterialLibraryRoot(root);
        var newPath=ImageLibraryRoot(root);
        if(!Directory.Exists(oldPath))return;
        Check(oldPath,newPath);
        EnsureNoReparsePoints(oldPath);
        EnsureNoReparsePoints(Path.GetDirectoryName(newPath)!);
        Directory.CreateDirectory(MaterialsRoot(root));
        Directory.Move(oldPath,newPath);
    }

    private static void EnsureNoReparsePoints(string path)
    {
        if((File.Exists(path)||Directory.Exists(path)) && (File.GetAttributes(path)&FileAttributes.ReparsePoint)!=0)
            throw new IOException($"启动器目录包含链接或重解析点，已保留原内容：{path}");
        if(!Directory.Exists(path))return;
        foreach(var entry in Directory.EnumerateFileSystemEntries(path))
        {
            if((File.GetAttributes(entry)&FileAttributes.ReparsePoint)!=0)
                throw new IOException($"启动器目录包含链接或重解析点，已保留原内容：{entry}");
            if(Directory.Exists(entry))EnsureNoReparsePoints(entry);
        }
    }
    private static void Check(string oldPath,string newPath)
    {
        if(Directory.Exists(oldPath)&&(Directory.Exists(newPath)||File.Exists(newPath)))
            throw new IOException($"旧目录与英文目录同时存在，已保留原内容，请先处理冲突后再启动：{oldPath} / {newPath}");
    }
}
