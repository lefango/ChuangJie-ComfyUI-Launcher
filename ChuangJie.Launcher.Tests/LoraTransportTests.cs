using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

// Fake bridge IO tests and real bridge/service tests use unique temporary copies.
// All sockets bind OS-assigned loopback ports; installed data is never loaded.
public static class LoraTransportTests
{
    static readonly TimeSpan TestBudget=TimeSpan.FromSeconds(12);
    static JsonElement J(string value)=>JsonSerializer.Deserialize<JsonElement>(value);
    public static IEnumerable<TestCase> Cases =>
    [new("LoRA listener discovery returns stopped ports without TCP refusal delay", StoppedPortDiscovery),
     new("LoRA listener discovery detects loopback wildcard and IPv6 listeners", ActivePortDiscovery),
     new("LoRA listener discovery validates local host and caller cancellation", DiscoveryBoundaries),
     new("LoRA category create and delete latency through production offline service", CategoryLatency),
     new("LoRA real HTTP transmits complete UTF8 identity header for every operation", HttpIdentityHeader),
     new("LoRA real HTTP replaced instance rejects write without offline fallback", ReplacedInstance),
     new("LoRA real HTTP stalled identity body times out without offline fallback", ()=>StalledHttp(true)),
     new("LoRA real HTTP stalled mutation body times out without offline fallback", ()=>StalledHttp(false)),
     new("LoRA real HTTP caller cancellation interrupts body IO without offline fallback", CallerCancellation),
     new("LoRA real local read hang is bounded and child is reaped", LocalReadTimeout),
     new("LoRA real local blocked stdin is included in read deadline", LocalStdinTimeout),
     new("LoRA real local blocked stdin is included in write deadline", LocalWriteStdinTimeout),
     new("LoRA real local write deadlines preserve uncertain transaction evidence", LocalWriteTimeout),
     new("LoRA real local ordinary cancellation allows an active write to complete", LocalWriteCancellation),
     new("LoRA real local successful request carries stopped proof and completes", LocalSuccess),
     new("LoRA production Python lock blocks dotnet lease until release", PythonBlocksDotnetLease),
     new("LoRA dotnet lease blocks production Python lock until release", DotnetBlocksPythonLease),
     new("LoRA production bridge and shared Service roundtrip from CSharp isolated copy", RealBridgeRoundTrip),
     new("LoRA production bridge rejects stale roots before writes and library recovery", RealBridgeIdentityDrift),
     new("LoRA delete local deadline allows writes longer than read budget", DeleteWriteBudget),
     new("LoRA delete production bridge removes managed models attachments and empty categories", RealDeleteRoundTrip),
     new("LoRA delete production bridge preserves shared files and refuses missing proof or held lock", RealDeleteBoundaries)];

    static async Task StoppedPortDiscovery()
    {
        using var fixture=new RealServiceFixture(requireComfy:false);
        using var transport=fixture.Transport();
        var watch=Stopwatch.StartNew();
        Test.True(!await transport.IsListeningAsync(fixture.Profile,default));
        Test.True(watch.Elapsed<TimeSpan.FromMilliseconds(500),$"Stopped port discovery took {watch.Elapsed.TotalMilliseconds:F0} ms");
    }

    static async Task ActivePortDiscovery()
    {
        using var fixture=new RealServiceFixture(requireComfy:false);
        using var transport=fixture.Transport();
        var addresses=new List<IPAddress>{IPAddress.Loopback,IPAddress.Any};
        if(Socket.OSSupportsIPv6){addresses.Add(IPAddress.IPv6Loopback);addresses.Add(IPAddress.IPv6Any);}
        foreach(var address in addresses)
        {
            var listener=new TcpListener(address,0);listener.Start();
            try
            {
                fixture.Profile.Launch.Host=address.ToString();
                fixture.Profile.Launch.Port=((IPEndPoint)listener.LocalEndpoint).Port;
                Test.True(await transport.IsListeningAsync(fixture.Profile,default),$"Missed listener on {address}");
                Test.True(!listener.Pending(),"Discovery must not open a TCP connection");
            }
            finally{listener.Stop();}
            Test.True(!await transport.IsListeningAsync(fixture.Profile,default));
        }
    }

    static async Task DiscoveryBoundaries()
    {
        using var fixture=new RealServiceFixture(requireComfy:false);
        using var transport=fixture.Transport();
        using var cancelled=new CancellationTokenSource();cancelled.Cancel();
        await Test.ThrowsAsync<OperationCanceledException>(()=>transport.IsListeningAsync(fixture.Profile,cancelled.Token));
        fixture.Profile.Launch.Host="203.0.113.17";
        await Test.ThrowsAsync<InvalidDataException>(()=>transport.IsListeningAsync(fixture.Profile,default));
    }

