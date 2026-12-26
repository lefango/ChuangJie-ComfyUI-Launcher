using System.Net;
using System.Net.Http;
using System.Net.Sockets;
using System.Text;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class AiTests
{
    public static IEnumerable<TestCase> Cases =>
    [
        new("ai/endpoint normalization",Endpoint),
        new("ai/model list endpoint normalization",ModelListEndpoint),
        new("ai/model list normalization and response validation",ModelList),
        new("ai/model list redacts saved api keys from service errors",ModelListRedaction),
        new("ai/config merge preserves masked keys and normalizes defaults",Merge),
        new("ai/settings roundtrip and legacy config compatibility",SettingsRoundtrip),
        new("ai/settings preserves retired local configuration when saving online settings",PreserveRetiredSettings),
        new("ai/message validation",Messages),
        new("ai/chat uses usage tokens",ChatUsage),
        new("ai/chat prepends the configured prompt and omits a cleared prompt",ChatSystemPrompt),
        new("ai/chat sends the configured prompt before the selected template and history",ChatPromptOrder),
        new("ai/template prompt validation trims empty input and enforces its length",TemplatePromptValidation),
        new("ai/chat estimates missing usage",ChatEstimate),
        new("ai/chat redacts api key from errors",ChatRedaction),
        new("ai/chat honors cancellation timeout",ChatTimeout)
    ];

    private static Task Endpoint()
    {
        Test.Equal("https://api.example.com/v1/chat/completions",AiConfigPolicy.ResolveEndpoint("https://api.example.com"));
        Test.Equal("https://api.example.com/v1/chat/completions",AiConfigPolicy.ResolveEndpoint("https://api.example.com/v1/"));
        Test.Equal("https://api.example.com/v1/chat/completions",AiConfigPolicy.ResolveEndpoint("https://api.example.com/v1/chat/completions"));
        Test.Equal("https://api.example.com/openai/v1/chat/completions",AiConfigPolicy.ResolveEndpoint("https://api.example.com/openai"));
        foreach(var invalid in new[]{"","not a url","ftp://api.example.com","https://user:pass@api.example.com/v1"})
            Test.ThrowsAsync<ArgumentException>(()=>Task.Run(()=>AiConfigPolicy.ResolveEndpoint(invalid))).GetAwaiter().GetResult();
        return Task.CompletedTask;
    }

    private static Task ModelListEndpoint()
    {
        Test.Equal("https://api.example.com/v1/models",AiConfigPolicy.ResolveModelsEndpoint("https://api.example.com/v1"));
        Test.Equal("https://api.example.com/openai/v1/models",AiConfigPolicy.ResolveModelsEndpoint("https://api.example.com/openai"));
        return Task.CompletedTask;
    }

    private static async Task ModelList()
    {
        await using var server=new FakeServer((_,_)=>Task.FromResult((200,
            """{"data":[{"id":"deepseek-chat"},{"id":"deepseek-reasoner"},{"id":"deepseek-chat"},{"name":"ignored"},null]}""")));
        using var http=new HttpClient();
        var outcome=await new AiService(http).ListModelsAsync(Config(server.Url),CancellationToken.None);
        Test.True(outcome.Ok,outcome.Error??"Model request failed.");
        Test.True(outcome.Models.SequenceEqual(new[]{"deepseek-chat","deepseek-reasoner"}));
        Test.True(outcome.Error is null);
    }

    private static async Task ModelListRedaction()
    {
        await using var server=new FakeServer((_,_)=>Task.FromResult((401,
            """{"error":{"message":"bad key fixture-key"}}""")));
        using var http=new HttpClient();
        var outcome=await new AiService(http).ListModelsAsync(Config(server.Url),CancellationToken.None);
        Test.True(!outcome.Ok);
        Test.True(outcome.Models.Count==0);
        Test.True(outcome.Error?.Contains("[已隐藏]",StringComparison.Ordinal)==true,outcome.Error??"missing error");
        Test.True(outcome.Error?.Contains("fixture-key",StringComparison.Ordinal)!=true,outcome.Error??"secret reached error");
    }

    private static Task Merge()
    {
        var existing=new AiSettings
        {
            Configs=[new AiProviderConfig{Id="a",Name="旧名称",ApiKey="secret",Enabled=true}],
            DefaultId="a"
        };
        var merged=AiConfigPolicy.Merge(existing,
            [new AiConfigInput{Id="a",Name="新名称",ApiBase="https://api.example.com",Model="fixture",ApiKey=null,Enabled=true,Timeout=0,MaxTokens=99_999_999,Temperature=4}],
            null);
        Test.Equal("secret",merged.Configs[0].ApiKey);
        Test.Equal("a",merged.DefaultId);
        Test.Equal(1,merged.Configs[0].Timeout);
        Test.Equal(1_000_000,merged.Configs[0].MaxTokens);
        Test.Equal(2d,merged.Configs[0].Temperature);
        var view=AiConfigPolicy.View(merged);
        Test.True(view.Configs[0].ApiKeySet);
        var json=JsonSerializer.Serialize(view,new JsonSerializerOptions(JsonSerializerDefaults.Web));
        Test.True(!json.Contains("secret",StringComparison.Ordinal),"Ai config view must not contain the api key");
        var cleared=AiConfigPolicy.Merge(existing,[new AiConfigInput{Id="a",ApiKey=""}],null);
        Test.Equal("",cleared.Configs[0].ApiKey);
        Test.ThrowsAsync<ArgumentException>(()=>Task.Run(()=>AiConfigPolicy.Merge(existing,
            [new AiConfigInput{Id="a"},new AiConfigInput{Id="a"}],null))).GetAwaiter().GetResult();
        return Task.CompletedTask;
    }

    private static async Task SettingsRoundtrip()
    {
        var path=Path.Combine(Test.Fixture("ai-config"),"settings.json");
        var store=new ConfigStore(path);
        await store.SaveAsync(new AppSettings{Ai=new AiSettings{Configs=[new(){Id="a",ApiKey="secret"}],DefaultId="a"}});
        Test.Equal("secret",(await store.LoadAsync()).Ai.Configs[0].ApiKey);
        using(var saved=JsonDocument.Parse(await File.ReadAllTextAsync(path)))
            Test.True(!saved.RootElement.TryGetProperty("LocalAi",out _),"New settings contain a retired section.");
        await File.WriteAllTextAsync(path,"{\"schemaVersion\":1,\"profiles\":[],\"network\":{}}");
        var legacy=await store.LoadAsync();
        Test.Equal(0,legacy.Ai.Configs.Count);
        Test.Equal<object?>((object?)null,legacy.Ai.DefaultId);
    }

    private static async Task PreserveRetiredSettings()
    {
        var path=Path.Combine(Test.Fixture("ai-retired-config"),"settings.json");
        var store=new ConfigStore(path);
        foreach(var value in new[]{"""{"ContextTokens":12345,"Enabled":true,"Vision":true,"future":{"items":[1,null]}}""","null"})
        {
            var original=$$$"""{"SchemaVersion":1,"Profiles":[],"Network":{},"localAi":{{{value}}},"Ai":{"Configs":[{"Id":"online","ApiKey":"fixture-key"}],"DefaultId":"online"}}""";
            await File.WriteAllTextAsync(path,original);
            var settings=await store.LoadAsync();
            Test.Equal(original,await File.ReadAllTextAsync(path));
            Test.Equal("fixture-key",settings.Ai.Configs.Single().ApiKey);
            settings.Ai.Configs.Single().Model="updated-model";
            await store.SaveAsync(settings);
            Test.Equal(original,await File.ReadAllTextAsync(path+".bak"));
            using var expected=JsonDocument.Parse(value);
            using var saved=JsonDocument.Parse(await File.ReadAllTextAsync(path));
            var retired=saved.RootElement.EnumerateObject().Single(property=>property.Name.Equals("LocalAi",StringComparison.OrdinalIgnoreCase));
            Test.True(JsonElement.DeepEquals(expected.RootElement,retired.Value),"Retired settings changed during save.");
            Test.Equal("updated-model",(await store.LoadAsync()).Ai.Configs.Single().Model);
        }
    }

    private static Task Messages()
    {
        Test.Equal("你好",AiConfigPolicy.NormalizeMessages([new("user"," 你好 ")])[0].Content);
        Test.ThrowsAsync<ArgumentException>(()=>Task.Run(()=>AiConfigPolicy.NormalizeMessages([]))).GetAwaiter().GetResult();
        Test.ThrowsAsync<ArgumentException>(()=>Task.Run(()=>AiConfigPolicy.NormalizeMessages([new("system","x"),new("user","y")]))).GetAwaiter().GetResult();
        Test.ThrowsAsync<ArgumentException>(()=>Task.Run(()=>AiConfigPolicy.NormalizeMessages([new("user","x"),new("assistant","y")]))).GetAwaiter().GetResult();
        return Task.CompletedTask;
    }

    private static async Task ChatUsage()
    {
        await using var server=new FakeServer((_,_)=>Task.FromResult((200,
            "{\"choices\":[{\"message\":{\"content\":\"你好，世界\"}}],\"usage\":{\"completion_tokens\":12}}")));
        using var http=new HttpClient();
        var outcome=await new AiService(http).ChatAsync(Config(server.Url),[new AiChatMessage("user","你好")],CancellationToken.None);
        Test.True(outcome.Ok,outcome.Error??"AI 请求失败");
        Test.Equal("你好，世界",outcome.Content);
        Test.Equal<int?>(12,outcome.CompletionTokens);
        Test.True(!outcome.TokensEstimated);
        Test.True(server.Requests.Count==1&&server.Requests[0].Contains("\"model\":\"fixture\"")&&server.Requests[0].Contains("\"max_tokens\":128"));
    }

    private static async Task ChatEstimate()
    {
        await using var server=new FakeServer((_,_)=>Task.FromResult((200,
            "{\"choices\":[{\"message\":{\"content\":\"hello world\"}}]}")));
        using var http=new HttpClient();
        var outcome=await new AiService(http).ChatAsync(Config(server.Url),[new AiChatMessage("user","hi")],CancellationToken.None);
        Test.True(outcome.Ok,outcome.Error??"AI 请求失败");
        Test.True(outcome.TokensEstimated);
        Test.True(outcome.CompletionTokens is >0);
    }

    private static async Task ChatSystemPrompt()
    {
        const string prompt="请用中文回答。\n先列出步骤。";
        var json=new JsonSerializerOptions(JsonSerializerDefaults.Web);
        var input=JsonSerializer.Deserialize<AiConfigInput>("""{"id":"fixture","systemPrompt":"请用中文回答。\n先列出步骤。"}""",json)!;
        await using var server=new FakeServer((_,_)=>Task.FromResult((200,
            """{"choices":[{"message":{"content":"回复"}}]}""")));
        using var http=new HttpClient();
        var config=AiConfigPolicy.Materialize(input with { ApiBase=server.Url, Model="fixture" },null);
        var path=Path.Combine(Test.Fixture("ai-system-prompt"),"settings.json");
        var store=new ConfigStore(path);
        await store.SaveAsync(new AppSettings{Ai=new AiSettings{Configs=[config]}});
        var restored=(await store.LoadAsync()).Ai;
        var view=JsonSerializer.SerializeToElement(AiConfigPolicy.View(restored),json);
        var service=new AiService(http);
        AiChatMessage[] history=[new("user","旧问题"),new("assistant","旧回复"),new("user","新问题")];
        Test.True((await service.ChatAsync(restored.Configs.Single(),history,CancellationToken.None)).Ok);
        var cleared=AiConfigPolicy.Materialize(input with { ApiBase=server.Url, Model="fixture", SystemPrompt="" },config);
        Test.True((await service.ChatAsync(cleared,history,CancellationToken.None)).Ok);
        using var sent=JsonDocument.Parse(server.Requests[0]);
        using var unconfigured=JsonDocument.Parse(server.Requests[1]);
        AiChatMessage[] expected=[new("system",prompt),..history];
        Test.True(sent.RootElement.GetProperty("messages").Deserialize<AiChatMessage[]>(json)!.SequenceEqual(expected));
        Test.True(unconfigured.RootElement.GetProperty("messages").Deserialize<AiChatMessage[]>(json)!.SequenceEqual(history));
        Test.Equal(prompt,view.GetProperty("configs")[0].GetProperty("systemPrompt").GetString());
    }

    private static async Task ChatPromptOrder()
    {
        const string configuredPrompt="遵守模型配置中的回答规则。";
        const string templatePrompt="按所选模板组织内容。";
        await using var server=new FakeServer((_,_)=>Task.FromResult((200,
            """{"choices":[{"message":{"content":"回复"}}]}""")));
        using var http=new HttpClient();
        var config=Config(server.Url) with {SystemPrompt=configuredPrompt};
        AiChatMessage[] history=[new("user","旧问题"),new("assistant","旧回复"),new("user","新问题")];
        var outcome=await new AiService(http).ChatAsync(config,history,CancellationToken.None,templatePrompt);
        Test.True(outcome.Ok,outcome.Error??"AI 请求失败");
        using var sent=JsonDocument.Parse(server.Requests.Single());
        AiChatMessage[] expected=[new("system",configuredPrompt),new("system",templatePrompt),..history];
        var json=new JsonSerializerOptions(JsonSerializerDefaults.Web);
        Test.True(sent.RootElement.GetProperty("messages").Deserialize<AiChatMessage[]>(json)!.SequenceEqual(expected));
    }

    private static Task TemplatePromptValidation()
    {
        Test.Equal<string?>(null,AiConfigPolicy.NormalizeTemplatePrompt("  \n \t"));
        Test.Equal("按所选模板组织内容。",AiConfigPolicy.NormalizeTemplatePrompt("  按所选模板组织内容。  "));
        Test.Equal(AiConfigPolicy.MaxTemplatePromptLength,
            AiConfigPolicy.NormalizeTemplatePrompt(new string('x',AiConfigPolicy.MaxTemplatePromptLength))!.Length);
        Test.ThrowsAsync<ArgumentException>(()=>Task.Run(()=>AiConfigPolicy.NormalizeTemplatePrompt(
            new string('x',AiConfigPolicy.MaxTemplatePromptLength+1)))).GetAwaiter().GetResult();
        return Task.CompletedTask;
    }

    private static async Task ChatRedaction()
    {
        await using var server=new FakeServer((_,_)=>Task.FromResult((401,
            "{\"error\":{\"message\":\"bad key secret-key\"}}")));
        using var http=new HttpClient();
        var outcome=await new AiService(http).ChatAsync(Config(server.Url,apiKey:"secret-key"),[new AiChatMessage("user","hi")],CancellationToken.None);
        Test.True(!outcome.Ok);
        Test.True(outcome.Error?.Contains("[已隐藏]",StringComparison.Ordinal)==true,outcome.Error??"missing error");
        Test.True(outcome.Error?.Contains("secret-key",StringComparison.Ordinal)!=true,outcome.Error??"missing error");
    }

    private static async Task ChatTimeout()
    {
        await using var server=new FakeServer(async (_,ct)=>{
            await Task.Delay(2000,ct);
            return (200,"{\"choices\":[{\"message\":{\"content\":\"late\"}}]}");
        });
        using var http=new HttpClient();
        using var timeout=new CancellationTokenSource(TimeSpan.FromMilliseconds(250));
        await Test.ThrowsAsync<OperationCanceledException>(()=>new AiService(http).ChatAsync(Config(server.Url),[new AiChatMessage("user","hi")],timeout.Token));
    }

    private static AiProviderConfig Config(string url,string apiKey="fixture-key")=>new()
    {
        Id="fixture",Name="fixture",ApiBase=url,Model="fixture",ApiKey=apiKey,Timeout=2,MaxTokens=128,Temperature=0.2,Enabled=true
    };

    private sealed class FakeServer : IAsyncDisposable
    {
        private readonly TcpListener listener=new(IPAddress.Loopback,0);
        private readonly CancellationTokenSource lifetime=new();
        private readonly Task loop;
        private readonly Func<string,CancellationToken,Task<(int Status,string Body)>> responder;
        public List<string> Requests { get; }=[];

        public FakeServer(Func<string,CancellationToken,Task<(int Status,string Body)>> responder)
        {
            this.responder=responder;
            listener.Start();
            loop=Task.Run(LoopAsync);
        }

        public string Url=>$"http://127.0.0.1:{((IPEndPoint)listener.LocalEndpoint).Port}";

        private async Task LoopAsync()
        {
            while(!lifetime.IsCancellationRequested)
            {
                TcpClient client;
                try{client=await listener.AcceptTcpClientAsync(lifetime.Token);}
                catch{break;}
                _=HandleAsync(client);
            }
        }

        private async Task HandleAsync(TcpClient client)
        {
            try
            {
                using(client)
                {
                    var stream=client.GetStream();
                    var body=await ReadRequestAsync(stream,lifetime.Token);
                    lock(Requests)Requests.Add(body);
                    var (status,response)=await responder(body,lifetime.Token);
                    var bytes=Encoding.UTF8.GetBytes(response);
                    var reason=status switch{200=>"OK",401=>"Unauthorized",_=>"Error"};
                    var header=Encoding.ASCII.GetBytes($"HTTP/1.1 {status} {reason}\r\nContent-Type: application/json\r\nContent-Length: {bytes.Length}\r\nConnection: close\r\n\r\n");
                    await stream.WriteAsync(header,lifetime.Token);
                    await stream.WriteAsync(bytes,lifetime.Token);
                }
            }
            catch(OperationCanceledException){}
            catch(IOException){}
            catch(ObjectDisposedException){}
        }

        private static async Task<string> ReadRequestAsync(NetworkStream stream,CancellationToken ct)
        {
            var head=new List<byte>();
            var one=new byte[1];
            while(true)
            {
                var read=await stream.ReadAsync(one.AsMemory(0,1),ct);
                if(read==0)break;
                head.Add(one[0]);
                var count=head.Count;
                if(count>=4&&head[count-4]=='\r'&&head[count-3]=='\n'&&head[count-2]=='\r'&&head[count-1]=='\n')break;
            }
            var headers=Encoding.ASCII.GetString(head.ToArray());
            var length=0;
            foreach(var line in headers.Split("\r\n",StringSplitOptions.RemoveEmptyEntries))
                if(line.StartsWith("Content-Length:",StringComparison.OrdinalIgnoreCase))
                    int.TryParse(line["Content-Length:".Length..].Trim(),out length);
            var body=new byte[length];
            var offset=0;
            while(offset<length)
            {
                var read=await stream.ReadAsync(body.AsMemory(offset,length-offset),ct);
                if(read==0)break;
                offset+=read;
            }
            return Encoding.UTF8.GetString(body,0,offset);
        }

        public async ValueTask DisposeAsync()
        {
            lifetime.Cancel();
            listener.Stop();
            try{await loop;}catch{}
            lifetime.Dispose();
        }
    }
}
