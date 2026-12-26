using System.IO;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    readonly SemaphoreSlim loraOperationGate=new(1,1);
    readonly HashSet<string> loraRequests=new(StringComparer.Ordinal);
    private async Task MoveDroppedModelsAsync(JsonElement payload,string[] files)
    {
        if(files.Length is 0 or > 100)throw new InvalidDataException("每次请拖入 1 到 100 个模型文件。");
        var environmentId=PayloadString(payload,"environmentId");
        var scope=PayloadString(payload,"scope");
        if(!ModelLibraryService.Scopes.Contains(scope)&&scope!="lora")throw new InvalidDataException("模型库类型无效。");
        var category=payload.GetProperty("category").GetString()??"";
        var identity=payload.GetProperty("expectedIdentity").Clone();
        await loraOperationGate.WaitAsync();
        try
        {
            void Check()
            {
                RequireProfile(); RequireStopped();
                if(closing||busy||updateInstalling||Profile.Id!=environmentId)
                    throw new InvalidOperationException("当前环境已切换或正在执行任务，请稍后再试。");
            }
            Check();
            var profile=ModsLibrary.Attach(PrepareLauncherProfile(Profile),InstallationRoot);
            using var transport=new LoraLocalTransport(Path.Combine(AppContext.BaseDirectory,"bridge",
                scope=="lora"?"lora_bridge.py":"model_bridge.py"),
                ()=>!closing&&!busy&&!updateInstalling&&launcher.Status.State is LaunchState.Stopped or LaunchState.Failed);
            if(await transport.IsListeningAsync(profile,default))throw new InvalidOperationException("请停止 ComfyUI 后再移动模型。");
            var response=await transport.LocalAsync(profile,"prepare-folder",JsonSerializer.SerializeToElement(new{category}),
                JsonSerializer.SerializeToElement(new{scope}),default,identity);
            var parts=response.GetProperty("parts").EnumerateArray().Select(x=>x.GetString()!).ToArray();
            using var lease=await LoraEnvironmentLease.AcquireAsync(profile.ComfyPath);
            Check();
            if(await transport.IsListeningAsync(profile,default))throw new InvalidOperationException("请停止 ComfyUI 后再移动模型。");
            int moved=0;
            var failures=new List<string>();
            foreach(var file in files)
            {
                Check();
                try { await Task.Run(()=>ModelFileMover.Move(InstallationRoot,scope,parts,file)); moved++; }
                catch(Exception ex){failures.Add(Path.GetFileName(file)+" · "+ex.Message);}
            }
            PostUi(new{type="toast",message=$"已移动 {moved}/{files.Length} 个文件。"+string.Join("，",failures.Take(3))});
            if(moved>0)PostUi(new{type="models.moved",scope,environmentId,category});
        }
        finally {loraOperationGate.Release();}
    }

    private async Task DispatchLoraAsync(JsonElement payload)
    {
        var requestId=PayloadString(payload,"requestId");
        var environmentId=PayloadString(payload,"environmentId");
        var operation=PayloadString(payload,"operation");
        var scope=payload.TryGetProperty("scope",out var scopeValue)&&scopeValue.ValueKind==JsonValueKind.String
            ?scopeValue.GetString()??"lora":"lora";
        if(closing)return;
        if(string.IsNullOrWhiteSpace(requestId)||requestId.Length>128)throw new InvalidDataException("LoRA 请求标识无效。");
        if(!loraRequests.Add(requestId))return;
        var locked=false;
        try
        {
            if(scope!="lora"&&!ModelLibraryService.Scopes.Contains(scope))throw new InvalidDataException("模型库类型无效。");
            RequireProfile();
            var profile=Profile with{Launch=Profile.Launch with{ExtraArguments=[..Profile.Launch.ExtraArguments]}};
            await loraOperationGate.WaitAsync();locked=true;
            if(closing)return;
            RequireProfile();
            if(Profile.Id!=environmentId||JsonSerializer.Serialize(profile)!=JsonSerializer.Serialize(Profile))
                throw new InvalidDataException("环境配置已切换或修改；未执行此操作，请返回原环境恢复草稿。");
            profile=ModsLibrary.Attach(PrepareLauncherProfile(profile),InstallationRoot);
            var body=payload.TryGetProperty("body",out var b)?b.Clone():JsonSerializer.SerializeToElement(new{});
            var query=payload.TryGetProperty("query",out var q)?q.Clone():JsonSerializer.SerializeToElement(new{});
            JsonElement? expectedIdentity=payload.TryGetProperty("expectedIdentity",out var expected)&&expected.ValueKind==JsonValueKind.Object?expected.Clone():null;
            if((operation is "lora" or "model" or "category" or "delete-empty-category" or "delete-lora-file")
                || (scope!="lora"&&operation=="covers"))
            {
                if(expectedIdentity==null)throw new InvalidDataException("请先读取当前资料库，再保存资料；草稿仍保留。");
                if(busy||updateInstalling)throw new InvalidDataException("启动器正在执行环境或更新任务，请保留草稿，待任务完成后重试。");
                if(!payload.TryGetProperty("confirmed",out var confirmed)||confirmed.ValueKind!=JsonValueKind.True)
                    throw new InvalidDataException("请先确认本次资料及本地目录变更。");
                if(launcher.Status.State is LaunchState.Starting or LaunchState.Stopping)
                    throw new InvalidDataException("ComfyUI 正在启动或停止，请保留草稿并等待完成后重试。");
            }
            using var transport=new LoraLocalTransport(Path.Combine(AppContext.BaseDirectory,"bridge",scope=="lora"?"lora_bridge.py":"model_bridge.py"),
                ()=>!closing&&!busy&&!updateInstalling&&loraOperationGate.CurrentCount==0&&launcher.Status.State is LaunchState.Stopped or LaunchState.Failed);
            var result=scope=="lora"
                ?await new LoraLibraryService(transport).ExecuteAsync(profile,environmentId,operation,body,query,expectedIdentity:expectedIdentity)
                :await new ModelLibraryService(transport).ExecuteAsync(profile,environmentId,scope,operation,body,query,expectedIdentity:expectedIdentity);
            if(scope!="lora" && operation=="library" && result.Ok && result.Result is JsonElement library
                && library.TryGetProperty("missingFolders",out var missing) && missing.ValueKind==JsonValueKind.True
                && !busy && !updateInstalling && launcher.Status.State==LaunchState.Stopped
                && !await transport.IsListeningAsync(profile,default))
            {
                try
                {
                    await transport.LocalAsync(profile,"prepare-folder",JsonSerializer.SerializeToElement(new{}),
                        JsonSerializer.SerializeToElement(new{scope}),default,result.Identity);
                }
                catch(Exception ex){SetStatus("模型列表已读取，未补齐共享分类目录。"+ex.Message);}
            }
            if(!closing)PostUi(new{type=scope=="lora"?"lora.result":"model.result",requestId,environmentId,scope,ok=result.Ok,result=result.Result,error=result.Error,code=result.Code,mode=result.Mode,identity=result.Identity});
        }
        catch(Exception ex)
        {
            if(!closing)PostUi(new{type=scope=="lora"?"lora.result":"model.result",requestId,environmentId,scope,ok=false,error=ex.Message,code="request_error",mode="error"});
        }
        finally
        {
            loraRequests.Remove(requestId);
            if(locked)loraOperationGate.Release();
        }
    }
}