    static async Task CategoryLatency()
    {
        using var fixture=new RealServiceFixture();using var transport=fixture.Transport();
        var service=new LoraLibraryService(transport);
        var described=await service.ExecuteAsync(fixture.Profile,fixture.Profile.Id,"describe",J("{}"),J("{}"));
        Test.True(described.Ok,described.Error!);
        var watch=Stopwatch.StartNew();
        var created=await service.ExecuteAsync(fixture.Profile,fixture.Profile.Id,"category",
            J("{\"id\":\"latency\",\"scope\":\"lora\",\"name\":\"响应验收\",\"revision\":0}"),J("{}"),expectedIdentity:described.Identity);
        Test.True(created.Ok,created.Error!);
        Console.WriteLine($"LoRA category create: {watch.Elapsed.TotalMilliseconds:F0} ms");
        watch.Restart();
        var deleted=await service.ExecuteAsync(fixture.Profile,fixture.Profile.Id,"delete-empty-category",
            JsonSerializer.SerializeToElement(new{id="latency",revision=created.Result!.Value.GetProperty("revision").GetInt32()}),
            J("{}"),expectedIdentity:described.Identity);
        Test.True(deleted.Ok,deleted.Error!);
        Console.WriteLine($"LoRA category delete: {watch.Elapsed.TotalMilliseconds:F0} ms");
        var library=await service.ExecuteAsync(fixture.Profile,fixture.Profile.Id,"library",J("{}"),J("{}"),expectedIdentity:described.Identity);
        Test.True(library.Ok,library.Error!);
        Test.True(!library.Result!.Value.GetProperty("categories").EnumerateArray().Any(category=>category.GetProperty("id").GetString()=="latency"));
    }

    static async Task HttpIdentityHeader()
    {
        using var fixture=new BridgeFixture("normal");
        var expected=J(fixture.Identity.GetRawText()[..^1]+",\"instanceId\":\"实例-A\",\"futureField\":{\"value\":\"保留\"}}");
        var seen=new List<string>();
        await using var server=new LoopbackServer(async (request,stream,ct)=>
        {
            var operation=request.Target.Split('?')[0].Split('/').Last();
            if(operation=="identity")Test.True(!request.Headers.ContainsKey("X-CJ-LoRA-Identity"));
            else
            {
                Test.True(request.Headers.TryGetValue("X-CJ-LoRA-Identity",out var header),"Missing identity header");
                Test.Equal(expected.GetRawText(),Encoding.UTF8.GetString(Convert.FromBase64String(header!)));
                seen.Add(operation);
            }
            if(operation==new string('a',64)+".png")
                await Reply(stream,200,new byte[]{137,80,78,71},ct,"image/png");
            else await Reply(stream,200,Encoding.UTF8.GetBytes(operation=="identity"?expected.GetRawText():"{\"ok\":true}"),ct);
        });
        fixture.Profile.Launch.Port=server.Port;
        using var transport=fixture.Transport();
        await transport.HttpAsync(fixture.Profile,"identity",J("{}"),J("{}"),default).WaitAsync(TestBudget);
        foreach(var operation in new[]{"library","lora","category","covers","cover","delete-empty-category","delete-lora-file"})
        {
            var body=operation=="covers"?J("{\"data\":\"iVBORw==\"}"):
                operation=="cover"?JsonSerializer.SerializeToElement(new{key=new string('a',64)+".png"}):J("{\"name\":\"资料\"}");
            var response=await transport.HttpAsync(fixture.Profile,operation,body,J("{}"),default,expected).WaitAsync(TestBudget);
            Test.Equal(200,response.Status);
        }
        // Reuse the client across instance changes and an unbound discovery call.
        // Headers must be per request, never left on HttpClient.DefaultRequestHeaders.
        expected=J(fixture.Identity.GetRawText()[..^1]+",\"instanceId\":\"instance-B\"}");
        await transport.HttpAsync(fixture.Profile,"category",J("{}"),J("{}"),default,expected).WaitAsync(TestBudget);
        await transport.HttpAsync(fixture.Profile,"identity",J("{}"),J("{}"),default).WaitAsync(TestBudget);
        Test.Equal(8,seen.Count);Test.Equal(0,fixture.Operations().Length);
    }

    static async Task ReplacedInstance()
    {
        using var fixture=new BridgeFixture("normal");
        var remote=J(fixture.Identity.GetRawText()[..^1]+",\"instanceId\":\"instance-A\"}");
        int writes=0;
        await using var server=new LoopbackServer(async (request,stream,ct)=>
        {
            if(request.Target.EndsWith("/identity"))await Reply(stream,200,Encoding.UTF8.GetBytes(remote.GetRawText()),ct);
            else
            {
                writes++;
                var supplied=J(Encoding.UTF8.GetString(Convert.FromBase64String(request.Headers["X-CJ-LoRA-Identity"])));
                Test.Equal("instance-A",supplied.GetProperty("instanceId").GetString());
                // Simulate the new instance B checking the identity sent for A.
                await Reply(stream,409,"{\"error\":\"instance identity changed\"}"u8.ToArray(),ct);
            }
        });
        fixture.Profile.Launch.Port=server.Port;
        using var transport=fixture.Transport();
        var result=await new LoraLibraryService(transport).ExecuteAsync(fixture.Profile,"fixture","lora",J("{}"),J("{}"),
            expectedIdentity:fixture.Identity).WaitAsync(TestBudget);
        Test.True(!result.Ok);Test.Equal("conflict",result.Code);Test.Equal(1,writes);
        fixture.OnlyDescribe();fixture.ChildExited();
    }

