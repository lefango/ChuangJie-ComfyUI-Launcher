using System.Diagnostics;
using System.Net;
using System.Net.NetworkInformation;
using System.Text;
using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed class LoraLocalTransport(string bridgePath,Func<bool>? offlineAccess=null) : ILoraTransport, IDisposable
{
    const string Prefix="cj-unified-loader-test/v1/loras/";
    // A valid 200-record page may contain 32,000 Chinese note characters per record.
    const int MaximumResponse=32*1024*1024;
    readonly HttpClient http=new(new HttpClientHandler{UseProxy=false,AllowAutoRedirect=false}){Timeout=TimeSpan.FromSeconds(40)};
    internal TimeSpan ReadTimeout {get;init;}=TimeSpan.FromSeconds(25);
    internal TimeSpan WriteTimeout {get;init;}=TimeSpan.FromSeconds(120);
    internal TimeSpan HttpTimeout {get;init;}=TimeSpan.FromSeconds(45);
    static readonly JsonSerializerOptions Json=new(JsonSerializerDefaults.Web);
    internal static string Host(EnvironmentProfile p)
    {
        if(!IPAddress.TryParse(p.Launch.Host,out var address))throw new InvalidDataException("LoRA 联动要求当前环境监听本机 IP 地址。");
        if(address.Equals(IPAddress.Any))return "127.0.0.1";
        if(address.Equals(IPAddress.IPv6Any))return "::1";
        if(IPAddress.IsLoopback(address)||NetworkInterface.GetAllNetworkInterfaces().SelectMany(x=>x.GetIPProperties().UnicastAddresses).Any(x=>x.Address.Equals(address)))return address.ToString();
        throw new InvalidDataException("LoRA 资料只允许连接本机所选环境，不能连接远程主机。");
    }
    public Task<bool> IsListeningAsync(EnvironmentProfile profile,CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        _=Host(profile);
        var listening=IPGlobalProperties.GetIPGlobalProperties().GetActiveTcpListeners()
            .Any(endpoint=>endpoint.Port==profile.Launch.Port);
        return Task.FromResult(listening);
    }
    public async Task<JsonElement> LocalAsync(EnvironmentProfile profile,string operation,JsonElement body,JsonElement query,CancellationToken ct,JsonElement? expectedIdentity=null)
    {
        ct.ThrowIfCancellationRequested();
        if(!File.Exists(bridgePath))throw new LoraBridgeException("LoRA 本地服务桥接文件缺失，请重新安装启动器。");
        var info=new ProcessStartInfo(profile.PythonPath){UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=profile.ComfyPath,
            RedirectStandardInput=true,RedirectStandardOutput=true,RedirectStandardError=true,StandardInputEncoding=new UTF8Encoding(false),StandardOutputEncoding=Encoding.UTF8,StandardErrorEncoding=Encoding.UTF8};
        info.ArgumentList.Add("-B");info.ArgumentList.Add(bridgePath);
        info.Environment["PYTHONIOENCODING"]="utf-8";info.Environment["PYTHONDONTWRITEBYTECODE"]="1";
        using var child=new Process{StartInfo=info};
        child.Start();
        // Ordinary closing waits for completion. A hung child has a hard deadline;
        // the shared service's durable journal recovers interrupted file transactions.
        var output=ReadBoundedAsync(child.StandardOutput,MaximumResponse);
        var errors=ReadBoundedAsync(child.StandardError,MaximumResponse);
        var offlineAllowed=offlineAccess?.Invoke()==true;
        var request=JsonSerializer.Serialize(new{comfyPath=profile.ComfyPath,userId="default",extraModelPaths=profile.Launch.ExtraModelPaths,
            extraArguments=profile.Launch.ExtraArguments,outputDirectory=profile.Launch.OutputDirectory,port=profile.Launch.Port,host=profile.Launch.Host,operation,body,query,expectedIdentity,
            offlineProof=new{parentPid=Environment.ProcessId,state=offlineAllowed?"stopped":"unknown",launchesBlocked=offlineAllowed}},Json);
        using var deadline=new CancellationTokenSource(operation is "lora" or "model" or "category" or "prepare-folder" or "covers" or "delete-empty-category" or "delete-lora-file"?WriteTimeout:ReadTimeout);
        try
        {
            await child.StandardInput.WriteLineAsync(request.AsMemory(),deadline.Token);child.StandardInput.Close();
            await child.WaitForExitAsync(deadline.Token);
        }
        catch(OperationCanceledException)
        {
            ProcessRunner.KillOwned(child);await child.WaitForExitAsync();await Task.WhenAll(output,errors);
            throw new LoraBridgeException("本地服务超时，写入结果尚未确认，草稿已保留；请刷新触发事务恢复，核对资料及文件后重试。","timeout");
        }
        catch(IOException)
        {
            ProcessRunner.KillOwned(child);await child.WaitForExitAsync();await Task.WhenAll(output,errors);
            throw new LoraBridgeException("本地服务通信中断，写入结果尚未确认；请刷新核对资料，草稿已保留。","connection_error");
        }
        var stdout=await output;var stderr=await errors;
        var line=stdout.Split(['\r','\n'],StringSplitOptions.RemoveEmptyEntries).LastOrDefault();
        if(line==null)throw new LoraBridgeException("本地 LoRA 服务未返回结果："+stderr[..Math.Min(stderr.Length,500)]);
        using var doc=JsonDocument.Parse(line);var envelope=doc.RootElement;
        if(!envelope.TryGetProperty("ok",out var ok)||!ok.GetBoolean())
            throw new LoraBridgeException(envelope.TryGetProperty("error",out var e)?e.GetString()??"本地操作失败":"本地操作失败",
                envelope.TryGetProperty("code",out var code)?code.ToString().ToLowerInvariant():"bridge_error");
        if(child.ExitCode!=0)throw new LoraBridgeException("本地服务异常退出；请刷新核对资料，草稿已保留。");
        return envelope.GetProperty("result").Clone();
    }
    public async Task<LoraHttpResponse> HttpAsync(EnvironmentProfile profile,string operation,JsonElement body,JsonElement query,CancellationToken ct,JsonElement? expectedIdentity=null)
    {
        using var deadline=CancellationTokenSource.CreateLinkedTokenSource(ct);deadline.CancelAfter(HttpTimeout);ct=deadline.Token;
        var relative=Prefix+operation;
        HttpMethod method=operation is "identity" or "library" or "cover"?HttpMethod.Get:HttpMethod.Post;
        if(operation=="library")
        {
            var allowed=new HashSet<string>{"category","q","offset","limit","refresh"};
            relative+="?"+string.Join("&",query.EnumerateObject().Where(x=>allowed.Contains(x.Name)).Select(x=>Uri.EscapeDataString(x.Name)+"="+Uri.EscapeDataString(x.Value.ToString())));
        }
        if(operation=="cover")
        {
            var key=body.GetProperty("key").GetString()??"";
            if(!System.Text.RegularExpressions.Regex.IsMatch(key,"\\A[0-9a-f]{64}\\.png\\z"))throw new InvalidDataException("封面标识无效。");
            relative=Prefix+"covers/"+key;
        }
        using var request=new HttpRequestMessage(method,new Uri(new UriBuilder("http",Host(profile),profile.Launch.Port).Uri,relative));
        if(expectedIdentity.HasValue)request.Headers.Add("X-CJ-LoRA-Identity",Convert.ToBase64String(Encoding.UTF8.GetBytes(expectedIdentity.Value.GetRawText())));
        if(method==HttpMethod.Post)
        {
            if(operation=="covers")
            {
                var bytes=Convert.FromBase64String(body.GetProperty("data").GetString()??"");
                if(bytes.Length>2*1024*1024)throw new InvalidDataException("封面过大，请选择较小图片。");
                request.Content=new ByteArrayContent(bytes);request.Content.Headers.ContentType=new("application/octet-stream");
            }
            else request.Content=new StringContent(body.GetRawText(),Encoding.UTF8,"application/json");
        }
        using var response=await http.SendAsync(request,HttpCompletionOption.ResponseHeadersRead,ct);
        var bytesResult=await ReadBoundedAsync(await response.Content.ReadAsStreamAsync(ct),MaximumResponse,ct);
        if(operation=="cover"&&response.IsSuccessStatusCode)
            return new((int)response.StatusCode,JsonSerializer.SerializeToElement(new{data=Convert.ToBase64String(bytesResult),mime="image/png"},Json));
        using var document=JsonDocument.Parse(bytesResult);return new((int)response.StatusCode,document.RootElement.Clone());
    }
    static async Task<byte[]> ReadBoundedAsync(Stream stream,int limit,CancellationToken ct)
    {
        using var data=new MemoryStream();var buffer=new byte[65536];int count;
        while((count=await stream.ReadAsync(buffer,ct))>0){if(data.Length+count>limit)throw new IOException("LoRA 服务响应超过安全大小限制。");data.Write(buffer,0,count);}return data.ToArray();
    }
    static async Task<string> ReadBoundedAsync(StreamReader reader,int limit)
    {
        var output=new StringBuilder();var buffer=new char[8192];int count;bool exceeded=false;
        while((count=await reader.ReadAsync(buffer))>0){if(output.Length+count<=limit)output.Append(buffer,0,count);else exceeded=true;}
        if(exceeded)throw new IOException("本地 LoRA 响应超过大小限制，输入仍保留。");return output.ToString();
    }
    public void Dispose()=>http.Dispose();
}
