using System.Text;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class ModelLibraryTests
{
    public static IEnumerable<TestCase> Cases =>
    [new("model service binds scope into local-only identity and queries", BoundScope),
     new("model service rejects changed identity before mutation", ChangedIdentity),
     new("model service allows reads but blocks writes while ComfyUI is listening", RunningReadOnly),
     new("model service rejects unknown scope and operation", RejectUnknown),
     new("model service moves a CLIP weight through the real local transport", RealTransport)];

    static JsonElement J(string value)=>JsonDocument.Parse(value).RootElement.Clone();
    static EnvironmentProfile Profile()=>new()
    {
        Id="one",ComfyPath=Path.Combine(Path.GetTempPath(),"cj-model-service-fixture","ComfyUI"),
        PythonPath="python",Launch=new(){Port=18188}
    };
    static JsonElement Identity(string scope,string root)=>J(JsonSerializer.Serialize(new
    {
        scope,comfyPath="fixture",userDirectory="user",userId="default",
        libraryPath="library-"+scope,roots=new[]{root}
    }));

    static async Task BoundScope()
    {
        foreach(var scope in new[]{"model","clip","vae"})
        {
            var bridge=new Fake{Identity=Identity(scope,"root-"+scope)};
            var result=await new ModelLibraryService(bridge).ExecuteAsync(Profile(),"one",scope,
                "library",J("{}"),J("{\"category\":\"cat\",\"offset\":0,\"limit\":24}"));
            Test.True(result.Ok,result.Error!);
            Test.Equal("offline",result.Mode);
            Test.Equal(2,bridge.LocalCalls);
            Test.Equal(0,bridge.HttpCalls);
            Test.Equal(scope,bridge.LastQuery!.Value.GetProperty("scope").GetString());
            Test.Equal("cat",bridge.LastQuery.Value.GetProperty("category").GetString());
            Test.True(bridge.LastIdentity.HasValue);
            Test.Equal(scope,bridge.LastIdentity!.Value.GetProperty("scope").GetString());
        }
    }

    static async Task ChangedIdentity()
    {
        var bridge=new Fake{Identity=Identity("clip","clip-root")};
        var expected=Identity("model","clip-root");
        var result=await new ModelLibraryService(bridge).ExecuteAsync(Profile(),"one","clip",
            "category",J("{\"id\":\"x\",\"name\":\"x\",\"revision\":0}"),J("{}"),expectedIdentity:expected);
        Test.True(!result.Ok);
        Test.Equal("identity_mismatch",result.Code);
        Test.Equal(1,bridge.LocalCalls);
        Test.Equal(0,bridge.Writes);
        Test.Equal(0,bridge.HttpCalls);
    }

    static async Task RunningReadOnly()
    {
        var bridge=new Fake{Identity=Identity("model","root"),Listening=true};
        var service=new ModelLibraryService(bridge);
        var read=await service.ExecuteAsync(Profile(),"one","model","library",J("{}"),J("{}"));
        Test.True(read.Ok,read.Error!);
        var write=await service.ExecuteAsync(Profile(),"one","model","model",
            J("{\"file\":\"a.safetensors\",\"name\":\"a\",\"revision\":0}"),J("{}"),expectedIdentity:bridge.Identity);
        Test.True(!write.Ok);
        Test.Equal("server_running",write.Code);
        Test.Equal(0,bridge.Writes);
        Test.Equal(0,bridge.HttpCalls);
    }

    static async Task RejectUnknown()
    {
        var bridge=new Fake{Identity=Identity("model","root")};
        var service=new ModelLibraryService(bridge);
        await Test.ThrowsAsync<InvalidDataException>(()=>service.ExecuteAsync(Profile(),"one","other","library",J("{}"),J("{}")));
        await Test.ThrowsAsync<InvalidDataException>(()=>service.ExecuteAsync(Profile(),"one","model","delete-lora-file",J("{}"),J("{}")));
        await Test.ThrowsAsync<InvalidDataException>(()=>service.ExecuteAsync(Profile(),"one","model","category",J("{}"),J("{}")));
        Test.Equal(0,bridge.LocalCalls);
    }

    static async Task RealTransport()
    {
        var source=FindLauncherSource();
        var comfy=Path.Combine(source,".runtime","host","ComfyUI");
        var shared=Path.GetFullPath(Path.Combine(source,"..","..","模块节点","创界LoRA管理器节点开发",
            "源码","ComfyUI-ChuangJie-LoRA-Manager","lora_service_source","lora"));
        var bridge=Path.Combine(source,"ChuangJie.Launcher.App","bridge","model_bridge.py");
        var profile=Profile();
        profile.ComfyPath=Directory.CreateTempSubdirectory("cj-model-transport-").FullName;
        profile.PythonPath=Environment.GetEnvironmentVariable("CHUANGJIE_LORA_TEST_PYTHON")??"python";
        profile.Launch.Host="127.0.0.1";
        try
        {
            var portPicker=new System.Net.Sockets.TcpListener(System.Net.IPAddress.Loopback,0);
            portPicker.Start();
            try{profile.Launch.Port=((System.Net.IPEndPoint)portPicker.LocalEndpoint).Port;}
            finally{portPicker.Stop();}
            foreach(var relative in new[]{"folder_paths.py","comfy/cli_args.py","comfy/options.py","utils/extra_config.py"})
            {
                var target=Path.Combine(profile.ComfyPath,relative);
                Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                File.Copy(Path.Combine(comfy,relative),target);
            }
            File.WriteAllText(Path.Combine(profile.ComfyPath,"main.py"),"raise RuntimeError('fixture main must not run')");
            var plugin=Directory.CreateDirectory(Path.Combine(profile.ComfyPath,"custom_nodes","ComfyUI-ChuangJie","modules","unified","lora"));
            foreach(var file in Directory.EnumerateFiles(shared,"*.py"))
                File.Copy(file,Path.Combine(plugin.FullName,Path.GetFileName(file)));
            var originalRoot=Directory.CreateDirectory(Path.Combine(profile.ComfyPath,"models","clip")).FullName;
            var weight=Path.Combine(originalRoot,"encoder.safetensors");
            var header=Encoding.UTF8.GetBytes("{\"fixture\":{\"dtype\":\"F32\",\"shape\":[1],\"data_offsets\":[0,4]}}");
            Array.Resize(ref header,(header.Length+7)/8*8);
            for(var i=0;i<header.Length;i++)if(header[i]==0)header[i]=32;
            using(var stream=File.Create(weight))
            using(var writer=new BinaryWriter(stream))
            {writer.Write((ulong)header.Length);writer.Write(header);writer.Write(1f);}
            var originalLength=new FileInfo(weight).Length;

            using var transport=new LoraLocalTransport(bridge,()=>true);
            var service=new ModelLibraryService(transport);
            var description=await service.ExecuteAsync(profile,"one","clip","describe",J("{}"),J("{}"));
            Test.True(description.Ok,description.Error!);
            var library=await service.ExecuteAsync(profile,"one","clip","library",J("{}"),J("{}"),expectedIdentity:description.Identity);
            Test.True(library.Ok,library.Error!);
            var originalId=library.Result!.Value.GetProperty("items")[0].GetProperty("id").GetString();
            var saved=await service.ExecuteAsync(profile,"one","clip","model",
                J("{\"file\":\"encoder.safetensors\",\"name\":\"文本编码器\",\"notes\":\"测试备注\",\"revision\":0}"),
                J("{}"),expectedIdentity:description.Identity);
            Test.True(saved.Ok,saved.Error!);
            Test.Equal(originalId,saved.Result!.Value.GetProperty("id").GetString());
            Test.Equal("未分类/文本编码器/encoder.safetensors",saved.Result.Value.GetProperty("file").GetString());
            var moved=Path.Combine(originalRoot,"未分类","文本编码器","encoder.safetensors");
            Test.True(File.Exists(moved));
            Test.Equal(originalLength,new FileInfo(moved).Length);
        }
        finally{Directory.Delete(profile.ComfyPath,true);}
    }

    static string FindLauncherSource()
    {
        for(var directory=new DirectoryInfo(AppContext.BaseDirectory);directory!=null;directory=directory.Parent)
            if(File.Exists(Path.Combine(directory.FullName,"ChuangJie.Launcher.App","bridge","model_bridge.py")))
                return directory.FullName;
        throw new DirectoryNotFoundException("Could not locate launcher model bridge fixture source.");
    }

    sealed class Fake : ILoraTransport
    {
        public bool Listening;
        public int LocalCalls,Writes,HttpCalls;
        public JsonElement Identity;
        public JsonElement? LastQuery,LastIdentity;
        public Task<bool> IsListeningAsync(EnvironmentProfile profile,CancellationToken ct)=>Task.FromResult(Listening);
        public Task<JsonElement> LocalAsync(EnvironmentProfile profile,string operation,JsonElement body,
            JsonElement query,CancellationToken ct,JsonElement? expectedIdentity=null)
        {
            LocalCalls++;
            LastQuery=query.Clone();
            if(operation=="describe")return Task.FromResult(Identity);
            LastIdentity=expectedIdentity?.Clone();
            if(operation is "model" or "category" or "covers")Writes++;
            return Task.FromResult(J("{\"items\":[],\"categories\":[],\"total\":0}"));
        }
        public Task<LoraHttpResponse> HttpAsync(EnvironmentProfile profile,string operation,JsonElement body,
            JsonElement query,CancellationToken ct,JsonElement? expectedIdentity=null)
        {
            HttpCalls++;
            throw new AssertionException("Model service must not call HTTP");
        }
    }

    sealed class AssertionException(string message) : Exception(message);
}