    static async Task StalledHttp(bool atIdentity)
    {
        using var fixture=new BridgeFixture("normal");
        var remote=J(fixture.Identity.GetRawText()[..^1]+",\"instanceId\":\"instance-A\"}");
        var stalled=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        int requests=0;
        await using var server=new LoopbackServer(async (request,stream,ct)=>
        {
            requests++;
            if(!atIdentity&&request.Target.EndsWith("/identity"))
            {await Reply(stream,200,Encoding.UTF8.GetBytes(remote.GetRawText()),ct);return;}
            if(!atIdentity)Test.True(request.Headers.ContainsKey("X-CJ-LoRA-Identity"));
            // Flush valid response headers plus a partial JSON body, then never finish it.
            await stream.WriteAsync("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 1000\r\n\r\n{"u8.ToArray(),ct);
            await stream.FlushAsync(ct);stalled.TrySetResult();
            await Task.Delay(Timeout.Infinite,ct);
        });
        fixture.Profile.Launch.Port=server.Port;
        using var transport=fixture.Transport(httpTimeout:TimeSpan.FromSeconds(1.5));
        var result=await new LoraLibraryService(transport).ExecuteAsync(fixture.Profile,"fixture","category",J("{}"),J("{}"),
            expectedIdentity:fixture.Identity).WaitAsync(TestBudget);
        Test.True(stalled.Task.IsCompletedSuccessfully,"Test must reach response body IO");
        Test.True(!result.Ok);Test.Equal("connection_error",result.Code);Test.Equal("error",result.Mode);
        Test.True(!result.Error!.Contains("未写入"),"A timed-out write may already have committed");
        Test.Equal(atIdentity?1:2,requests);fixture.OnlyDescribe();fixture.ChildExited();
    }

    static async Task CallerCancellation()
    {
        using var fixture=new BridgeFixture("normal");
        var stalled=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        await using var server=new LoopbackServer(async (_,stream,ct)=>
        {
            await stream.WriteAsync("HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\n{"u8.ToArray(),ct);
            await stream.FlushAsync(ct);stalled.TrySetResult();await Task.Delay(Timeout.Infinite,ct);
        });
        fixture.Profile.Launch.Port=server.Port;
        using var transport=fixture.Transport();using var cancelled=new CancellationTokenSource();
        var pending=new LoraLibraryService(transport).ExecuteAsync(fixture.Profile,"fixture","lora",J("{}"),J("{}"),cancelled.Token);
        await stalled.Task.WaitAsync(TestBudget);cancelled.Cancel();
        var result=await pending.WaitAsync(TestBudget);
        Test.True(!result.Ok);Test.Equal("connection_error",result.Code);fixture.OnlyDescribe();fixture.ChildExited();
    }

    static async Task LocalReadTimeout()
    {
        using var fixture=new BridgeFixture("hang-read");using var transport=fixture.Transport(readTimeout:TimeSpan.FromSeconds(1.5));
        var result=await new LoraLibraryService(transport).ExecuteAsync(fixture.Profile,"fixture","describe",J("{}"),J("{}"))
            .WaitAsync(TestBudget);
        Test.True(!result.Ok);Test.Equal("timeout",result.Code);fixture.OnlyDescribe();fixture.ChildExited();
    }

    static async Task LocalStdinTimeout()
    {
        using var fixture=new BridgeFixture("no-stdin");using var transport=fixture.Transport(readTimeout:TimeSpan.FromSeconds(1.5));
        // Much larger than an OS pipe buffer: the child never consumes stdin.
        var body=JsonSerializer.SerializeToElement(new{notes=new string('x',3*1024*1024)});
        var error=await BridgeError(()=>transport.LocalAsync(fixture.Profile,"describe",body,J("{}"),default));
        Test.Equal("timeout",error.Code);Test.Equal(0,fixture.Operations().Length);fixture.ChildExited();
    }

    static async Task LocalWriteTimeout()
    {
        foreach(var operation in new[]{"lora","category","covers","delete-empty-category","delete-lora-file"})
        {
            using var fixture=new BridgeFixture("hang-write");
            using var transport=fixture.Transport(readTimeout:TimeSpan.FromSeconds(8),writeTimeout:TimeSpan.FromSeconds(1.5));
            var error=await BridgeError(()=>transport.LocalAsync(fixture.Profile,operation,J("{}"),J("{}"),default));
            Test.Equal("timeout",error.Code);Test.True(error.Message.Contains("尚未确认"));
            Test.True(!error.Message.Contains("未写入"));
            Test.Equal("pending-transaction",File.ReadAllText(Path.Combine(fixture.Root,"journal.fixture")));
            Test.Equal(operation,fixture.Operations().Single());fixture.ChildExited();
        }
    }

    static async Task LocalWriteStdinTimeout()
    {
        using var fixture=new BridgeFixture("no-stdin");
        using var transport=fixture.Transport(readTimeout:TimeSpan.FromSeconds(8),writeTimeout:TimeSpan.FromSeconds(1.5));
        var body=JsonSerializer.SerializeToElement(new{notes=new string('x',3*1024*1024)});
        var error=await BridgeError(()=>transport.LocalAsync(fixture.Profile,"lora",body,J("{}"),default));
        Test.Equal("timeout",error.Code);Test.Equal(0,fixture.Operations().Length);fixture.ChildExited();
    }

    static async Task DeleteWriteBudget()
    {
        foreach(var operation in new[]{"delete-empty-category","delete-lora-file"})
        {
            using var fixture=new BridgeFixture("finish-write");
            using var transport=fixture.Transport(readTimeout:TimeSpan.FromSeconds(1.5),writeTimeout:TimeSpan.FromSeconds(6));
            var result=await transport.LocalAsync(fixture.Profile,operation,J("{\"revision\":3}"),J("{}"),default,fixture.Identity).WaitAsync(TestBudget);
            Test.True(result.GetProperty("saved").GetBoolean());
            Test.Equal("completed",File.ReadAllText(Path.Combine(fixture.Root,"write-finished")));
            fixture.ChildExited();
        }
    }

