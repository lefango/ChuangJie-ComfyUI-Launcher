using System.Text.Json;

namespace ChuangJie.Launcher.Core;

/// <summary>Local-only model metadata and registered-root moves.
/// The installed model API has no process-bound identity, so writes never
/// fall back to an HTTP server; all model operations use the offline bridge.</summary>
public sealed class ModelLibraryService(ILoraTransport transport)
{
    public static readonly IReadOnlySet<string> Scopes =
        new HashSet<string>(new[]{"model","clip","vae"},StringComparer.Ordinal);
    static readonly HashSet<string> Operations = new(StringComparer.Ordinal)
        {"describe","library","model","category","covers","cover"};
    static readonly HashSet<string> Writes = new(StringComparer.Ordinal)
        {"model","category","covers"};

    public async Task<LoraLibraryResult> ExecuteAsync(EnvironmentProfile profile,string environmentId,
        string scope,string operation,JsonElement body,JsonElement query,CancellationToken ct=default,
        JsonElement? expectedIdentity=null)
    {
        if(profile.Id!=environmentId)throw new InvalidDataException("环境已切换；已保留草稿，请在原环境重新操作。");
        if(!Scopes.Contains(scope))throw new InvalidDataException("模型库类型未授权。");
        if(!Operations.Contains(operation))throw new InvalidDataException("模型操作未授权。");
        if(body.ValueKind!=JsonValueKind.Object||query.ValueKind!=JsonValueKind.Object)
            throw new InvalidDataException("模型参数必须为对象。");
        if(Writes.Contains(operation)&&!expectedIdentity.HasValue)
            throw new InvalidDataException("请先读取当前模型资料库，再保存资料。");
        JsonElement? identity=null;
        try
        {
            var scopedQuery=WithScope(query,scope);
            identity=await transport.LocalAsync(profile,"describe",body,scopedQuery,ct);
            if(!identity.Value.TryGetProperty("scope",out var reportedScope)||reportedScope.ValueKind!=JsonValueKind.String||reportedScope.GetString()!=scope||
                (expectedIdentity.HasValue&&!SameIdentity(expectedIdentity.Value,identity.Value)))
                return new(false,"error",Error:"模型资料库位置或类型已变化；本次未写入，原环境草稿已保留。请重新选择环境并读取资料。",Code:"identity_mismatch",Identity:identity);
            if(operation=="describe")return new(true,"offline",identity,Identity:identity);
            if(Writes.Contains(operation)&&await transport.IsListeningAsync(profile,ct))
                return new(false,"error",Error:"所选 ComfyUI 正在运行。请先停止环境，再创建分类、修改资料或移动模型文件；当前页面仍可只读浏览。",Code:"server_running",Identity:identity);
            var result=await transport.LocalAsync(profile,operation,body,scopedQuery,ct,identity.Value);
            return new(true,"offline",result,Identity:identity);
        }
        catch(LoraBridgeException ex)
        {return new(false,ex.Code=="conflict"?"conflict":"error",Error:ex.Message,Code:ex.Code,Identity:identity);}
        catch(Exception ex)when(ex is IOException or HttpRequestException or JsonException or OperationCanceledException or UnauthorizedAccessException)
        {return new(false,"error",Error:"模型操作未确认完成，草稿已保留。请刷新核对实际资料后重试："+ex.Message,Code:"connection_error",Identity:identity);}
    }

    static JsonElement WithScope(JsonElement query,string scope)
    {
        var values=query.EnumerateObject().ToDictionary(x=>x.Name,x=>x.Value.Clone(),StringComparer.Ordinal);
        values["scope"]=JsonSerializer.SerializeToElement(scope);
        return JsonSerializer.SerializeToElement(values);
    }

    internal static bool SameIdentity(JsonElement local,JsonElement remote)
    {
        foreach(var field in new[]{"scope","comfyPath","userDirectory","userId","libraryPath"})
        {
            if(!local.TryGetProperty(field,out var a)||!remote.TryGetProperty(field,out var b)||a.ValueKind!=JsonValueKind.String||b.ValueKind!=JsonValueKind.String)return false;
            if(!string.Equals(a.GetString(),b.GetString(),field=="userId"||field=="scope"?StringComparison.Ordinal:StringComparison.OrdinalIgnoreCase))return false;
        }
        return local.TryGetProperty("roots",out var roots)&&remote.TryGetProperty("roots",out var other)
            &&roots.ValueKind==JsonValueKind.Array&&other.ValueKind==JsonValueKind.Array
            &&roots.EnumerateArray().Select(x=>x.GetString()).SequenceEqual(other.EnumerateArray().Select(x=>x.GetString()),StringComparer.OrdinalIgnoreCase);
    }
}
