using System.Diagnostics;
using System.Net.Http.Headers;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ChuangJie.Launcher.Core;

public sealed record AiConfigInput
{
    public string Id { get; init; } = "";
    public string Name { get; init; } = "";
    public string ApiBase { get; init; } = "";
    public string Model { get; init; } = "";
    public string? ApiKey { get; init; }
    public int Timeout { get; init; } = 30;
    public int MaxTokens { get; init; } = 2048;
    public double Temperature { get; init; } = 0.7;
    public string SystemPrompt { get; init; } = "";
    public bool Enabled { get; init; } = true;
}

public sealed record AiConfigView(string Id,string Name,string ApiBase,string Model,int Timeout,int MaxTokens,
    double Temperature,string SystemPrompt,bool Enabled,bool ApiKeySet);

public sealed record AiSettingsView(IReadOnlyList<AiConfigView> Configs,string? DefaultId);

public sealed record AiChatOutcome(bool Ok,string Content,string? Error,int? CompletionTokens,bool TokensEstimated,long ElapsedMs);

public sealed record AiModelListOutcome(bool Ok,IReadOnlyList<string> Models,string? Error,long ElapsedMs);

public static class AiConfigPolicy
{
    public const int MaxTemplatePromptLength=20_000;

    public static AiSettingsView View(AiSettings? settings)
    {
        var configs=(settings?.Configs??[]).Select(config=>new AiConfigView(
            config.Id,config.Name,config.ApiBase,config.Model,config.Timeout,config.MaxTokens,
            config.Temperature,config.SystemPrompt,config.Enabled,!string.IsNullOrWhiteSpace(config.ApiKey))).ToArray();
        var defaultId=settings?.DefaultId;
        if(defaultId!=null&&configs.All(config=>config.Id!=defaultId))defaultId=null;
        return new(configs,defaultId);
    }

    public static AiSettings Merge(AiSettings? existing,IReadOnlyList<AiConfigInput> inputs,string? defaultId)
    {
        if(inputs.Count>50)throw new ArgumentException("在线 AI 配置最多保留 50 个。");
        var previous=(existing?.Configs??[]).ToDictionary(config=>config.Id,StringComparer.Ordinal);
        var ids=new HashSet<string>(StringComparer.Ordinal);
        var configs=new List<AiProviderConfig>(inputs.Count);
        foreach(var input in inputs)
        {
            var config=Materialize(input,previous.GetValueOrDefault((input.Id??"").Trim()));
            if(!ids.Add(config.Id))throw new ArgumentException("AI 配置标识重复。");
            configs.Add(config);
        }
        var wanted=string.IsNullOrWhiteSpace(defaultId)?null:defaultId.Trim();
        var selected=configs.FirstOrDefault(config=>config.Id==wanted&&config.Enabled)
            ??configs.FirstOrDefault(config=>config.Enabled);
        return new AiSettings{Configs=configs,DefaultId=selected?.Id};
    }

    public static AiProviderConfig Materialize(AiConfigInput input,AiProviderConfig? previous)
    {
        var id=(input.Id??"").Trim();
        if(id.Length is 0 or >64)throw new ArgumentException("AI 配置标识无效。");
        var apiKey=input.ApiKey is null?previous?.ApiKey??"":input.ApiKey.Trim();
        if(apiKey.Length>8192)throw new ArgumentException("API 密钥过长。");
        return new AiProviderConfig
        {
            Id=id,
            Name=Cut(input.Name??"",100),
            ApiBase=Cut(input.ApiBase??"",500),
            Model=Cut(input.Model??"",200),
            ApiKey=apiKey,
            Timeout=Math.Clamp(input.Timeout,1,600),
            MaxTokens=Math.Clamp(input.MaxTokens,1,1_000_000),
            Temperature=Math.Round(Math.Clamp(input.Temperature,0,2),1),
            SystemPrompt=Cut(input.SystemPrompt??"",2000),
            Enabled=input.Enabled
        };
    }