    static async Task LocalWriteCancellation()
    {
        using var fixture=new BridgeFixture("finish-write");using var transport=fixture.Transport();
        using var cancellation=new CancellationTokenSource();
        var pending=transport.LocalAsync(fixture.Profile,"lora",J("{}"),J("{}"),cancellation.Token);
        using var watchdog=new CancellationTokenSource(TestBudget);
        while(!File.Exists(Path.Combine(fixture.Root,"write-started")))await Task.Delay(10,watchdog.Token);
        cancellation.Cancel();
        var result=await pending.WaitAsync(TestBudget);
        Test.True(result.GetProperty("saved").GetBoolean(),"Caller cancellation must not kill a transaction already in progress");
        Test.Equal("completed",File.ReadAllText(Path.Combine(fixture.Root,"write-finished")));fixture.ChildExited();
    }

    static async Task LocalSuccess()
    {
        using var fixture=new BridgeFixture("normal");using var transport=fixture.Transport();
        var result=await transport.LocalAsync(fixture.Profile,"category",J("{\"name\":\"中文资料\"}"),J("{}"),default,fixture.Identity).WaitAsync(TestBudget);
        Test.True(result.GetProperty("saved").GetBoolean());
        var request=J(File.ReadAllText(Path.Combine(fixture.Root,"request.json")));
        Test.Equal("中文资料",request.GetProperty("body").GetProperty("name").GetString());
        Test.True(System.Text.Json.Nodes.JsonNode.DeepEquals(
            System.Text.Json.Nodes.JsonNode.Parse(fixture.Identity.GetRawText()),
            System.Text.Json.Nodes.JsonNode.Parse(request.GetProperty("expectedIdentity").GetRawText())),
            "The Python roundtrip must preserve identity values regardless of JSON formatting");
        var proof=request.GetProperty("offlineProof");
        Test.Equal(Environment.ProcessId,proof.GetProperty("parentPid").GetInt32());
        Test.Equal("stopped",proof.GetProperty("state").GetString());Test.True(proof.GetProperty("launchesBlocked").GetBoolean());
        fixture.ChildExited();
    }

    static async Task PythonBlocksDotnetLease()
    {
        using var fixture=new RealServiceFixture(requireComfy:false);
        using var child=fixture.LockChild(hold:true);
        var stderr=child.StandardError.ReadToEndAsync();
        try
        {
            Test.Equal("locked",await child.StandardOutput.ReadLineAsync().WaitAsync(TestBudget));
            using var watchdog=new CancellationTokenSource(TestBudget);
            var pending=LoraEnvironmentLease.AcquireAsync(fixture.Root,watchdog.Token);
            // Acquire executes the first Lock synchronously before its first retry await.
            Test.True(!pending.IsCompleted,".NET acquired byte 0 while Python held it");
            await child.StandardInput.WriteLineAsync("release");child.StandardInput.Close();
            using var lease=await pending.WaitAsync(TestBudget);
            await child.WaitForExitAsync().WaitAsync(TestBudget);Test.Equal(0,child.ExitCode);
            Test.Equal("",await stderr);
        }
        finally{await Reap(child);}
    }

    static async Task DotnetBlocksPythonLease()
    {
        using var fixture=new RealServiceFixture(requireComfy:false);
        var lease=await LoraEnvironmentLease.AcquireAsync(fixture.Root);
        using var child=fixture.LockChild(hold:false);
        var stderr=child.StandardError.ReadToEndAsync();
        try
        {
            Test.Equal("blocked",await child.StandardOutput.ReadLineAsync().WaitAsync(TestBudget));
            lease.Dispose();lease=null!;
            Test.Equal("locked",await child.StandardOutput.ReadLineAsync().WaitAsync(TestBudget));
            await child.WaitForExitAsync().WaitAsync(TestBudget);Test.Equal(0,child.ExitCode);Test.Equal("",await stderr);
        }
        finally{lease?.Dispose();await Reap(child);}
    }

    static async Task RealBridgeRoundTrip()
    {
        using var fixture=new RealServiceFixture();using var transport=fixture.Transport();
        var identity=await transport.LocalAsync(fixture.Profile,"describe",J("{}"),J("{}"),default).WaitAsync(TestBudget);
        var libraryRoot=identity.GetProperty("libraryPath").GetString()!;
        Test.True(!Directory.Exists(libraryRoot),"Describe initialized the store");
        var category=await transport.LocalAsync(fixture.Profile,"category",
            J("{\"id\":\"csharp-e2e\",\"scope\":\"lora\",\"name\":\"CSharp分类\",\"revision\":0}"),J("{}"),default,identity).WaitAsync(TimeSpan.FromSeconds(35));
        Test.Equal("csharp-e2e",category.GetProperty("id").GetString());
        var before=File.ReadAllBytes(Path.Combine(fixture.Root,"models","loras","original.safetensors"));
        var saved=await transport.LocalAsync(fixture.Profile,"lora",
            J("{\"file\":\"original.safetensors\",\"name\":\"模型名称\",\"categories\":[\"csharp-e2e\"],\"trigger\":\"触发词\",\"notes\":\"备注\",\"revision\":0}"),
            J("{}"),default,identity).WaitAsync(TimeSpan.FromSeconds(35));
        var relative=saved.GetProperty("file").GetString()!;
        var model=Path.Combine(fixture.Root,"models","loras",relative.Replace('/',Path.DirectorySeparatorChar));
        Test.True(File.Exists(model));Test.True(before.SequenceEqual(File.ReadAllBytes(model)),"Weight bytes changed");
        Test.Equal("触发词",File.ReadAllText(Path.Combine(Path.GetDirectoryName(model)!,"触发词.txt")));
        Test.Equal("备注",File.ReadAllText(Path.Combine(Path.GetDirectoryName(model)!,"备注.txt")));
        var library=await transport.LocalAsync(fixture.Profile,"library",J("{}"),J("{}"),default,identity).WaitAsync(TestBudget);
        var item=library.GetProperty("items").EnumerateArray().Single(x=>x.GetProperty("file").GetString()==relative);
        Test.Equal("备注",item.GetProperty("notes").GetString());Test.Equal(1,item.GetProperty("revision").GetInt32());
        var conflict=await BridgeError(()=>transport.LocalAsync(fixture.Profile,"category",
            J("{\"id\":\"csharp-e2e\",\"scope\":\"lora\",\"name\":\"重复\",\"revision\":0}"),J("{}"),default,identity));
        Test.Equal("conflict",conflict.Code);
    }

