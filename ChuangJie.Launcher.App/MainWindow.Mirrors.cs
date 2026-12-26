using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    bool testingMirrors,savingMirrors;
    private async Task SaveMirrorAsync(JsonElement payload)
    {
        var id=PayloadString(payload,"id");
        var choice=PayloadString(payload,"choice");
        if(!MirrorRoutes.Catalog.TryGetValue(id,out var sources) ||
            (choice is not ("auto" or "official") && !sources.Any(x=>x.Key==choice) && !MirrorRoutes.Valid(choice)))
            throw new ArgumentException("请使用不含凭据、查询参数或片段的 HTTPS 镜像地址。");
        if(savingMirrors)throw new InvalidOperationException("正在保存镜像配置。");
        var previous=settings.Network.Mirrors;
        savingMirrors=true;
        try
        {
            settings.Network.Mirrors=new(previous??[]){[id]=choice};
            await store.SaveAsync(settings);
        }
        catch{settings.Network.Mirrors=previous;throw;}
        finally{savingMirrors=false;}
        PostUiSnapshot();
        PostUi(new{type="toast",message="镜像设置已保存"});
    }
    private async Task TestMirrorsAsync(JsonElement payload)
    {
        if(testingMirrors)return;
        testingMirrors=true;
        try
        {
            var ids=payload.GetProperty("ids").EnumerateArray().Select(x=>x.GetString()!)
                .Distinct().Where(MirrorRoutes.Catalog.ContainsKey).ToArray();
            var network=settings.Network with{};
            var samples=await Task.WhenAll(ids.Select(async id=>new{id,values=await MirrorRoutes.TestAsync(network,id,true,updateLifetime.Token)}));
            PostUi(new{type="mirrorResults",samples});
        }
        finally{testingMirrors=false;PostUi(new{type="mirrorDone"});}
    }
}