    public static string ResolveEndpoint(string apiBase)
    {
        var value=(apiBase??"").Trim();
        if(!Uri.TryCreate(value,UriKind.Absolute,out var uri)||uri.Scheme is not ("http" or "https")||string.IsNullOrWhiteSpace(uri.Host))
            throw new ArgumentException("API 地址必须是有效的 http 或 https 绝对地址。");
        if(!string.IsNullOrEmpty(uri.UserInfo))throw new ArgumentException("API 地址不能包含用户名或密码。");
        var path=uri.AbsolutePath.TrimEnd('/');
        if(path.EndsWith("/chat/completions",StringComparison.OrdinalIgnoreCase))
        {
            // Keep an explicitly complete chat-completions path unchanged.
        }
        else
        {
            path+=path.EndsWith("/v1",StringComparison.OrdinalIgnoreCase)?"/chat/completions":"/v1/chat/completions";
        }
        return new UriBuilder(uri){Path=path,Query="",Fragment=""}.Uri.AbsoluteUri;
    }

    public static string ResolveModelsEndpoint(string apiBase)
    {
        var chatEndpoint=ResolveEndpoint(apiBase);
        var uri=new Uri(chatEndpoint);
        var suffix="/chat/completions";
        return new UriBuilder(uri){Path=uri.AbsolutePath[..^suffix.Length]+"/models",Query="",Fragment=""}.Uri.AbsoluteUri;
    }

    public static IReadOnlyList<AiChatMessage> NormalizeMessages(IReadOnlyList<AiChatMessage>? messages)
    {
        if(messages is null||messages.Count is <1 or >100)throw new ArgumentException("对话消息数量必须在 1 到 100 之间。");
        var result=new List<AiChatMessage>(messages.Count);
        var total=0;
        foreach(var message in messages)
        {
            var role=(message.Role??"").Trim().ToLowerInvariant();
            if(role is not ("user" or "assistant"))throw new ArgumentException("对话消息角色无效。");
            var content=(message.Content??"").Trim();
            if(content.Length==0)throw new ArgumentException("对话消息不能为空。");
            if(content.Length>20_000)throw new ArgumentException("单条对话消息不能超过 20000 个字符。");
            total+=content.Length;
            if(total>200_000)throw new ArgumentException("对话上下文过长，请清空或缩短后再试。");
            result.Add(new(role,content));
        }
        if(result[^1].Role!="user")throw new ArgumentException("最后一条对话消息必须是用户消息。");
        return result;
    }

    public static string? NormalizeTemplatePrompt(string? prompt)
    {
        var normalized=prompt?.Trim();
        if(string.IsNullOrEmpty(normalized))return null;
        if(normalized.Length>MaxTemplatePromptLength)
            throw new ArgumentException($"提示词模板不能超过 {MaxTemplatePromptLength} 个字符。");
        return normalized;
    }

    public static int EstimateTokens(string? text)
    {
        if(string.IsNullOrEmpty(text))return 0;
        var cjk=0;var words=0;var other=0;
        for(var index=0;index<text.Length;index++)
        {
            var value=text[index];
            if(IsCjk(value))cjk++;
            else if(char.IsLetterOrDigit(value))
            {
                if(index==0||!char.IsLetterOrDigit(text[index-1]))words++;
            }
            else if(!char.IsWhiteSpace(value))other++;
        }
        return Math.Max(1,(int)Math.Round(cjk*0.65+words*0.75+other*0.25));
    }

    private static bool IsCjk(char value)
        =>value is >= '\u4e00' and <= '\u9fff' or >= '\u3400' and <= '\u4dbf' or >= '\uf900' and <= '\ufaff';

    private static string Cut(string value,int maximum)
    {
        value=value.Trim();
        if(value.Length<=maximum)return value;
        var length=maximum;
        if(length>0&&char.IsHighSurrogate(value[length-1]))length--;
        return value[..length];
    }
}

public sealed class AiService(HttpClient http)
{
    private static readonly JsonSerializerOptions Json=new(JsonSerializerDefaults.Web);