    static async Task RealBridgeIdentityDrift()
    {
        using var fixture=new RealServiceFixture();using var transport=fixture.Transport();
        var identity=await transport.LocalAsync(fixture.Profile,"describe",J("{}"),J("{}"),default).WaitAsync(TestBudget);
        var changedRoot=Path.Combine(fixture.Root,"changed-models");Directory.CreateDirectory(Path.Combine(changedRoot,"loras"));
        fixture.Profile.Launch.ExtraArguments=["--models-directory",changedRoot];
        var baseline=Snapshot(fixture.Root);
        var error=await BridgeError(()=>transport.LocalAsync(fixture.Profile,"category",
            J("{\"id\":\"stale\",\"scope\":\"lora\",\"name\":\"stale\",\"revision\":0}"),J("{}"),default,identity));
        Test.Equal("environment_mismatch",error.Code);Test.Equal(baseline,Snapshot(fixture.Root));
        fixture.Profile.Launch.ExtraArguments=[];
        var libraryRoot=identity.GetProperty("libraryPath").GetString()!;
        var migration=Path.Combine(libraryRoot,"migrations","pending");Directory.CreateDirectory(migration);
        var recoveryFolder=Path.Combine(fixture.Root,"models","loras","must-not-recover");Directory.CreateDirectory(recoveryFolder);
        File.WriteAllText(Path.Combine(migration,"journal.json"),JsonSerializer.Serialize(new{id="pending",status="applying",
            operations=new[]{new{kind="mkdir",path=recoveryFolder,undone=false}}}));
        var wrong=JsonSerializer.Deserialize<Dictionary<string,JsonElement>>(identity.GetRawText())!;
        wrong["roots"]=JsonSerializer.SerializeToElement(new[]{changedRoot});
        baseline=Snapshot(fixture.Root);
        error=await BridgeError(()=>transport.LocalAsync(fixture.Profile,"library",J("{}"),J("{}"),default,JsonSerializer.SerializeToElement(wrong)));
        Test.Equal("environment_mismatch",error.Code);Test.Equal(baseline,Snapshot(fixture.Root));
        Test.True(Directory.Exists(recoveryFolder),"Stale identity recovered a pending journal");
        var recovered=await transport.LocalAsync(fixture.Profile,"library",J("{}"),J("{}"),default,identity).WaitAsync(TimeSpan.FromSeconds(35));
        Test.True(recovered.GetProperty("items").GetArrayLength()>0);Test.True(!Directory.Exists(recoveryFolder));
        Test.Equal("rolled-back",J(File.ReadAllText(Path.Combine(migration,"journal.json"))).GetProperty("status").GetString());
    }

    static async Task RealDeleteRoundTrip()
    {
        using var fixture=new RealServiceFixture();using var transport=fixture.Transport();
        var service=new LoraLibraryService(transport);
        var described=await service.ExecuteAsync(fixture.Profile,fixture.Profile.Id,"describe",J("{}"),J("{}"));
        Test.True(described.Ok);var identity=described.Identity!.Value;
        async Task<LoraLibraryResult> Send(string operation,object body)=>await service.ExecuteAsync(fixture.Profile,
            fixture.Profile.Id,operation,JsonSerializer.SerializeToElement(body),J("{}"),expectedIdentity:identity);
        var created=await Send("category",new{id="delete-e2e",scope="lora",name="待删除分类",revision=0});
        Test.True(created.Ok,created.Error!);
        var saved=await Send("lora",new{file="original.safetensors",name="待删除模型",categories=new[]{"delete-e2e"},trigger="触发词",notes="备注",revision=0});
        Test.True(saved.Ok,saved.Error!);
        var file=saved.Result!.Value.GetProperty("file").GetString()!;
        var revision=saved.Result.Value.GetProperty("revision").GetInt32();
        var model=Path.Combine(fixture.Root,"models","loras",file.Replace('/',Path.DirectorySeparatorChar));
        var folder=Path.GetDirectoryName(model)!;var attachment=Path.Combine(folder,"user-attachment.txt");
        File.WriteAllText(attachment,"temporary attachment");
        var blocked=await Send("delete-empty-category",new{id="delete-e2e",revision=1});
        Test.True(!blocked.Ok);Test.True(blocked.Code=="conflict",blocked.Error!);Test.True(File.Exists(model));
        blocked=await Send("delete-lora-file",new{file,revision=revision+1});
        Test.True(!blocked.Ok);Test.Equal("conflict",blocked.Code);Test.True(File.Exists(attachment));
        var other=Path.Combine(folder,"other.safetensors");File.WriteAllBytes(other,[1,2,3]);
        blocked=await Send("delete-lora-file",new{file,revision});
        Test.True(!blocked.Ok);Test.Equal("conflict",blocked.Code);Test.True(File.Exists(model));Test.True(File.Exists(other));
        File.Delete(other);
        var deleted=await Send("delete-lora-file",new{file,revision});
        Test.True(deleted.Ok,deleted.Error!);Test.True(!Directory.Exists(folder));
        var categoryPath=Path.Combine(fixture.Root,"models","loras","待删除分类");
        var unknown=Path.Combine(categoryPath,"unknown.txt");File.WriteAllText(unknown,"keep");
        blocked=await Send("delete-empty-category",new{id="delete-e2e",revision=1});
        Test.True(!blocked.Ok);Test.Equal("conflict",blocked.Code);Test.True(File.Exists(unknown));
        File.Delete(unknown);
        deleted=await Send("delete-empty-category",new{id="delete-e2e",revision=1});
        Test.True(deleted.Ok,deleted.Error!);Test.True(!Directory.Exists(categoryPath));
        var refreshed=await service.ExecuteAsync(fixture.Profile,fixture.Profile.Id,"library",J("{}"),J("{\"refresh\":true}"),expectedIdentity:identity);
        Test.True(refreshed.Ok,refreshed.Error!);
        Test.Equal(0,refreshed.Result!.Value.GetProperty("items").GetArrayLength());
        Test.Equal(0,refreshed.Result.Value.GetProperty("categories").GetArrayLength());
    }

