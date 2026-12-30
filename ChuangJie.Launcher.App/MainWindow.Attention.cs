using System.Windows;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private SageAttentionState? attentionState;
    private string? attentionIdentity;
    private long attentionRequest;
    private bool attentionLoading;
    private static string AttentionIdentity(EnvironmentProfile p)=>p.Id+"|"+p.PythonPath+"|"+p.ComfyPath;
    private object? AttentionSnapshot(EnvironmentProfile? p)
    {
        if(p==null)return null;
        var key=AttentionIdentity(p);
        if(key!=attentionIdentity)
        {
            attentionIdentity=key;attentionRequest++;attentionLoading=false;attentionState=null;
        }
        return new{profileId=p.Id,pythonPath=p.PythonPath,loading=attentionLoading,@checked=attentionState!=null,
            available=attentionState?.Available??false,version=attentionState?.Version??"",tritonVersion=attentionState?.TritonVersion??"",
            error=attentionState?.Error??"",message=attentionState?.Message??"尚未检测 SageAttention。"};
    }
    private void PostAttention(EnvironmentProfile p)
    {
        if(settings.ActiveProfileId==p.Id&&settings.Profiles.Any(x=>AttentionIdentity(x)==AttentionIdentity(p)))
            PostUi(new{type="attention",profileId=p.Id,pythonPath=p.PythonPath,state=AttentionSnapshot(p)});
    }
    private async Task CheckAttentionAsync()
    {
        var p=settings.Profiles.FirstOrDefault(x=>x.Id==settings.ActiveProfileId);
        if(p==null||closing||testing)return;
        p=p with{};_=AttentionSnapshot(p);if(attentionLoading)return;
        var key=AttentionIdentity(p);var ticket=++attentionRequest;attentionLoading=true;PostAttention(p);
        try
        {
            var result=await new SageAttentionService(runner,InstallationRoot).CheckAsync(p,updateLifetime.Token);
            if(ticket==attentionRequest&&key==attentionIdentity)attentionState=result;
        }
        catch(OperationCanceledException)when(closing||updateLifetime.IsCancellationRequested){}
        catch(Exception ex)
        {
            if(ticket==attentionRequest&&key==attentionIdentity)
                attentionState=new SageAttentionState{ProfileId=p.Id,PythonPath=p.PythonPath,Error=ex.Message,Message="SageAttention 检测失败，可重试。"};
        }
        finally{if(ticket==attentionRequest&&key==attentionIdentity){attentionLoading=false;PostAttention(p);}}
    }
    private void InstallAttention()
    {
        RequireProfile();RequireStopped();var source=Profile with{};
        RunUiOperation(async ct=>
        {
            RequireStopped();_=AttentionSnapshot(source);var ticket=++attentionRequest;
            attentionLoading=true;PostAttention(source);
            try
            {
                await WithComponentProgressAsync("安装或修复 SageAttention",async(progress,log)=>
                {
                    var result=await EnsureAttentionAsync(source,ct,progress,log);
                    if(ticket==attentionRequest&&attentionIdentity==AttentionIdentity(source))attentionState=result;
                });
            }
            catch(Exception ex)
            {
                if(ticket==attentionRequest&&attentionIdentity==AttentionIdentity(source))
                    attentionState=new SageAttentionState{ProfileId=source.Id,PythonPath=source.PythonPath,Error=ex is OperationCanceledException?"安装已取消，保留原组件。":ex.Message,Message="SageAttention 准备未完成，可重试。"};
                throw;
            }
            finally{if(ticket==attentionRequest){attentionLoading=false;PostAttention(source);}}
        });
    }
    private async Task<SageAttentionState> EnsureAttentionAsync(EnvironmentProfile source,CancellationToken ct,
        IProgress<DownloadProgress> progress,Action<string> log)
    {
        using var http=ComponentHttp();http.Timeout=TimeSpan.FromMinutes(20);
        var result=await new SageAttentionService(runner,InstallationRoot,http,nativeDownloads:true).EnsureAsync(source,settings.Network,log,progress,ct);
        if(!result.Available)throw new InvalidOperationException(string.IsNullOrWhiteSpace(result.Error)?result.Message:result.Error);
        log("SageAttention 已通过 GPU 运算检查；PyTorch 配套包和原环境配置保持原样。");
        return result;
    }
    private async Task StartComfyWithDependencyPromptAsync(EnvironmentProfile launchProfile,CancellationToken ct)
    {
        try
        {
            await launcher.StartAsync(launchProfile,settings.Network,InstallationRoot,ct);
            return;
        }
        catch(LaunchMissingDependencyException ex)
        {
            AppendLog(ex.Message);
            if(testing)throw;
            var answer=MessageBox.Show(this,
                "ComfyUI 启动失败，当前环境缺少 SageAttention / Triton 依赖。\n\n是否现在下载并安装？安装完成后会自动重新启动 ComfyUI。",
                "缺少启动依赖",MessageBoxButton.YesNo,MessageBoxImage.Question);
            if(answer!=MessageBoxResult.Yes)throw;
            _=AttentionSnapshot(launchProfile);
            SageAttentionState? prepared=null;
            await WithComponentProgressAsync("安装缺失的 SageAttention",async(progress,log)=>
            {
                prepared=await EnsureAttentionAsync(launchProfile,ct,progress,log);
                if(attentionIdentity==AttentionIdentity(launchProfile))attentionState=prepared;
                PostAttention(launchProfile);
            });
            await launcher.StartAsync(launchProfile,settings.Network,InstallationRoot,ct);
        }
    }
}