    public async Task<AiModelListOutcome> ListModelsAsync(AiProviderConfig config,CancellationToken ct)
    {
        var endpoint=AiConfigPolicy.ResolveModelsEndpoint(config.ApiBase);
        using var request=new HttpRequestMessage(HttpMethod.Get,endpoint);
        request.Headers.Accept.ParseAdd("application/json");
        if(!string.IsNullOrWhiteSpace(config.ApiKey))request.Headers.Authorization=new AuthenticationHeaderValue("Bearer",config.ApiKey.Trim());
        var watch=Stopwatch.StartNew();
        using var response=await http.SendAsync(request,HttpCompletionOption.ResponseContentRead,ct);
        var responseBody=await response.Content.ReadAsStringAsync(ct);
        watch.Stop();
        if(!response.IsSuccessStatusCode)
        {
            var detail=ReadError(responseBody);
            var error=$"HTTP {(int)response.StatusCode} {response.ReasonPhrase}".Trim();
            if(detail.Length>0)error+="："+detail;
            return new(false,[],Redact(error,config.ApiKey),watch.ElapsedMilliseconds);
        }
        try
        {
            using var document=JsonDocument.Parse(responseBody);
            if(document.RootElement.TryGetProperty("error",out var error)&&error.ValueKind is not JsonValueKind.Null and not JsonValueKind.Undefined)
                return new(false,[],Redact(ReadError(error),config.ApiKey),watch.ElapsedMilliseconds);
            if(!document.RootElement.TryGetProperty("data",out var data)||data.ValueKind!=JsonValueKind.Array)
                return new(false,[],"接口未返回有效的模型列表。",watch.ElapsedMilliseconds);
            var models=data.EnumerateArray()
                .Where(item=>item.ValueKind==JsonValueKind.Object&&item.TryGetProperty("id",out var id)&&id.ValueKind==JsonValueKind.String)
                .Select(item=>item.GetProperty("id").GetString()?.Trim()??"")
                .Where(id=>id.Length is >0 and <=200)
                .Distinct(StringComparer.Ordinal)
                .Take(500)
                .ToArray();
            return new(true,models,null,watch.ElapsedMilliseconds);
        }
        catch(JsonException)
        {
            return new(false,[],"接口返回内容不是有效的 JSON。",watch.ElapsedMilliseconds);
        }
    }

    public async Task<AiChatOutcome> ChatAsync(AiProviderConfig config,IReadOnlyList<AiChatMessage> messages,CancellationToken ct,string? templatePrompt=null)
    {
        var endpoint=AiConfigPolicy.ResolveEndpoint(config.ApiBase);
        var model=(config.Model??"").Trim();
        if(model.Length==0)throw new ArgumentException("请先填写模型名称。");
        var normalized=AiConfigPolicy.NormalizeMessages(messages);
        var configuredPrompt=config.SystemPrompt?.Trim();
        var selectedTemplate=AiConfigPolicy.NormalizeTemplatePrompt(templatePrompt);
        var requestMessages=new List<AiChatMessage>(normalized.Count+2);
        if(!string.IsNullOrEmpty(configuredPrompt))requestMessages.Add(new("system",configuredPrompt));
        if(selectedTemplate is not null)requestMessages.Add(new("system",selectedTemplate));
        requestMessages.AddRange(normalized);
        var body=JsonSerializer.Serialize(new
        {
            model,
            messages=requestMessages.Select(message=>new{role=message.Role,content=message.Content}).ToArray(),
            max_tokens=config.MaxTokens,
            temperature=config.Temperature,
            stream=false
        },Json);
        using var request=new HttpRequestMessage(HttpMethod.Post,endpoint)
        {
            Content=new StringContent(body,Encoding.UTF8,"application/json")
        };
        request.Headers.Accept.ParseAdd("application/json");
        if(!string.IsNullOrWhiteSpace(config.ApiKey))request.Headers.Authorization=new AuthenticationHeaderValue("Bearer",config.ApiKey.Trim());
        var watch=Stopwatch.StartNew();
        using var response=await http.SendAsync(request,HttpCompletionOption.ResponseContentRead,ct);
        var responseBody=await response.Content.ReadAsStringAsync(ct);
        watch.Stop();
        if(!response.IsSuccessStatusCode)
        {
            var detail=ReadError(responseBody);
            var error=$"HTTP {(int)response.StatusCode} {response.ReasonPhrase}".Trim();
            if(detail.Length>0)error+="："+detail;
            return new(false,"",Redact(error,config.ApiKey),null,false,watch.ElapsedMilliseconds);
        }
        try
        {
            using var document=JsonDocument.Parse(responseBody);
            var root=document.RootElement;
            if(root.TryGetProperty("error",out var error)&&error.ValueKind is not JsonValueKind.Null and not JsonValueKind.Undefined)
                return new(false,"",Redact(ReadError(error),config.ApiKey),null,false,watch.ElapsedMilliseconds);
            if(!root.TryGetProperty("choices",out var choices)||choices.ValueKind!=JsonValueKind.Array||choices.GetArrayLength()==0)
                return new(false,"","接口未返回 choices。",null,false,watch.ElapsedMilliseconds);
            var choice=choices[0];
            var content=choice.TryGetProperty("message",out var message)?ReadContent(message):"";
            if(content.Length==0&&choice.TryGetProperty("text",out var text)&&text.ValueKind==JsonValueKind.String)content=text.GetString()??"";
            if(content.Length==0)return new(false,"","接口未返回回复内容。",null,false,watch.ElapsedMilliseconds);
            int? tokens=null;
            if(root.TryGetProperty("usage",out var usage)&&usage.ValueKind==JsonValueKind.Object&&
                usage.TryGetProperty("completion_tokens",out var completion)&&completion.TryGetInt32(out var value)&&value>=0)
                tokens=value;
            var estimated=tokens is null;
            return new(true,content,null,tokens??AiConfigPolicy.EstimateTokens(content),estimated,watch.ElapsedMilliseconds);
        }
        catch(JsonException)
        {
            return new(false,"","接口返回内容不是有效的 JSON。",null,false,watch.ElapsedMilliseconds);
        }
    }

