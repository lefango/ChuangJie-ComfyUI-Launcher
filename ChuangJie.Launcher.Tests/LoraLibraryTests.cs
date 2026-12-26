using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class LoraLibraryTests
{
    public static IEnumerable<TestCase> Cases =>
    [new("LoRA bridge command supports bounded metadata and cover payloads", Command),
     new("LoRA service refuses wrong environment before transport", WrongEnvironment),
     new("LoRA service preserves conflict without retry or offline fallback", Conflict),
     new("LoRA service reads offline library through installed shared service", Offline),
     new("LoRA service rejects identity mismatch at occupied port", WrongIdentity),
     new("LoRA interrupted online write never falls back to offline writes", Interrupted),
     new("LoRA extra payload budget does not permit oversized unrelated UI commands", Limits),
     new("LoRA transport resolves wildcard and loopback without remote access", LocalHosts),
     new("LoRA rejects every changed draft identity before selecting online or offline", ChangedDraftIdentity),
     new("LoRA matching draft identity permits online and offline writes", MatchingDraftIdentity),
     new("LoRA forwards full remote instance identity on every subsequent operation", BoundRemoteIdentity),
     new("LoRA online identity and write failures never retry or fall back offline", OnlineFailures),
     new("LoRA replaced server conflict never retries or falls back offline", ReplacedServer),
     new("LoRA failed local describe cannot proceed to HTTP or mutation", FailedDescribe),
     new("LoRA offline calls bind the exact described identity including recovery reads", OfflineIdentityBinding),
     new("LoRA delete conflicts and disconnects never retry or fall back offline", DeleteFailures)];

    static JsonElement J(string text) => JsonDocument.Parse(text).RootElement.Clone();
    // Fake service tests require only an identity string, not an on-disk environment.
    static EnvironmentProfile Profile() => new() { Id="one", ComfyPath=Path.Combine(Path.GetTempPath(),"cj-lora-service-fixture","ComfyUI"), PythonPath="python", Launch=new(){Port=18188} };
    static Task Command()
    {
        var payload=JsonSerializer.Serialize(new{command="lora.request",payload=new{requestId="one",environmentId="one",operation="lora",body=new{notes=new string('字',32000)}}});
        Test.Equal("lora.request",LauncherUiMessageParser.Parse(payload).Command);
        return Task.CompletedTask;
    }
    static async Task WrongEnvironment()
    {
        var bridge=new Fake(); var service=new LoraLibraryService(bridge);
        await Test.ThrowsAsync<InvalidDataException>(()=>service.ExecuteAsync(Profile(),"other","library",J("{}"),J("{}")));
        Test.Equal(0,bridge.LocalCalls);
    }
    static async Task Conflict()
    {
        var bridge=new Fake{Online=true,Status=409};var service=new LoraLibraryService(bridge);
        var result=await service.ExecuteAsync(Profile(),"one","lora",J("{\"file\":\"a.safetensors\",\"revision\":1}"),J("{}"));
        Test.True(!result.Ok);Test.Equal("conflict",result.Mode);Test.Equal(1,bridge.OnlineWrites);Test.Equal(0,bridge.LocalWrites);
    }
    static async Task Offline()
    {
        var bridge=new Fake();var service=new LoraLibraryService(bridge);
        var result=await service.ExecuteAsync(Profile(),"one","library",J("{}"),J("{}"));
        Test.True(result.Ok);Test.Equal("offline",result.Mode);Test.Equal(2,bridge.LocalCalls);
    }
    static async Task WrongIdentity()
    {
        var bridge=new Fake{Online=true,Mismatch=true};var service=new LoraLibraryService(bridge);
        var result=await service.ExecuteAsync(Profile(),"one","category",J("{\"name\":\"cat\",\"revision\":0}"),J("{}"));
        Test.True(!result.Ok);Test.Equal(0,bridge.OnlineWrites);Test.Equal(0,bridge.LocalWrites);
    }
    static async Task Interrupted()
    {
        var bridge=new Fake{Online=true,Interrupt=true};var service=new LoraLibraryService(bridge);
        var result=await service.ExecuteAsync(Profile(),"one","category",J("{\"id\":\"stable-client-id\",\"name\":\"cat\",\"revision\":0}"),J("{}"));
        Test.True(!result.Ok);Test.Equal("error",result.Mode);Test.Equal(1,bridge.OnlineWrites);Test.Equal(0,bridge.LocalWrites);
    }
    static async Task Limits()
    {
        await Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>LauncherUiMessageParser.Parse(JsonSerializer.Serialize(new{command="settings.setValue",payload=new{value=new string('x',17000)}}))));
        await Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>LauncherUiMessageParser.Parse(JsonSerializer.Serialize(new{command="lora.request",payload=new{data=new string('x',LauncherUiMessageParser.MaxLoraMessageLength)}}))));
    }
    static async Task LocalHosts()
    {
        var p=Profile();p.Launch.Host="0.0.0.0";Test.Equal("127.0.0.1",LoraLocalTransport.Host(p));
        p.Launch.Host="::";Test.Equal("::1",LoraLocalTransport.Host(p));
        p.Launch.Host="127.0.0.2";Test.Equal("127.0.0.2",LoraLocalTransport.Host(p));
        p.Launch.Host="203.0.113.17";await Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>LoraLocalTransport.Host(p)));
    }
    static async Task ChangedDraftIdentity()
    {
        foreach(var online in new[]{false,true})
        foreach(var operation in new[]{"lora","delete-empty-category","delete-lora-file"})
        foreach(var field in new[]{"comfyPath","userDirectory","userId","libraryPath","roots"})
        {
            var changed=JsonSerializer.Deserialize<Dictionary<string,JsonElement>>(Fake.Identity.GetRawText())!;
            changed[field]=field=="roots"?J("[\"other-root\"]"):J("\"other\"");
            var bridge=new Fake{Online=online};
            var result=await new LoraLibraryService(bridge).ExecuteAsync(Profile(),"one",operation,J("{}"),J("{}"),
                expectedIdentity:JsonSerializer.SerializeToElement(changed));
            Test.True(!result.Ok,field);Test.Equal("identity_mismatch",result.Code);
            Test.Equal(1,bridge.LocalCalls);Test.Equal(0,bridge.ListeningCalls);Test.Equal(0,bridge.HttpCalls);
            Test.Equal(0,bridge.LocalWrites);
        }
    }
    static async Task MatchingDraftIdentity()
    {
        foreach(var online in new[]{false,true})
        {
            var bridge=new Fake{Online=online};
            var result=await new LoraLibraryService(bridge).ExecuteAsync(Profile(),"one","category",J("{}"),J("{}"),expectedIdentity:Fake.Identity);
            Test.True(result.Ok);Test.Equal(online?"online":"offline",result.Mode);
            Test.Equal(online?1:0,bridge.OnlineWrites);Test.Equal(online?0:1,bridge.LocalWrites);
        }
    }
    static async Task BoundRemoteIdentity()
    {
        foreach(var operation in new[]{"library","lora","category","covers","cover","delete-empty-category","delete-lora-file"})
        {
            var bridge=new Fake{Online=true};
            var result=await new LoraLibraryService(bridge).ExecuteAsync(Profile(),"one",operation,J("{}"),J("{}"),expectedIdentity:Fake.Identity);
            Test.True(result.Ok,operation);Test.Equal(2,bridge.HttpCalls);
            Test.True(bridge.ProbeIdentity==null,"Identity discovery must not reuse a stale instance header");
            Test.True(bridge.SentIdentity.HasValue,"Missing bound identity for "+operation);
            Test.Equal(Fake.RemoteIdentity.GetRawText(),bridge.SentIdentity!.Value.GetRawText());
            Test.Equal("instance-A",bridge.SentIdentity.Value.GetProperty("instanceId").GetString());
            Test.Equal(1,bridge.LocalCalls);Test.Equal(0,bridge.LocalWrites);
        }
    }
    static async Task OnlineFailures()
    {
        foreach(var atIdentity in new[]{false,true})
        foreach(var failure in new Exception[]{new OperationCanceledException("deadline"),new HttpRequestException("connection reset"),
            new IOException("truncated response"),new JsonException("invalid response")})
        {
            var bridge=new Fake{Online=true,IdentityFailure=atIdentity?failure:null,OperationFailure=atIdentity?null:failure};
            var result=await new LoraLibraryService(bridge).ExecuteAsync(Profile(),"one","lora",J("{}"),J("{}"));
            Test.True(!result.Ok);Test.Equal("error",result.Mode);Test.Equal("connection_error",result.Code);
            Test.Equal(1,bridge.LocalCalls);Test.Equal(0,bridge.LocalWrites);Test.Equal(atIdentity?1:2,bridge.HttpCalls);
            Test.Equal(atIdentity?0:1,bridge.OnlineWrites);
        }
        foreach(var status in new[]{403,404,500,503})
        foreach(var atIdentity in new[]{false,true})
        {
            var bridge=new Fake{Online=true,IdentityStatus=atIdentity?status:200,Status=atIdentity?200:status};
            var result=await new LoraLibraryService(bridge).ExecuteAsync(Profile(),"one","category",J("{}"),J("{}"));
            Test.True(!result.Ok);Test.Equal(1,bridge.LocalCalls);Test.Equal(0,bridge.LocalWrites);
            Test.Equal(atIdentity?1:2,bridge.HttpCalls);Test.Equal(atIdentity?0:1,bridge.OnlineWrites);
        }
    }
    static async Task ReplacedServer()
    {
        var bridge=new Fake{Online=true,Status=409};
        var result=await new LoraLibraryService(bridge).ExecuteAsync(Profile(),"one","lora",J("{}"),J("{}"));
        Test.True(!result.Ok);Test.Equal("conflict",result.Code);
        Test.Equal("instance-A",bridge.SentIdentity!.Value.GetProperty("instanceId").GetString());
        Test.Equal(2,bridge.HttpCalls);Test.Equal(1,bridge.OnlineWrites);Test.Equal(1,bridge.LocalCalls);Test.Equal(0,bridge.LocalWrites);
    }
    static async Task FailedDescribe()
    {
        var bridge=new Fake{Online=true,DescribeFailure=new LoraBridgeException("describe timed out","timeout")};
        var result=await new LoraLibraryService(bridge).ExecuteAsync(Profile(),"one","lora",J("{}"),J("{}"));
        Test.True(!result.Ok);Test.Equal("timeout",result.Code);Test.Equal(1,bridge.LocalCalls);
        Test.Equal(0,bridge.ListeningCalls);Test.Equal(0,bridge.HttpCalls);Test.Equal(0,bridge.LocalWrites);
    }
    static async Task OfflineIdentityBinding()
    {
        foreach(var operation in new[]{"library","lora","category","covers","cover","delete-empty-category","delete-lora-file"})
        {
            var bridge=new Fake();
            var result=await new LoraLibraryService(bridge).ExecuteAsync(Profile(),"one",operation,J("{}"),J("{}"));
            Test.True(result.Ok,operation);Test.Equal(2,bridge.LocalCalls);
            Test.True(bridge.LocalProbeIdentity==null,"Discovery must be unbound");
            Test.True(bridge.LocalIdentity.HasValue,"Offline operation missing described identity: "+operation);
            Test.Equal(Fake.Identity.GetRawText(),bridge.LocalIdentity!.Value.GetRawText());
            Test.Equal(0,bridge.HttpCalls);
        }
    }
    static async Task DeleteFailures()
    {
        foreach(var operation in new[]{"delete-empty-category","delete-lora-file"})
        foreach(var failure in new[]{"conflict","disconnect","forbidden","missing"})
        {
            var bridge=new Fake{Online=true,Status=failure=="conflict"?409:failure=="forbidden"?403:failure=="missing"?404:200,
                OperationFailure=failure=="disconnect"?new HttpRequestException("response lost"):null};
            var result=await new LoraLibraryService(bridge).ExecuteAsync(Profile(),"one",operation,
                J("{\"file\":\"saved/model.safetensors\",\"id\":\"saved-category\",\"revision\":3}"),J("{}"),expectedIdentity:Fake.Identity);
            Test.True(!result.Ok,operation+":"+failure);
            Test.Equal(failure=="conflict"?"conflict":failure=="disconnect"?"connection_error":failure=="forbidden"?"http_403":"http_404",result.Code);
            Test.Equal(1,bridge.OnlineWrites);Test.Equal(0,bridge.LocalWrites);Test.Equal(1,bridge.LocalCalls);Test.Equal(2,bridge.HttpCalls);
        }
    }
    sealed class Fake : ILoraTransport
    {
        public bool Online, Mismatch,Interrupt;
        public int Status=200,IdentityStatus=200,LocalCalls,LocalWrites,OnlineWrites,ListeningCalls,HttpCalls;
        public Exception? IdentityFailure,OperationFailure,DescribeFailure;
        public JsonElement? SentIdentity,ProbeIdentity,LocalIdentity,LocalProbeIdentity;
        public Task<bool> IsListeningAsync(EnvironmentProfile profile,CancellationToken ct){ListeningCalls++;return Task.FromResult(Online);}
        public static JsonElement Identity=>J("{\"comfyPath\":\"fixture\",\"userDirectory\":\"user\",\"userId\":\"default\",\"libraryPath\":\"library\",\"roots\":[\"loras\"]}");
        public static JsonElement RemoteIdentity=>J(Identity.GetRawText()[..^1]+",\"instanceId\":\"instance-A\",\"extension\":\"完整身份\"}");
        public Task<JsonElement> LocalAsync(EnvironmentProfile profile,string operation,JsonElement body,JsonElement query,CancellationToken ct,JsonElement? expectedIdentity=null)
        {
            LocalCalls++;
            if(operation=="describe")LocalProbeIdentity=expectedIdentity;else LocalIdentity=expectedIdentity;
            if(operation=="describe"&&DescribeFailure!=null)throw DescribeFailure;
            if(operation is "lora" or "category" or "covers" or "delete-empty-category" or "delete-lora-file")LocalWrites++;
            return Task.FromResult(operation=="describe"?Identity:J("{\"items\":[],\"categories\":[],\"total\":0}"));
        }
        public Task<LoraHttpResponse> HttpAsync(EnvironmentProfile profile,string operation,JsonElement body,JsonElement query,CancellationToken ct,JsonElement? expectedIdentity=null)
        {
            HttpCalls++;
            if(operation=="identity")
            {
                ProbeIdentity=expectedIdentity;
                if(IdentityFailure!=null)throw IdentityFailure;
                return Task.FromResult(new LoraHttpResponse(IdentityStatus,Mismatch?J("{\"comfyPath\":\"wrong\"}"):RemoteIdentity));
            }
            SentIdentity=expectedIdentity;
            if(operation is "lora" or "category" or "covers" or "delete-empty-category" or "delete-lora-file")OnlineWrites++;
            if(OperationFailure!=null)throw OperationFailure;
            if(Interrupt)throw new HttpRequestException("response lost");
            return Task.FromResult(new LoraHttpResponse(Status,Status==409?J("{\"error\":\"revision conflict\"}"):J("{\"items\":[]}")));
        }
    }
}
