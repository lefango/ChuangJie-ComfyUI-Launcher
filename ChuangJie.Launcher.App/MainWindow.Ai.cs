using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private readonly CancellationTokenSource aiLifetime=new();
    private readonly SemaphoreSlim aiConfigSaveGate=new(1,1);

    private Task DispatchAiAsync(string command,JsonElement payload)=>command switch
    {
        "ai.configs.get"=>ReadAiConfigsAsync(payload),
        "ai.configs.save"=>SaveAiConfigsAsync(payload),
        "ai.models.list"=>ListAiModelsAsync(payload),
        "ai.config.test"=>TestAiConfigAsync(payload),
        "ai.chat"=>ChatAiAsync(payload),
        _=>throw new InvalidDataException("AI 命令未接入："+command)
    };

    private static string AiRequestId(JsonElement payload)
    {
        var requestId=PayloadString(payload,"requestId").Trim();
        if(requestId.Length==0)throw new ArgumentException("AI 请求缺少编号。");
        return requestId;
    }

    private void PostAiConfigs(string requestId)
    {
        var view=AiConfigPolicy.View(settings.Ai);
        PostUi(new{type="aiConfigs",requestId,ok=true,configs=view.Configs,defaultId=view.DefaultId});
    }

    private void PostAiConfigError(string requestId,string message)
        =>PostUi(new{type="aiConfigs",requestId,ok=false,error=message});

    private Task ReadAiConfigsAsync(JsonElement payload)
    {
        PostAiConfigs(AiRequestId(payload));
        return Task.CompletedTask;
    }

    private async Task SaveAiConfigsAsync(JsonElement payload)
    {
        var requestId=AiRequestId(payload);
        try
        {
            if(!payload.TryGetProperty("configs",out var configs)||configs.ValueKind!=JsonValueKind.Array)
                throw new ArgumentException("AI 配置列表格式无效。");
            var inputs=JsonSerializer.Deserialize<List<AiConfigInput>>(configs.GetRawText(),uiJson)
                ??throw new ArgumentException("AI 配置列表格式无效。");
            var defaultId=payload.TryGetProperty("defaultId",out var value)&&value.ValueKind==JsonValueKind.String?value.GetString():null;
            await aiConfigSaveGate.WaitAsync(aiLifetime.Token);
            try
            {
                var merged=AiConfigPolicy.Merge(settings.Ai,inputs,defaultId);
                var candidate=settings with { Ai=merged };
                await store.SaveAsync(candidate,aiLifetime.Token);
                settings.Ai=merged;
                PostAiConfigs(requestId);
            }
            finally { aiConfigSaveGate.Release(); }
        }
        catch(OperationCanceledException)when(aiLifetime.IsCancellationRequested){}
        catch(Exception ex){PostAiConfigError(requestId,ex.Message);}
    }

    private async Task TestAiConfigAsync(JsonElement payload)
    {
        var requestId=AiRequestId(payload);
        try
        {
            if(!payload.TryGetProperty("config",out var value)||value.ValueKind!=JsonValueKind.Object)
                throw new ArgumentException("AI 测试配置格式无效。");
            var input=JsonSerializer.Deserialize<AiConfigInput>(value.GetRawText(),uiJson)
                ??throw new ArgumentException("AI 测试配置格式无效。");
            var previous=settings.Ai.Configs.FirstOrDefault(config=>config.Id==input.Id);
            var probe=AiConfigPolicy.Materialize(input,previous);
            var timeoutSeconds=Math.Clamp(probe.Timeout,1,600);
            probe=probe with { MaxTokens=Math.Min(512,Math.Max(1,probe.MaxTokens)) };
            using var timeout=CancellationTokenSource.CreateLinkedTokenSource(aiLifetime.Token);
            timeout.CancelAfter(TimeSpan.FromSeconds(timeoutSeconds));
            using var http=AiHttp();
            var outcome=await new AiService(http).ChatAsync(probe,[new AiChatMessage("user","你好")],timeout.Token);
            PostUi(new{type="aiTestResult",requestId,ok=outcome.Ok,message=outcome.Ok?"测试成功":outcome.Error??"测试失败",elapsedMs=outcome.ElapsedMs});
        }
        catch(OperationCanceledException)when(!aiLifetime.IsCancellationRequested)
        {
            PostUi(new{type="aiTestResult",requestId,ok=false,message="请求超时",elapsedMs=0});
        }
        catch(OperationCanceledException){}
        catch(Exception ex)
        {
            PostUi(new{type="aiTestResult",requestId,ok=false,message=ex.Message,elapsedMs=0});
        }
    }

    private async Task ListAiModelsAsync(JsonElement payload)
    {
        var requestId=AiRequestId(payload);
        try
        {
            if(!payload.TryGetProperty("config",out var value)||value.ValueKind!=JsonValueKind.Object)
                throw new ArgumentException("AI 模型列表请求格式无效。");
            var input=JsonSerializer.Deserialize<AiConfigInput>(value.GetRawText(),uiJson)
                ??throw new ArgumentException("AI 模型列表请求格式无效。");
            var previous=settings.Ai.Configs.FirstOrDefault(config=>config.Id==input.Id);
            var config=AiConfigPolicy.Materialize(input,previous);
            if(string.IsNullOrWhiteSpace(input.ApiKey)&&!string.IsNullOrWhiteSpace(previous?.ApiKey)
                &&!string.Equals(AiConfigPolicy.ResolveModelsEndpoint(config.ApiBase),AiConfigPolicy.ResolveModelsEndpoint(previous.ApiBase),StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException("API 地址已更改，请填写此服务的 API 密钥后获取模型。");
            var timeoutSeconds=Math.Clamp(config.Timeout,1,600);
            using var timeout=CancellationTokenSource.CreateLinkedTokenSource(aiLifetime.Token);
            timeout.CancelAfter(TimeSpan.FromSeconds(timeoutSeconds));
            using var http=AiHttp();
            var outcome=await new AiService(http).ListModelsAsync(config,timeout.Token);
            PostUi(new{type="aiModels",requestId,ok=outcome.Ok,models=outcome.Models,error=outcome.Error??"",elapsedMs=outcome.ElapsedMs});
        }
        catch(OperationCanceledException)when(!aiLifetime.IsCancellationRequested)
        {
            PostUi(new{type="aiModels",requestId,ok=false,models=Array.Empty<string>(),error="获取模型超时，请检查服务状态后重试。",elapsedMs=0});
        }
        catch(OperationCanceledException){}
        catch(Exception ex)
        {
            PostUi(new{type="aiModels",requestId,ok=false,models=Array.Empty<string>(),error=ex.Message,elapsedMs=0});
        }
    }

    private async Task ChatAiAsync(JsonElement payload)
    {
        var requestId=AiRequestId(payload);
        long elapsed=0;
        try
        {
            var configId=PayloadString(payload,"configId").Trim();
            var config=configId.Length>0
                ?settings.Ai.Configs.FirstOrDefault(item=>item.Id==configId&&item.Enabled)
                :(settings.Ai.Configs.FirstOrDefault(item=>item.Id==settings.Ai.DefaultId&&item.Enabled)
                    ??settings.Ai.Configs.FirstOrDefault(item=>item.Enabled));
            if(config==null)throw new InvalidOperationException("请先在 AI 设置中添加并启用在线模型。");
            if(!payload.TryGetProperty("messages",out var value)||value.ValueKind!=JsonValueKind.Array)
                throw new ArgumentException("对话消息格式无效。");
            var messages=JsonSerializer.Deserialize<List<AiChatMessage>>(value.GetRawText(),uiJson)??[];
            var normalized=AiConfigPolicy.NormalizeMessages(messages);
            string? templatePrompt=null;
            if(payload.TryGetProperty("templatePrompt",out var templateValue)&&templateValue.ValueKind is not JsonValueKind.Null and not JsonValueKind.Undefined)
            {
                if(templateValue.ValueKind!=JsonValueKind.String)throw new ArgumentException("提示词模板格式无效。");
                templatePrompt=AiConfigPolicy.NormalizeTemplatePrompt(templateValue.GetString());
            }
            var timeoutSeconds=Math.Clamp(config.Timeout,1,600);
            using var timeout=CancellationTokenSource.CreateLinkedTokenSource(aiLifetime.Token);
            timeout.CancelAfter(TimeSpan.FromSeconds(timeoutSeconds));
            using var http=AiHttp();
            var watch=Stopwatch.StartNew();
            var outcome=await new AiService(http).ChatAsync(config,normalized,timeout.Token,templatePrompt);
            watch.Stop();
            elapsed=outcome.ElapsedMs>0?outcome.ElapsedMs:watch.ElapsedMilliseconds;
            PostUi(new
            {
                type="aiChatResult",requestId,ok=outcome.Ok,content=outcome.Content,
                completionTokens=outcome.CompletionTokens??0,tokensEstimated=outcome.TokensEstimated,
                elapsedMs=elapsed,error=outcome.Error??""
            });
        }
        catch(OperationCanceledException)when(!aiLifetime.IsCancellationRequested)
        {
            PostUi(new{type="aiChatResult",requestId,ok=false,content="",completionTokens=0,tokensEstimated=false,elapsedMs=elapsed,error="请求超时"});
        }
        catch(OperationCanceledException){}
        catch(Exception ex)
        {
            PostUi(new{type="aiChatResult",requestId,ok=false,content="",completionTokens=0,tokensEstimated=false,elapsedMs=elapsed,error=ex.Message});
        }
    }

    private HttpClient AiHttp()
    {
        var handler=new HttpClientHandler();
        if(!string.IsNullOrWhiteSpace(settings.Network.ProxyAddress))
        {
            handler.Proxy=new WebProxy(settings.Network.ProxyAddress);
            handler.UseProxy=true;
        }
        return new HttpClient(handler){Timeout=Timeout.InfiniteTimeSpan};
    }
}