    private static string ReadContent(JsonElement message)
    {
        if(!message.TryGetProperty("content",out var content))return "";
        if(content.ValueKind==JsonValueKind.String)return content.GetString()??"";
        if(content.ValueKind!=JsonValueKind.Array)return "";
        var parts=new List<string>();
        foreach(var part in content.EnumerateArray())
        {
            if(part.ValueKind==JsonValueKind.String)parts.Add(part.GetString()??"");
            else if(part.ValueKind==JsonValueKind.Object&&part.TryGetProperty("text",out var text)&&text.ValueKind==JsonValueKind.String)
                parts.Add(text.GetString()??"");
        }
        return string.Concat(parts).Trim();
    }

    private static string ReadError(string body)
    {
        try
        {
            using var document=JsonDocument.Parse(body);
            var root=document.RootElement;
            if(root.TryGetProperty("error",out var error))
            {
                if(error.ValueKind==JsonValueKind.String)return Limit(error.GetString()??"");
                if(error.ValueKind==JsonValueKind.Object&&error.TryGetProperty("message",out var message)&&message.ValueKind==JsonValueKind.String)
                    return Limit(message.GetString()??"");
            }
            if(root.TryGetProperty("message",out var rootMessage)&&rootMessage.ValueKind==JsonValueKind.String)
                return Limit(rootMessage.GetString()??"");
            return "";
        }
        catch(JsonException)
        {
            return Limit(body);
        }
    }

    private static string ReadError(JsonElement error)
    {
        if(error.ValueKind==JsonValueKind.String)return Limit(error.GetString()??"");
        if(error.ValueKind==JsonValueKind.Object&&error.TryGetProperty("message",out var message)&&message.ValueKind==JsonValueKind.String)
            return Limit(message.GetString()??"");
        return "接口返回错误。";
    }

    private static string Redact(string value,string? apiKey)
    {
        if(!string.IsNullOrWhiteSpace(apiKey))value=value.Replace(apiKey.Trim(),"[已隐藏]",StringComparison.Ordinal);
        return Regex.Replace(value,@"Bearer\s+\S+","Bearer [已隐藏]",RegexOptions.IgnoreCase);
    }

    private static string Limit(string value)
    {
        value=value.Trim();
        if(value.Length>400)value=value[..400];
        return value;
    }
}
