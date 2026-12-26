using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed record LoraHttpResponse(int Status, JsonElement Body);
public sealed record LoraLibraryResult(bool Ok, string Mode, JsonElement? Result=null, string? Error=null, string? Code=null, JsonElement? Identity=null);

public interface ILoraTransport
{
    Task<bool> IsListeningAsync(EnvironmentProfile profile, CancellationToken ct);
    Task<JsonElement> LocalAsync(EnvironmentProfile profile, string operation, JsonElement body, JsonElement query, CancellationToken ct,JsonElement? expectedIdentity=null);
    Task<LoraHttpResponse> HttpAsync(EnvironmentProfile profile, string operation, JsonElement body, JsonElement query, CancellationToken ct,JsonElement? expectedIdentity=null);
}

public sealed class LoraBridgeException(string message, string code="bridge_error") : IOException(message)
{
    public string Code { get; }=code;
}

/// <summary>Reads and mutates the installed plugin's single shared store; never falls back after an online failure.</summary>
public sealed class LoraLibraryService(ILoraTransport transport)
{
    static readonly HashSet<string> Operations = new(StringComparer.Ordinal)
        {"describe","library","lora","category","covers","cover","delete-empty-category","delete-lora-file"};
    public async Task<LoraLibraryResult> ExecuteAsync(EnvironmentProfile profile, string environmentId, string operation,
        JsonElement body, JsonElement query, CancellationToken ct=default,JsonElement? expectedIdentity=null)
    {
        if(profile.Id!=environmentId)throw new InvalidDataException("环境已切换；已保留草稿，请在原环境重新操作。");
        if(!Operations.Contains(operation))throw new InvalidDataException("LoRA 操作未授权。");
        if(body.ValueKind!=JsonValueKind.Object||query.ValueKind!=JsonValueKind.Object)
            throw new InvalidDataException("LoRA 参数必须为对象。");
        JsonElement? identity=null;
        try
        {
            identity=await transport.LocalAsync(profile,"describe",body,query,ct);
            if(expectedIdentity.HasValue&&!SameIdentity(expectedIdentity.Value,identity.Value))
                return new(false,"error",Error:"资料库位置已变化；本次未写入，原环境草稿已保留。请重新选择环境并读取资料。",Code:"identity_mismatch",Identity:identity);
            if(await transport.IsListeningAsync(profile,ct))
            {
                var remote=await transport.HttpAsync(profile,"identity",body,query,ct);
                if(remote.Status!=200||!SameIdentity(identity.Value,remote.Body))
                    return new(false,"error",Error:"当前端口服务与所选环境的 LoRA 资料库不匹配，或共享服务需要升级。未写入；草稿已保留。",Code:"identity_mismatch",Identity:identity);
                if(operation=="describe")return new(true,"online",identity,Identity:identity);
                var response=await transport.HttpAsync(profile,operation,body,query,ct,remote.Body);
                if(response.Status is >=200 and <300)return new(true,"online",response.Body,Identity:identity);
                return new(false,response.Status==409?"conflict":"error",Error:Error(response.Body),Code:response.Status==409?"conflict":"http_"+response.Status,Identity:identity);
            }
            // The bridge independently proves this exact ComfyUI process is stopped under the shared lock.
            // A failed HTTP call NEVER enters this path.
            if(operation=="describe")return new(true,"offline",identity,Identity:identity);
            // Every local operation is bound, including library reads that may recover a journal.
            // The bridge must compare again under the environment lock before any write.
            var result=await transport.LocalAsync(profile,operation,body,query,ct,identity.Value);
            return new(true,"offline",result,Identity:identity);
        }
        catch(LoraBridgeException ex)
        {return new(false,ex.Code=="conflict"?"conflict":"error",Error:ex.Message,Code:ex.Code,Identity:identity);}
        catch(Exception ex)when(ex is IOException or HttpRequestException or JsonException or OperationCanceledException or UnauthorizedAccessException)
        {return new(false,"error",Error:"LoRA 操作未确认完成，草稿已保留。请刷新核对实际资料后重试："+ex.Message,Code:"connection_error",Identity:identity);}
    }
    static string Error(JsonElement body)=>body.TryGetProperty("error",out var error)&&error.ValueKind==JsonValueKind.String?error.GetString()!:"操作失败，草稿已保留。";
    internal static bool SameIdentity(JsonElement local,JsonElement remote)
    {
        foreach(var field in new[]{"comfyPath","userDirectory","userId","libraryPath"})
        {
            if(!local.TryGetProperty(field,out var a)||!remote.TryGetProperty(field,out var b)||a.ValueKind!=JsonValueKind.String||b.ValueKind!=JsonValueKind.String)return false;
            if(!string.Equals(a.GetString(),b.GetString(),field=="userId"?StringComparison.Ordinal:StringComparison.OrdinalIgnoreCase))return false;
        }
        return local.TryGetProperty("roots",out var roots)&&remote.TryGetProperty("roots",out var other)&&roots.ValueKind==JsonValueKind.Array&&other.ValueKind==JsonValueKind.Array
            &&roots.EnumerateArray().Select(x=>x.GetString()).SequenceEqual(other.EnumerateArray().Select(x=>x.GetString()),StringComparer.OrdinalIgnoreCase);
    }
}