    static async Task RealDeleteBoundaries()
    {
        using var fixture=new RealServiceFixture();using var transport=fixture.Transport();
        var identity=await transport.LocalAsync(fixture.Profile,"describe",J("{}"),J("{}"),default);
        foreach(var operation in new[]{"delete-empty-category","delete-lora-file"})
        {
            var body=J("{\"id\":\"unused\",\"file\":\"original.safetensors\",\"revision\":0}");
            using(var unproven=fixture.Transport(offlineAllowed:false))
            {
                var error=await BridgeError(()=>unproven.LocalAsync(fixture.Profile,operation,body,J("{}"),default,identity));
                Test.Equal("offline_unproven",error.Code);
            }
            using(var lease=await LoraEnvironmentLease.AcquireAsync(fixture.Root))
            {
                var error=await BridgeError(()=>transport.LocalAsync(fixture.Profile,operation,body,J("{}"),default,identity));
                Test.Equal("server_running",error.Code);
            }
            Test.True(File.Exists(Path.Combine(fixture.Root,"models","loras","original.safetensors")));
        }
        var root=Path.Combine(fixture.Root,"models","loras");
        var sidecar=Path.Combine(root,"original.txt");File.WriteAllText(sidecar,"keep shared attachment");
        var other=Path.Combine(root,"other.safetensors");File.Copy(Path.Combine(root,"original.safetensors"),other);
        var deleted=await new LoraLibraryService(transport).ExecuteAsync(fixture.Profile,fixture.Profile.Id,"delete-lora-file",
            J("{\"file\":\"original.safetensors\",\"revision\":0}"),J("{}"),expectedIdentity:identity);
        Test.True(deleted.Ok,deleted.Error!);
        Test.True(!File.Exists(Path.Combine(root,"original.safetensors")));
        Test.Equal("keep shared attachment",File.ReadAllText(sidecar));Test.True(File.Exists(other));
    }

