using System.IO;
using System.Net.Http;
using System.Text.Json;
using System.Windows;
using System.Windows.Input;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private Task DispatchUiCommandAsync(string command,JsonElement payload)
    {
        if(payload.TryGetProperty("profileId",out var expectedProfile) &&
            expectedProfile.ValueKind==JsonValueKind.String && expectedProfile.GetString()!=settings.ActiveProfileId)
            throw new InvalidOperationException("环境已切换，未将旧页面的操作应用到新环境。请确认当前环境后重试。");
        switch(command)
        {
            case "mirrors.test":return TestMirrorsAsync(payload);
            case "mirrors.save":return SaveMirrorAsync(payload);
            case "lora.request":return DispatchLoraAsync(payload);
            case "materials.request":return DispatchMaterialsAsync(payload);
            case "output.request":return DispatchOutputAsync(payload);
            case "tela.status":return CheckTelaStatusAsync();
            case "tela.models":return ReadTelaModelsAsync();
            case "tela.assets":return ReadTelaAssetsAsync();
            case "tela.favoriteOutput":return FavoriteTelaOutputCommandAsync(payload);
            case "tela.render":return SubmitTelaAsync(payload);
            case "tela.cancel":return CancelTelaAsync();
            case "tela.checkUpdates":return CheckTelaUpdatesAsync();
            case "tela.installVersion":return InstallTelaVersionAsync(payload);
            case "shares.request":return DispatchSharesAsync(payload);
            case "ai.configs.get":case "ai.configs.save":case "ai.models.list":case "ai.config.test":case "ai.chat":return DispatchAiAsync(command,payload);
            case "window.minimize":WindowState=WindowState.Minimized;break;
            case "window.maximize":WindowState=WindowState==WindowState.Maximized?WindowState.Normal:WindowState.Maximized;break;
            case "window.close":Close();break;
            case "window.drag":if(Mouse.LeftButton==MouseButtonState.Pressed)DragMove();break;
            case "launcher.start":Start();break;
            case "device.status":return PostDeviceStatusAsync();
            case "launcher.stop":case "console.stop":Stop();break;
            case "launcher.openComfy":if(launcher.Status.Address!=null)Open(launcher.Status.Address.ToString());else SetStatus("请先启动 ComfyUI。");break;
            case "launcher.checkUpdate":_ = CheckLauncherUpdatesAsync(manual:true);break;
            case "progress.cancel":CancelProgress(PayloadString(payload,"operation"));break;
            case "folder.open":OpenFolder(PayloadString(payload,"folder"));break;
            case "settings.setTheme":SetUiTheme(PayloadString(payload,"theme"));break;
            case "settings.setValue":
                SetUiValue(payload);
                if(payload.TryGetProperty("editId",out var editId))
                {
                    var name=PayloadString(payload,"name");
                    var saved=name switch {
                        "port"=>Profile.Launch.Port.ToString(),
                        "extraArguments"=>string.Join("\n",Profile.Launch.ExtraArguments),
                        "pipIndexUrl"=>settings.Network.PipIndexUrl,
                        _=>PayloadString(payload,"value")
                    };
                    PostUi(new{type="settingSaved",editId=editId.GetString(),value=saved});
                }
                break;
            case "settings.reset":ResetLaunchSettings();break;
            case "settings.openData":Open(dataRoot);break;
            case "settings.showLaunchCommand":ShowLaunchCommand();break;
            case "environment.check":CheckEnvironment();break;
            case "environment.add":AddEnvironment();break;
            case "environment.create":CreateEnvironment(payload);break;
            case "environment.select":
                try{SelectEnvironment(PayloadString(payload,"id"));}
                finally{PostUi(new{type="environmentSelected",profileId=settings.ActiveProfileId});}
                break;
            case "environment.save":
                SaveEnvironment(payload);
                if(payload.TryGetProperty("editId",out var environmentEditId))
                    PostUi(new{type="environmentSaved",editId=environmentEditId.GetString(),profileId=Profile.Id,
                        paths=new{comfyPath=Profile.ComfyPath,pythonPath=Profile.PythonPath,gitPath=Profile.GitPath}});
                break;
            case "environment.remove":RemoveEnvironment();break;
            case "environment.exportSnapshot":ExportEnvironmentSnapshot();break;
            case "environment.testMirror":return TestEnvironmentMirrorAsync();
            case "components.refresh":return RefreshComponentPagesAsync(PayloadString(payload,"component"));
            case "components.install":InstallComponent(PayloadString(payload,"component"),PayloadString(payload,"id"));break;
            case "components.package":ChangeComponentPackage(PayloadString(payload,"action"),PayloadString(payload,"package"));break;
            case "components.rollback":RollbackComponents();break;
            case "attention.check":return CheckAttentionAsync();
            case "attention.install":InstallAttention();break;
            case "packages.refresh":RefreshPackages();break;
            case "packages.install":InstallPackage(PayloadString(payload,"package"));break;
            case "packages.installWheel":InstallLocalWheel();break;
            case "packages.uninstall":UninstallPackage(PayloadString(payload,"package"));break;
            case "packages.installRequirements":InstallComfyRequirements();break;
            case "packages.installCore":InstallComfyRequirements();break;
            case "packages.installTorch":InstallTorch(payload);break;
            case "kernel.installFirst":BeginFirstRunSetup();break;
            case "kernel.refresh":return RefreshKernelCacheAsync(CancellationToken.None,quiet:false);
            case "kernel.switch":SwitchKernel(PayloadString(payload,"revision"),PayloadString(payload,"profileId"));break;
            case "patches.refresh":PostUiSnapshot();break;
            case "patches.update":InstallComfyRequirements();break;
            case "plugins.refresh":return RefreshPluginsAsync();
            case "plugins.install":InstallPlugin(PayloadString(payload,"repository"));break;
            case "plugins.enable":SetPluginEnabled(PayloadString(payload,"plugin"),true);break;
            case "plugins.disable":SetPluginEnabled(PayloadString(payload,"plugin"),false);break;
            case "plugins.update":UpdatePlugin(PayloadString(payload,"plugin"));break;
            case "plugins.switch":LoadPluginVersions(PayloadString(payload,"plugin"));break;
            case "plugins.confirmSwitch":ConfirmPluginVersion(PayloadString(payload,"revision"));break;
            case "plugins.cancelSwitch":switchingPlugin=null;break;
            case "plugins.uninstall":UninstallPlugin(PayloadString(payload,"plugin"));break;
            case "console.clear":lines.Clear();PostUi(new{type="logs",logs=Array.Empty<string>()});break;
            case "console.save":SaveLogs();break;
            case "console.cancel":taskCancellation?.Cancel();break;
            case "extensions.refresh":PostUiSnapshot();break;
            case "extensions.open":Open(LauncherPaths.ExtensionsRoot(InstallationRoot));break;
            case "extensions.execute":ExecuteExtension(PayloadString(payload,"commandId"));break;
            default:throw new InvalidDataException("页面命令尚未接入："+command);
        }
        return Task.CompletedTask;
    }

    private void RunUiOperation(Func<CancellationToken,Task> action,Action? completed=null)
        =>Run(action,()=>{completed?.Invoke();PostUiSnapshot();});

    private void SetUiTheme(string theme)
    {
        if(!LauncherTheme.TryParse(theme,out var parsed))throw new ArgumentException("主题选项无效。");
        if(string.Equals(theme?.Trim(),"light",StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("主题选项无效。");
        settings.Theme=parsed;SetTheme(settings.Theme);Save();PostUiSnapshot();
    }

    private void SetUiValue(JsonElement payload)
    {
        var scope=PayloadString(payload,"scope");var name=PayloadString(payload,"name");
        var value=payload.TryGetProperty("value",out var item)?item:default;
        if(scope=="app")
        {
            switch(name)
            {
                case "autoOpenBrowser":settings.AutoOpenBrowser=value.ValueKind==JsonValueKind.True;break;
                case "launchDestination":
                    if(value.ValueKind!=JsonValueKind.String||value.GetString() is not ("canvas" or "browser"))
                        throw new ArgumentException("启动目的地必须是画布或浏览器。");
                    settings.LaunchDestination=value.GetString()!;break;
                case "autoUpdatePlugins":
                    if(value.ValueKind is not (JsonValueKind.True or JsonValueKind.False))throw new ArgumentException("插件自动更新设置必须为布尔值。");
                    settings.AutoUpdatePlugins=value.GetBoolean();break;
                case "browserPath":settings.BrowserPath=value.ValueKind==JsonValueKind.String?value.GetString()??"":"";break;
                case "proxyAddress":settings.Network.ProxyAddress=value.ValueKind==JsonValueKind.String?value.GetString()??"":"";break;
                case "pipIndexUrl":
                    var indexUrl=value.ValueKind==JsonValueKind.String?value.GetString()?.Trim():null;
                    if(string.IsNullOrWhiteSpace(indexUrl))indexUrl="https://pypi.org/simple";
                    if(!Uri.TryCreate(indexUrl,UriKind.Absolute,out var indexUri)||indexUri.Scheme!="https")
                        throw new ArgumentException("pip 源必须为有效 HTTPS 地址。");
                    settings.Network.PipIndexUrl=indexUrl;break;
                case "gitMirrorPrefix":settings.Network.GitMirrorPrefix=value.ValueKind==JsonValueKind.String?value.GetString()??"":"";break;
                case "huggingFaceEndpoint":settings.Network.HuggingFaceEndpoint=value.ValueKind==JsonValueKind.String?value.GetString()??"":"";break;
                default:throw new ArgumentException("未知的启动器设置："+name);
            }
            Save();PostUiSnapshot();return;
        }
        if(scope!="launch")throw new ArgumentException("设置范围无效。");
        RequireProfile();var launch=Profile.Launch;
        string Text()=>value.ValueKind==JsonValueKind.String?value.GetString()??"":"";
        bool Flag()=>value.ValueKind==JsonValueKind.True;
        switch(name)
        {
            case "device":launch.Device=Text();break;
            case "vramMode":launch.VramMode=Text();break;
            case "attention":launch.Attention=Text();break;
            case "precision":launch.Precision=Text();break;
            case "previewMethod":launch.PreviewMethod=Text();break;
            case "vaePrecision":launch.VaePrecision=Text();break;
            case "unetPrecision":launch.UnetPrecision=Text();break;
            case "host":launch.Host=Text();break;
            case "port":if(!int.TryParse(Text(),out var port)||port is <1 or >65535)throw new ArgumentException("服务端口必须是 1 到 65535 之间的数字。");launch.Port=port;break;
            case "extraModelPaths":launch.ExtraModelPaths=Text();break;
            case "inputDirectory":launch.InputDirectory=Text();break;
            case "outputDirectory":launch.OutputDirectory=Text();break;
            case "tempDirectory":launch.TempDirectory=Text();break;
            case "extraArguments":launch.ExtraArguments=Text().Split(['\r','\n'],StringSplitOptions.RemoveEmptyEntries|StringSplitOptions.TrimEntries).ToList();break;
            case "disableCudaMalloc":launch.DisableCudaMalloc=Flag();break;
            case "disableSmartMemory":launch.DisableSmartMemory=Flag();break;
            case "deterministic":launch.Deterministic=Flag();break;
            case "enableCors":launch.EnableCors=Flag();break;
            case "disableCustomNodes":launch.DisableCustomNodes=Flag();break;
            default:throw new ArgumentException("未知的 ComfyUI 启动设置："+name);
        }
        Save();PostUiSnapshot();
    }

    private void ResetLaunchSettings()
    {
        RequireProfile();RequireStopped();Profile.Launch=new();Save();PostUiSnapshot();
        PostUi(new{type="launchSettingsReset",profileId=Profile.Id});
        PostUi(new{type="toast",message="已恢复默认启动参数。"});
    }

    private void ShowLaunchCommand()
    {
        RequireProfile();var profile=ModsLibrary.Attach(PrepareLauncherProfile(Profile),InstallationRoot);
        var command=string.Join(" ",new[]{profile.PythonPath}.Concat(LaunchService.BuildArguments(profile)).Select(QuoteArgument));
        PostUi(new{type="toast",message=command});
    }

    private static string QuoteArgument(string value)=>"\""+value.Replace("\"","\\\"")+"\"";

    private void OpenFolder(string folder)
    {
        if(ModsLibrary.ResolveShortcut(InstallationRoot,folder) is {} modelFolder)
        {
            ModsLibrary.Prepare(InstallationRoot);
            Open(modelFolder);
            return;
        }
        if(folder is "output" or "outputMedia")
        {
            var output = folder == "output" ? MaterialOutput.RootPath : MaterialOutput.MediaRootPath;
            Open(output);
            return;
        }
        RequireProfile();var path=folder switch
        {
            "root"=>Profile.RootPath,
            "custom_nodes"=>Path.Combine(Profile.ComfyPath,"custom_nodes"),
            "input"=>Path.Combine(Profile.ComfyPath,"input"),
            _=>throw new ArgumentException("未知的文件夹快捷方式。")
        };
        Open(path);
    }

    private void CheckEnvironment()
    {
        RequireProfile();RunUiOperation(async ct=>
        {
            uiDiagnostics=await new DiagnosticsService(runner).InspectAsync(Profile,ct);
            var failed=uiDiagnostics.Count(x=>!x.Passed);
            SetStatus(failed==0?"环境检查通过。":$"环境检查完成，发现 {failed} 项需要处理。");
            PostUi(new{type="diagnostics",items=uiDiagnostics});
        });
    }

    private void AddEnvironment()
    {
        RequireEnvironmentIdle();
        var path=PickFolder();if(string.IsNullOrWhiteSpace(path))return;
        try
        {
            RequireStopped();var found=new EnvironmentService(runner).Detect(path);
            var existing=settings.Profiles.FirstOrDefault(x=>x.ComfyPath.Equals(found.ComfyPath,StringComparison.OrdinalIgnoreCase));
            CancelListRefreshes();
            if(existing!=null)settings.ActiveProfileId=existing.Id;
            else{settings.Profiles.Add(found);settings.ActiveProfileId=found.Id;}
            uiVersions=StableCatalog.LoadCached(found);LoadPluginList(existing??found);uiPackages=[];uiDiagnostics=[];
            Save();PostUiSnapshot();Navigate("environment");
            if(existing==null)EnsureRequiredPlugin(found);
        }
        catch(Exception ex){ReportError(ex);}
    }

    private void CreateEnvironment(JsonElement payload)
    {
        var path=PayloadString(payload,"path");var name=PayloadString(payload,"name","ComfyUI 独立环境");
        var python=PayloadString(payload,"python");var git=PayloadString(payload,"git","git");var repository=PayloadString(payload,"repository","https://github.com/Comfy-Org/ComfyUI.git");
        RunUiOperation(async ct=>
        {
            RequireStopped();
            var created=await new EnvironmentService(runner,settings.Network).CreateAsync(path,name,python,git,repository,AppendLog,ct);
            CancelListRefreshes();
            settings.Profiles.Add(created);settings.ActiveProfileId=created.Id;
            uiVersions=[];uiPlugins=[];uiPackages=[];uiDiagnostics=[];
            await store.SaveAsync(settings,ct);
            if(RequiredPluginMissing(created))
                await new PluginService(runner,settings:settings.Network).EnsureRequiredPluginAsync(created,settings.Network,AppendLog,ct);
            await ReloadPluginsAfterChangeAsync(created,ct);
        },()=>Navigate("environment"));
    }

    private void SelectEnvironment(string id)
    {
        RequireEnvironmentIdle();
        var profile=settings.Profiles.FirstOrDefault(x=>x.Id==id)??throw new ArgumentException("所选环境不存在。");
        CancelListRefreshes();
        settings.ActiveProfileId=profile.Id;Save();uiVersions=StableCatalog.LoadCached(profile);LoadPluginList(profile);uiPackages=[];uiDiagnostics=[];PostUiSnapshot();
        _=ReloadLocalPluginListAsync(profile);
        _=RefreshKernelCacheAsync(CancellationToken.None,quiet:true);
    }

    private async Task ReloadLocalPluginListAsync(EnvironmentProfile profile)
    {
        try
        {
            var plugins=await new PluginService(runner,settings:settings.Network).ListAsync(profile,CancellationToken.None);
            if(closing||settings.ActiveProfileId!=profile.Id)return;
            RememberPlugins(profile,plugins);PostUiSnapshot();
        }
        catch(Exception ex) when(ex is IOException or UnauthorizedAccessException or ArgumentException)
        {
            AppendLog("读取本机插件列表失败，保留已有缓存："+ex.Message);
        }
    }

    private void SaveEnvironment(JsonElement payload)
    {
        RequireEnvironmentIdle();
        RequireProfile();RequireStopped();
        CancelListRefreshes();
        Profile.ComfyPath=PayloadString(payload,"comfyPath",Profile.ComfyPath);
        Profile.RootPath=PayloadString(payload,"rootPath",Profile.RootPath);
        Profile.PythonPath=PayloadString(payload,"pythonPath",Profile.PythonPath);
        Profile.GitPath=PayloadString(payload,"gitPath",Profile.GitPath);
        uiVersions=[];uiPlugins=[];uiPackages=[];uiDiagnostics=[];
        Save();PostUiSnapshot();
    }

    private void RemoveEnvironment()
    {
        RequireEnvironmentIdle();
        RequireProfile();RequireStopped();
        CancelListRefreshes();
        var removed=settings.ActiveProfileId;
        settings.Profiles.RemoveAll(x=>x.Id==removed);
        settings.ActiveProfileId=settings.Profiles.FirstOrDefault()?.Id;
        uiVersions=[];uiPlugins=[];uiPackages=[];Save();PostUiSnapshot();
    }

    private void RequireEnvironmentIdle()
    {
        if(!testing&&!startupVersionReady)throw new InvalidOperationException("请等待启动器完成更新检查。");
        if(loraRequests.Count>0)throw new InvalidOperationException("请等待 LoRA 资料请求完成后再切换或修改环境。");
        if(busy)throw new InvalidOperationException("请等待当前任务完成后再切换或修改环境。");
        RequireStopped();
    }

    private void RefreshPackages()
    {
        RequireProfile();RunUiOperation(async ct=>{uiPackages=await new PackageService(runner,LauncherPaths.InstallationRootFromData(dataRoot)).ListAsync(Profile,ct);});
    }

    private void InstallPackage(string package)
    {
        ChangeComponentPackage("install",package);
    }

    private void InstallLocalWheel()
    {
        RequireProfile();
        RequireEnvironmentIdle();
        var file=PickFile("Python Wheel (*.whl)|*.whl");
        if(file!=null)ChangeComponentPackage("wheel",file);
    }

    private void ExportEnvironmentSnapshot()
    {
        RequireProfile();
        RequireEnvironmentIdle();
        var profile=Profile;
        var filename=SaveFile("JSON 配置快照 (*.json)|*.json","ComfyUI-environment.json");
        if(filename==null)return;
        var snapshot=new{schemaVersion=1,createdAt=DateTimeOffset.UtcNow,environment=profile};
        File.WriteAllText(filename,JsonSerializer.Serialize(snapshot,new JsonSerializerOptions{WriteIndented=true}));
        SetStatus("已导出环境配置快照。");
    }

    private async Task TestEnvironmentMirrorAsync()
    {
        var index=settings.Network.PipIndexUrl;
        if(!Uri.TryCreate(index,UriKind.Absolute,out var uri)||uri.Scheme!=Uri.UriSchemeHttps||uri.UserInfo.Length>0)
            throw new ArgumentException("请输入有效的 HTTPS 镜像地址。");
        using var http=ComponentHttp();
        using var timeout=CancellationTokenSource.CreateLinkedTokenSource(updateLifetime.Token);
        timeout.CancelAfter(TimeSpan.FromSeconds(10));
        string message;
        try
        {
            using var response=await http.GetAsync(uri,HttpCompletionOption.ResponseHeadersRead,timeout.Token);
            message=response.IsSuccessStatusCode?"镜像源连接成功。":$"镜像源返回 HTTP {(int)response.StatusCode}。";
        }
        catch(OperationCanceledException) when(!updateLifetime.IsCancellationRequested){message="镜像源连接超时。";}
        catch(HttpRequestException){message="无法连接镜像源。";}
        if(!closing&&settings.Network.PipIndexUrl==index)SetStatus(message);
    }

    private void UninstallPackage(string package)
    {
        ChangeComponentPackage("uninstall",package);
    }

    private void InstallComfyRequirements()
    {
        RequireProfile();ChangeComponentPackage("requirements",Path.Combine(Profile.ComfyPath,"requirements.txt"));
    }

    private void InstallTorch(JsonElement payload)
    {
        Navigate("torch");PostUi(new{type="toast",message="请在 CUDA 页面选择运行时版本，启动器会安装配套的 PyTorch 依赖。"});
    }

    private CancellationTokenSource? kernelRefresh,pluginRefresh;
    private bool showKernelRefreshFailure;
    private bool switchingKernel;
    private IReadOnlyList<GitReference> KernelVersions=>uiVersions;

    private void CancelListRefreshes()
    {
        componentManager?.Invalidate();
        kernelRefresh?.Cancel();kernelRefresh=null;
        pluginRefresh?.Cancel();pluginRefresh=null;
    }

    private async Task RefreshKernelCacheAsync(CancellationToken ct,bool quiet)
    {
        if(closing||switchingKernel)return;
        var profile=settings.Profiles.FirstOrDefault(x=>x.Id==settings.ActiveProfileId);
        if(profile==null){uiVersions=[];PostUi(new{type="versions",items=KernelVersions});return;}
        if(kernelRefresh!=null){showKernelRefreshFailure|=!quiet;return;}
        using var refresh=CancellationTokenSource.CreateLinkedTokenSource(ct,updateLifetime.Token);
        kernelRefresh=refresh;showKernelRefreshFailure=!quiet;
        var source=profile with{};
        bool IsCurrent()=>!refresh.IsCancellationRequested&&settings.ActiveProfileId==source.Id;
        try
        {
            uiVersions=StableCatalog.LoadCached(source);PostUi(new{type="versions",items=KernelVersions});
            var refreshed=await StableCatalog.RefreshAsync(source,AppendLog,refresh.Token);
            if(!IsCurrent())return;
            uiVersions=refreshed;
            PostUi(new{type="versions",items=KernelVersions});
        }
        catch(OperationCanceledException) when(refresh.IsCancellationRequested){}
        catch(Exception ex)
        {
            if(!IsCurrent())return;
            if(showKernelRefreshFailure)SetStatus("刷新内核列表失败，已保留本地缓存："+ex.Message);
            AppendLog("内核版本刷新失败，保留已有缓存："+ex.Message);
        }
        finally
        {
            if(ReferenceEquals(kernelRefresh,refresh))kernelRefresh=null;
        }
    }

    private void SwitchKernel(string revision,string profileId)
    {
        RequireProfile();
        if(profileId!=Profile.Id)throw new InvalidOperationException("环境已切换，请重新选择版本。");
        var selected=StableCatalog.LoadCached(Profile).FirstOrDefault(x=>x.Name==revision)
            ??throw new InvalidDataException("目标不在当前内核正式版列表中，请先刷新列表。");
        RunUiOperation(async ct=>
        {
            RequireStopped();var source=Profile with{};
            if(source.Id!=profileId)throw new InvalidOperationException("当前环境已变更。");
            switchingKernel=true;
            kernelRefresh?.Cancel();kernelRefresh=null;
            try
            {
                await WithComponentProgressAsync("切换 ComfyUI 内核",async(progress,log)=>
                {
                    await new KernelSwitcher(runner,settings.Network).SwitchAsync(source,selected,async missing=>
                    {
                        log($"需补齐 {missing.Count} 项依赖，复用已有环境准备补丁");
                        var candidate=await new ComponentEnvironmentService(runner,InstallationRoot)
                            .PrepareKernelEnvironmentAsync(source,settings.Network,log,progress,ct);
                        using var http=ComponentHttp();
                        using var catalog=new ComponentCatalogService(runner,http);
                        _=await catalog.DetectAsync(candidate,ct);
                        await new ComponentProfileCommitter(store).CommitAsync(settings,source,candidate,ct);
                    },log,ct);
                    CancelListRefreshes();EnsureComponentContext(Profile);
                });
            }
            finally
            {
                try
                {
                    if(!closing&&settings.ActiveProfileId==source.Id)
                        uiVersions=await StableCatalog.RefreshFromCheckoutAsync(Profile,updateLifetime.Token);
                }
                catch(Exception ex){AppendLog("内核列表同步失败，已保留现有列表。"+ex.Message);}
                switchingKernel=false;
            }
        });
    }

    private async Task RefreshPluginsAsync()
    {
        if(closing||pluginRefresh!=null)return;
        if(automaticPluginWork){pluginRefreshRequested=true;return;}
        var profile=settings.Profiles.FirstOrDefault(x=>x.Id==settings.ActiveProfileId);
        if(profile==null){uiPlugins=[];PostUiSnapshot();return;}
        using var refresh=CancellationTokenSource.CreateLinkedTokenSource(updateLifetime.Token);
        pluginRefresh=refresh;
        var source=profile with{};
        try
        {
            var network=settings.Network with{};
            var plugins=await Task.Run(()=>new PluginService(runner,settings:settings.Network).RefreshListAsync(source,network,refresh.Token),refresh.Token);
            if(refresh.IsCancellationRequested||settings.ActiveProfileId!=source.Id)return;
            RememberPlugins(source,plugins);PostUiSnapshot();
        }
        catch(OperationCanceledException) when(refresh.IsCancellationRequested){}
        catch(Exception ex)
        {
            if(!refresh.IsCancellationRequested&&settings.ActiveProfileId==source.Id)
                AppendLog("刷新插件列表失败，保留已有列表："+ex.Message);
        }
        finally{if(ReferenceEquals(pluginRefresh,refresh))pluginRefresh=null;}
    }

    private async Task ReloadPluginsAfterChangeAsync(EnvironmentProfile profile,CancellationToken ct)
    {
        var plugins=await new PluginService(runner,settings:settings.Network).ListAsync(profile,ct);
        if(closing||settings.ActiveProfileId!=profile.Id)return;
        // A navigation scan started before the mutation can finish after this read.
        pluginRefresh?.Cancel();pluginRefresh=null;
        RememberPlugins(profile,plugins);
    }

    private void InstallPlugin(string repository)
    {
        RequireProfile();if(string.IsNullOrWhiteSpace(repository))throw new ArgumentException("请输入插件 Git 仓库地址。");
        RunUiOperation(async ct=>{RequireStopped();await WithPluginProgressAsync("下载并安装插件",async log=>{await new PluginService(runner,settings:settings.Network).InstallAsync(Profile,repository,settings.Network,log,ct);await ReloadPluginsAfterChangeAsync(Profile,ct);});});
    }

    private void SetPluginEnabled(string plugin,bool enabled)
    {
        RequireProfile();RunUiOperation(async ct=>
        {
            RequireStopped();var service=new PluginService(runner,settings:settings.Network);await service.SetEnabledAsync(Profile,plugin,enabled,ct);await ReloadPluginsAfterChangeAsync(Profile,ct);
        });
    }

    private void UpdatePlugin(string plugin)
    {
        RequireProfile();RunUiOperation(async ct=>
        {
            RequireStopped();await WithPluginProgressAsync("更新插件："+plugin,async log=>{var service=new PluginService(runner,settings:settings.Network);await service.UpdateAsync(Profile,plugin,log,ct);await ReloadPluginsAfterChangeAsync(Profile,ct);});
        });
    }

    private void LoadPluginVersions(string plugin)
    {
        RequireProfile();if(string.IsNullOrWhiteSpace(plugin))throw new ArgumentException("插件名称为空。");
        switchingPlugin=plugin;
        RunUiOperation(async ct=>
        {
            RequireStopped();IReadOnlyList<GitReference> versions=[];
            await WithPluginProgressAsync("检查插件版本："+plugin,async log=>{versions=await new PluginService(runner,settings:settings.Network).VersionsAsync(Profile,plugin,true,log,ct);});
            PostUi(new{type="pluginVersions",plugin,versions});
        });
    }

    private void ConfirmPluginVersion(string revision)
    {
        RequireProfile();var plugin=switchingPlugin??throw new InvalidOperationException("没有正在切换版本的插件。");
        if(string.IsNullOrWhiteSpace(revision))throw new ArgumentException("插件版本为空。");
        RunUiOperation(async ct=>
        {
            RequireStopped();await WithPluginProgressAsync("切换插件版本："+plugin,async log=>{var service=new PluginService(runner,settings:settings.Network);await service.SwitchVersionAsync(Profile,plugin,revision,log,ct);await ReloadPluginsAfterChangeAsync(Profile,ct);switchingPlugin=null;});
        });
    }

    private void UninstallPlugin(string plugin)
    {
        if(plugin.Equals(PluginService.RequiredPluginName,StringComparison.OrdinalIgnoreCase)||plugin.Equals(PluginService.RequiredPluginName+".disabled",StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("创界插件是启动器必需组件，不能卸载。");
        RequireProfile();RunUiOperation(async ct=>
        {
            RequireStopped();var service=new PluginService(runner,settings:settings.Network);await service.UninstallAsync(Profile,plugin,ct);await ReloadPluginsAfterChangeAsync(Profile,ct);
        });
    }

    private void EnsureRequiredPlugin(EnvironmentProfile profile)
    {
        if(testing||closing||launcher.Status.State!=LaunchState.Stopped)return;
        if(!RequiredPluginMissing(profile)){_=ReloadLocalPluginListAsync(profile);return;}
        RunUiOperation(async ct=>
        {
            RequireStopped();await WithPluginProgressAsync("安装必需的创界插件",async log=>{
                var service=new PluginService(runner,settings:settings.Network);
                await service.EnsureRequiredPluginAsync(profile,settings.Network,log,ct);
                await ReloadPluginsAfterChangeAsync(profile,ct);
            });
        });
    }

    private static bool RequiredPluginMissing(EnvironmentProfile profile)
    {
        var path=Path.Combine(profile.ComfyPath,"custom_nodes",PluginService.RequiredPluginName);
        return !Directory.Exists(path)&&!Directory.Exists(path+".disabled");
    }

    private void SaveLogs()
    {
        var path=SaveFile("日志文件|*.log","chuangjie-launcher.log");
        if(path==null)return;File.WriteAllLines(path,lines);PostUi(new{type="toast",message="日志已保存。"});
    }

    private void ExecuteExtension(string commandId)
    {
        var command=modules.Commands.FirstOrDefault(x=>x.Id==commandId)??throw new ArgumentException("扩展命令不存在。");
        RunUiOperation(ct=>command.Execute(Context(settings.Profiles.FirstOrDefault(x=>x.Id==settings.ActiveProfileId)),ct));
    }
}