    static string Snapshot(string root)=>string.Join("\n",Directory.GetFiles(root,"*",SearchOption.AllDirectories).OrderBy(x=>x,StringComparer.Ordinal)
        .Select(p=>Path.GetRelativePath(root,p)+":"+Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(p)))));
    static async Task Reap(Process child)
    {
        if(!child.HasExited)ProcessRunner.KillOwned(child);
        await child.WaitForExitAsync().WaitAsync(TestBudget);
    }

    sealed class RealServiceFixture : IDisposable
    {
        public string Root {get;}=Path.Combine(Path.GetTempPath(),"cj-lora-real-service-"+Guid.NewGuid().ToString("N"));
        public EnvironmentProfile Profile {get;}
        readonly string source,bridge,lockSource;
        public RealServiceFixture(bool requireComfy=true)
        {
            source=FindSource();bridge=Path.Combine(source,"ChuangJie.Launcher.App","bridge","lora_bridge.py");
            lockSource=Path.GetFullPath(Path.Combine(source,"..","..","模块节点","创界LoRA管理器节点开发","源码","ComfyUI-ChuangJie-LoRA-Manager","lora_service_source","lora"));
            Directory.CreateDirectory(Root);
            var python=Environment.GetEnvironmentVariable("CHUANGJIE_LORA_TEST_PYTHON")??"python";
            Profile=new(){Id="real-csharp",ComfyPath=Root,PythonPath=python,Launch=new(){Host="127.0.0.1"}};
            using(var reserve=new Socket(AddressFamily.InterNetwork,SocketType.Stream,ProtocolType.Tcp))
            {reserve.Bind(new IPEndPoint(IPAddress.Loopback,0));Profile.Launch.Port=((IPEndPoint)reserve.LocalEndPoint!).Port;}
            if(!requireComfy)return;
            var comfy=Environment.GetEnvironmentVariable("CHUANGJIE_LORA_COMFY_SOURCE")??Path.Combine(source,".runtime","host","ComfyUI");
            foreach(var file in new[]{"folder_paths.py","comfy/cli_args.py","comfy/options.py","utils/extra_config.py"})
            {
                var target=Path.Combine(Root,file);Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                File.Copy(Path.Combine(comfy,file),target);
            }
            File.WriteAllText(Path.Combine(Root,"main.py"),"raise RuntimeError('fixture main must not run')");
            var installed=Path.Combine(Root,"custom_nodes","ComfyUI-ChuangJie","modules","unified","lora");Directory.CreateDirectory(installed);
            foreach(var file in Directory.GetFiles(lockSource,"*.py"))File.Copy(file,Path.Combine(installed,Path.GetFileName(file)));
            Directory.CreateDirectory(Path.Combine(Root,"user"));Directory.CreateDirectory(Path.Combine(Root,"models","loras"));
            // Minimal valid safetensors header and one float; no torch/model runtime.
            var header=Encoding.UTF8.GetBytes("{\"fixture\":{\"dtype\":\"F32\",\"shape\":[1],\"data_offsets\":[0,4]}}");
            Array.Resize(ref header,(header.Length+7)/8*8);
            for(var i=0;i<header.Length;i++)if(header[i]==0)header[i]=32;
            using var output=new BinaryWriter(File.Create(Path.Combine(Root,"models","loras","original.safetensors")));
            output.Write((ulong)header.Length);output.Write(header);output.Write(1f);
        }
        public LoraLocalTransport Transport(bool offlineAllowed=true)=>new(bridge,()=>offlineAllowed){ReadTimeout=TimeSpan.FromSeconds(10),WriteTimeout=TimeSpan.FromSeconds(30)};
        public Process LockChild(bool hold)
        {
            var script=Path.Combine(Root,"lock-child.py");
            File.WriteAllText(script,"""
                import importlib.util, sys
                spec = importlib.util.spec_from_file_location('production_lock', sys.argv[1])
                module = importlib.util.module_from_spec(spec); spec.loader.exec_module(module)
                lock = module.FileLock(sys.argv[2])
                if sys.argv[3] == 'hold':
                    lock.acquire(); print('locked', flush=True); sys.stdin.readline(); lock.release()
                else:
                    try:
                        lock.acquire(timeout=0)
                    except TimeoutError:
                        print('blocked', flush=True)
                    else:
                        lock.release(); raise RuntimeError('.NET lease did not block Python byte 0')
                    lock.acquire(timeout=8); print('locked', flush=True); lock.release()
                """);
            var info=new ProcessStartInfo(Profile.PythonPath){UseShellExecute=false,CreateNoWindow=true,RedirectStandardInput=true,
                RedirectStandardOutput=true,RedirectStandardError=true};
            foreach(var arg in new[]{"-B",script,Path.Combine(lockSource,"process_lock.py"),Path.Combine(Root,".chuangjie-lora-environment.lock"),hold?"hold":"wait"})info.ArgumentList.Add(arg);
            info.Environment["PYTHONDONTWRITEBYTECODE"]="1";
            return Process.Start(info)!;
        }
        static string FindSource()
        {
            foreach(var start in new[]{Environment.CurrentDirectory,AppContext.BaseDirectory})
            for(var directory=new DirectoryInfo(start);directory!=null;directory=directory.Parent)
            foreach(var candidate in new[]{directory.FullName,Path.Combine(directory.FullName,"创界comfyui启动器","源码")})
                if(File.Exists(Path.Combine(candidate,"ChuangJie.Launcher.App","bridge","lora_bridge.py")))return candidate;
            throw new DirectoryNotFoundException("Run LoRA integration tests from the launcher source/project directory");
        }
        public void Dispose(){Directory.Delete(Root,true);}
    }

    static async Task<LoraBridgeException> BridgeError(Func<Task<JsonElement>> action)
    {
        try{await action().WaitAsync(TestBudget);}
        catch(LoraBridgeException ex){return ex;}
        throw new Exception("Expected a bounded bridge timeout");
    }

    sealed class BridgeFixture : IDisposable
    {
        public string Root {get;}=Path.Combine(Path.GetTempPath(),"cj-lora-transport-"+Guid.NewGuid().ToString("N"));
        public EnvironmentProfile Profile {get;}
        public JsonElement Identity {get;}
        readonly string bridge;
        public BridgeFixture(string mode)
        {
            Directory.CreateDirectory(Root);bridge=Path.Combine(Root,"fake_bridge.py");
            var python=Environment.GetEnvironmentVariable("CHUANGJIE_LORA_TEST_PYTHON")??"python";
            Profile=new(){Id="fixture",ComfyPath=Root,PythonPath=python,Launch=new(){Host="127.0.0.1"}};
            Identity=JsonSerializer.SerializeToElement(new{comfyPath=Root,userDirectory=Path.Combine(Root,"用户"),userId="default",
                libraryPath=Path.Combine(Root,"用户","library"),roots=new[]{Path.Combine(Root,"模型")}});
            File.WriteAllText(Path.Combine(Root,"identity.json"),Identity.GetRawText(),new UTF8Encoding(false));
            File.WriteAllText(bridge,"mode = "+JsonSerializer.Serialize(mode)+"\n"+"""
                import json, os, sys, time
                from pathlib import Path
                root = Path(__file__).parent
                (root/'pid.txt').write_text(str(os.getpid()), encoding='utf-8')
                if mode == 'no-stdin':
                    time.sleep(6)
                request = json.loads(sys.stdin.readline())
                operation = request['operation']
                with (root/'calls.log').open('a', encoding='utf-8') as stream:
                    stream.write(operation+'\n')
                (root/'request.json').write_text(json.dumps(request), encoding='utf-8')
                if mode == 'hang-read' and operation == 'describe':
                    time.sleep(6)
                if mode == 'hang-write' and operation in ('lora', 'category', 'covers', 'delete-empty-category', 'delete-lora-file'):
                    (root/'journal.fixture').write_text('pending-transaction', encoding='utf-8')
                    time.sleep(6)
                if mode == 'finish-write' and operation in ('lora', 'delete-empty-category', 'delete-lora-file'):
                    (root/'write-started').write_text('started', encoding='utf-8')
                    time.sleep(2 if operation.startswith('delete-') else 0.5)
                    (root/'write-finished').write_text('completed', encoding='utf-8')
                result = json.loads((root/'identity.json').read_text(encoding='utf-8')) if operation == 'describe' else {'saved': True}
                print(json.dumps({'ok': True, 'result': result}), flush=True)
                """,new UTF8Encoding(false));
        }
        public LoraLocalTransport Transport(TimeSpan? readTimeout=null,TimeSpan? writeTimeout=null,TimeSpan? httpTimeout=null)
            =>new(bridge,()=>true){ReadTimeout=readTimeout??TimeSpan.FromSeconds(5),WriteTimeout=writeTimeout??TimeSpan.FromSeconds(5),
                HttpTimeout=httpTimeout??TimeSpan.FromSeconds(5)};
        public string[] Operations()=>File.Exists(Path.Combine(Root,"calls.log"))?File.ReadAllLines(Path.Combine(Root,"calls.log")):[];
        public void OnlyDescribe(){Test.Equal("describe",string.Join(",",Operations()));}
        public void ChildExited()
        {
            Test.True(File.Exists(Path.Combine(Root,"pid.txt")),"Fake Python did not start");
            var pid=int.Parse(File.ReadAllText(Path.Combine(Root,"pid.txt")));
            try{using var child=Process.GetProcessById(pid);Test.True(child.HasExited,"Bridge child leaked after completion");}
            catch(ArgumentException){/* A reaped PID is expected. */}
        }
        public void Dispose()
        {
            // A regressed transport can leave a fake child behind. Each fake hang
            // expires on its own after six seconds. Wait without killing a PID
            // (which might have been reused), then remove only our own temp folder.
            var pidFile=Path.Combine(Root,"pid.txt");
            if(File.Exists(pidFile)&&int.TryParse(File.ReadAllText(pidFile),out var pid))
            {
                try
                {
                    using var child=Process.GetProcessById(pid);
                    if(!child.HasExited&&!child.WaitForExit(8000))
                        throw new Exception("Fake bridge still active; preserving fixture at "+Root);
                }
                catch(ArgumentException){}
            }
            Directory.Delete(Root,true);
        }
    }

    sealed record Request(string Target,Dictionary<string,string> Headers,byte[] Body);
    sealed class LoopbackServer : IAsyncDisposable
    {
        readonly TcpListener listener=new(IPAddress.Loopback,0);
        readonly CancellationTokenSource lifetime=new();
        readonly List<Task> connections=[];
        readonly Task accepting;
        readonly Func<Request,NetworkStream,CancellationToken,Task> handler;
        public int Port=>((IPEndPoint)listener.LocalEndpoint).Port;
        public LoopbackServer(Func<Request,NetworkStream,CancellationToken,Task> handler)
        {this.handler=handler;listener.Start();accepting=Accept();}
        async Task Accept()
        {
            try
            {
                while(!lifetime.IsCancellationRequested)
                {var client=await listener.AcceptTcpClientAsync(lifetime.Token);connections.Add(Serve(client));}
            }
            catch(OperationCanceledException)when(lifetime.IsCancellationRequested){}
        }
        async Task Serve(TcpClient client)
        {
            using(client)
            {
                try
                {
                    var stream=client.GetStream();var header=new List<byte>();var one=new byte[1];
                    while(header.Count<32768)
                    {
                        if(await stream.ReadAsync(one,lifetime.Token)==0)return; // TCP listening probe
                        header.Add(one[0]);
                        if(header.Count>=4&&header[^4]==13&&header[^3]==10&&header[^2]==13&&header[^1]==10)break;
                    }
                    var lines=Encoding.ASCII.GetString(header.ToArray()).Split("\r\n");
                    var headers=new Dictionary<string,string>(StringComparer.OrdinalIgnoreCase);
                    foreach(var line in lines.Skip(1).Where(x=>x.Contains(':')))
                    {var index=line.IndexOf(':');headers.Add(line[..index],line[(index+1)..].Trim());}
                    var body=new byte[headers.TryGetValue("Content-Length",out var length)?int.Parse(length):0];
                    await stream.ReadExactlyAsync(body,lifetime.Token);
                    await handler(new(lines[0].Split(' ')[1],headers,body),stream,lifetime.Token);
                }
                catch(OperationCanceledException)when(lifetime.IsCancellationRequested){}
            }
        }
        public async ValueTask DisposeAsync()
        {
            lifetime.Cancel();await accepting;listener.Stop();
            try{await Task.WhenAll(connections).WaitAsync(TestBudget);}
            finally{lifetime.Dispose();}
        }
    }
    static async Task Reply(NetworkStream stream,int status,byte[] body,CancellationToken ct,string mime="application/json")
    {
        var headers=Encoding.ASCII.GetBytes($"HTTP/1.1 {status} Test\r\nContent-Length: {body.Length}\r\nContent-Type: {mime}\r\nConnection: close\r\n\r\n");
        await stream.WriteAsync(headers,ct);await stream.WriteAsync(body,ct);await stream.FlushAsync(ct);
    }
}
