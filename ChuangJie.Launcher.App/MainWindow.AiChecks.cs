using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Text.Json;
using ChuangJie.Launcher.Core;
using Microsoft.Web.WebView2.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private async Task CheckReactAiAsync()
    {
        var originalAi=settings.Ai;
        var commands=new List<string>();
        void Record(object? sender,CoreWebView2WebMessageReceivedEventArgs args)
        {
            try
            {
                using var document=JsonDocument.Parse(args.WebMessageAsJson);
                if(document.RootElement.TryGetProperty("command",out var command))
                    commands.Add(command.GetString()??"");
            }
            catch(JsonException){}
        }
        webView.CoreWebView2.WebMessageReceived+=Record;
        await using var server=new AiFixtureServer();
        try
        {
            await ReactNavigateAsync("ai");
            try{await WaitForUiAsync("!!document.querySelector('#aiAddConfig')");}
            catch(TimeoutException)
            {
                var state=await ReactValueAsync("({text:document.querySelector('#page-ai')?.innerText,toast:document.querySelector('#toast')?.textContent,status:document.querySelector('#statusText')?.textContent})");
                throw new InvalidOperationException("AI 配置页未就绪。命令："+string.Join(",",commands)+"；页面："+state);
            }
            await webView.ExecuteScriptAsync("document.querySelector('#aiAddConfig').click()");
            await WaitForUiAsync("!!document.querySelector('#aiConfigName')");
            await SetReactInputAsync("#aiConfigName","隔离在线AI");
            await SetReactInputAsync("#aiConfigApiBase",server.Url);
            await SetReactInputAsync("#aiConfigKey","fixture-secret");
            await SetReactInputAsync("#aiConfigTimeout","2");
            await ReactPaintAsync();
            await WaitReactConfigAsync(settings=>settings.Ai.Configs.Count==1&&
                settings.Ai.Configs[0].Name=="隔离在线AI"&&
                settings.Ai.Configs[0].ApiKey=="fixture-secret"&&
                settings.Ai.Configs[0].Timeout==2,"AI 配置自动保存");
            await ReactCheckAsync("AI 密钥只以掩码状态留在界面",
                "(()=>{const e=document.querySelector('#aiConfigKey');return !!e&&e.value===''&&e.placeholder.includes('已保存')})()");
            if(lines.Any(line=>line.Contains("fixture-secret",StringComparison.Ordinal)))
                throw new InvalidOperationException("AI 密钥进入了界面日志。");

            var loaded=new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
            void Completed(object? sender,CoreWebView2NavigationCompletedEventArgs args)
            {
                if(args.IsSuccess)loaded.TrySetResult(true);
                else loaded.TrySetException(new IOException("AI 配置重载失败："+args.WebErrorStatus));
            }
            webView.NavigationCompleted+=Completed;
            try{webView.Reload();await loaded.Task.WaitAsync(TimeSpan.FromSeconds(20));}
            finally{webView.NavigationCompleted-=Completed;}
            await WaitForUiAsync("window.launcherUi?.version==='react-v3'");
            await ReactValueAsync("(()=>{window.__reactPageNodes=[...document.querySelectorAll('.page')];return true})()");
            await WaitForUiAsync("document.querySelector('#page-ai')?.classList.contains('active')===true");
            await WaitForUiAsync("document.querySelector('#page-ai')?.textContent.includes('隔离在线AI')===true");
            await ReactCheckAsync("AI 配置重载后仍从宿主读取",
                "(()=>{const p=document.querySelector('#page-ai');return !!p&&p.textContent.includes('隔离在线AI')&&document.querySelector('#aiConfigKey')?.value===''&&document.querySelector('#aiConfigModel')?.value===''})()");

            await webView.ExecuteScriptAsync("document.querySelector('#aiFetchModels').click()");
            await WaitForUiAsync("document.querySelector('#aiModelsStatus')?.textContent.includes('获取到 2 个模型')===true");
            var modelRequests=server.ModelRequests;
            if(modelRequests.Count!=1||modelRequests[0].Path!="/v1/models"||modelRequests[0].Authorization!="Bearer fixture-secret")
                throw new InvalidOperationException("AI 模型列表请求地址或 API 密钥不正确。");
            await ReactCheckAsync("AI 配置读取服务模型后提供下拉选项",
                "document.querySelectorAll('#aiConfigModel option').length===3 && document.querySelector('#aiConfigModel').disabled===false");
            await webView.ExecuteScriptAsync("(()=>{const e=document.querySelector('#aiConfigModel');e.value='fixture-model';e.dispatchEvent(new Event('change',{bubbles:true}))})()");
            await WaitReactConfigAsync(value=>value.Ai.Configs.Single().Model=="fixture-model","AI 模型下拉选择自动保存");
            server.FailNext();
            await webView.ExecuteScriptAsync("document.querySelector('#aiFetchModels').click()");
            await WaitForUiAsync("document.querySelector('#aiModelsStatus')?.textContent.includes('HTTP 401')===true");
            await ReactCheckAsync("AI 模型请求失败显示可重试的服务错误",
                "document.querySelector('#aiModelsStatus')?.textContent.includes('fixture-secret')===false");
            await webView.ExecuteScriptAsync("document.querySelector('#aiFetchModels').click()");
            await WaitForUiAsync("document.querySelector('#aiModelsStatus')?.textContent.includes('获取到 2 个模型')===true");
            reactChecks.Add(new{name="AI 模型请求复用已保存 API 密钥并保存所选模型",passed=true});

            await webView.ExecuteScriptAsync("document.querySelector('#aiConfigTest').click()");
            await WaitForUiAsync("document.querySelector('#aiTestStatus')?.textContent.includes('测试成功')===true");

            await ReactNavigateAsync("agents");
            await WaitForUiAsync("document.querySelector('#agentModelCard')?.textContent.includes('fixture-model')===true");
            await webView.ExecuteScriptAsync("document.querySelector('#agentModelCard').click()");
            await WaitForUiAsync("document.querySelector('#agentModelMenu')?.querySelectorAll('[data-model-id]').length===1");
            await ReactCheckAsync("智能体配置列表从侧栏卡片向上展开",
                "document.querySelector('#agentModelMenu').getBoundingClientRect().bottom<=document.querySelector('#agentModelCard').getBoundingClientRect().top+1&&!document.querySelector('#agentModel')");
            await webView.ExecuteScriptAsync("document.querySelector('#agentModelMenu [data-model-id]').click()");
            await WaitForUiAsync("!document.querySelector('#agentModelMenu')");
            await webView.ExecuteScriptAsync("document.querySelector('.agents-new-chat')?.click()");
            await WaitForUiAsync("!!document.querySelector('.agents-welcome')&&document.querySelector('#agentInput')?.value===''");
            await SendAgentMessageAsync("第一轮");
            await WaitForUiAsync("document.querySelector('#page-agents')?.textContent.includes('回复：第一轮')===true");
            await SendAgentMessageAsync("第二轮");
            await WaitForUiAsync("document.querySelector('#page-agents')?.textContent.includes('回复：第二轮')===true");
            await WaitForUiAsync("document.querySelector('#agentInput')?.disabled===false");
            await ReactCheckAsync("在线AI多轮与Tokens统计",
                "(()=>{const t=document.querySelector('[data-agent-stat=tokens]')?.textContent||'';const s=document.querySelector('[data-agent-stat=speed]')?.textContent||'';return t.includes('12')&&!t.includes('估算')&&s.includes('tokens/s')&&!s.includes('—')})()");
            await CheckAgentChatLayoutAsync();

            var requests=server.Requests;
            var last=requests[^1];
            using(var document=JsonDocument.Parse(last))
            {
                var messages=document.RootElement.GetProperty("messages");
                if(messages.GetArrayLength()!=3)throw new InvalidOperationException("多轮对话没有发送完整上下文。");
                if(messages[0].GetProperty("role").GetString()!="user"||messages[0].GetProperty("content").GetString()!="第一轮"||
                    messages[1].GetProperty("role").GetString()!="assistant"||messages[1].GetProperty("content").GetString()!="回复：第一轮"||
                    messages[2].GetProperty("role").GetString()!="user"||messages[2].GetProperty("content").GetString()!="第二轮")
                    throw new InvalidOperationException("多轮对话上下文顺序或内容不正确。");
            }
            if(requests.Any(body=>body.Contains("fixture-secret",StringComparison.Ordinal)))
                throw new InvalidOperationException("AI 密钥进入了请求体。");

            server.FailNext();
            await SendAgentMessageAsync("错误轮");
            await WaitForUiAsync("document.querySelector('#page-agents')?.textContent.includes('HTTP 401')===true");
            await WaitForUiAsync("document.querySelector('#agentInput')?.disabled===false");
            await ReactCheckAsync("在线AI错误后保留输入","document.querySelector('#agentInput').value==='错误轮'");

            server.DelayNext(TimeSpan.FromSeconds(3));
            await SendAgentMessageAsync("超时轮");
            await WaitForUiAsync("document.querySelector('#page-agents')?.textContent.includes('请求超时')===true");
            await WaitForUiAsync("document.querySelector('#agentInput')?.disabled===false");
            await ReactCheckAsync("在线AI超时后保留输入","document.querySelector('#agentInput').value==='超时轮'");
            await CheckAgentConversationUiAsync();
            reactChecks.Add(new{name="在线AI保存、重载、测试、多轮、错误、超时与统计",passed=true});
        }
        finally
        {
            webView.CoreWebView2.WebMessageReceived-=Record;
            settings.Ai=originalAi;
            await store.SaveAsync(settings);
            PostUiSnapshot();
        }
    }

    private async Task SetReactInputAsync(string selector,string value)
    {
        var script=$$"""
            (()=>{
              const element=document.querySelector({{JsonSerializer.Serialize(selector)}});
              if(!element)throw new Error('missing input');
              const prototype=element instanceof HTMLTextAreaElement?HTMLTextAreaElement.prototype:HTMLInputElement.prototype;
              const setter=Object.getOwnPropertyDescriptor(prototype,'value').set;
              setter.call(element,{{JsonSerializer.Serialize(value)}});
              element.dispatchEvent(new Event('input',{bubbles:true}));
              element.focus();element.blur();
            })()
            """;
        await webView.ExecuteScriptAsync(script);
    }

    private async Task CheckAgentChatLayoutAsync()
    {
        var layout=await ReactValueAsync("""
            (()=>{
              const p=document.querySelector('#page-agents');
              const box=e=>{const r=e?.getBoundingClientRect();return r?{left:r.left,top:r.top,right:r.right,bottom:r.bottom,width:r.width,height:r.height}:null};
              return {
                sidebar:box(p?.querySelector('.agents-sidebar')),
                main:box(p?.querySelector('.agents-main')),
                thread:box(p?.querySelector('.agents-thread')),
                composer:box(p?.querySelector('.agents-composer')),
                page:box(p),
                newChat:!!p?.querySelector('.agents-new-chat'),
                input:!!p?.querySelector('#agentInput'),
                send:!!p?.querySelector('#agentSend'),
                legacyWidgets:p?.querySelectorAll('.agents-widget').length??-1,
                legacyReset:[...document.querySelectorAll('button')].some(x=>x.textContent?.includes('恢复默认布局'))
              };
            })()
            """);
        if(layout.ValueKind==JsonValueKind.Null)throw new InvalidOperationException("智能体标准对话页结构缺失。");
        if(!layout.GetProperty("newChat").GetBoolean()||!layout.GetProperty("input").GetBoolean()||!layout.GetProperty("send").GetBoolean())
            throw new InvalidOperationException("智能体新对话或输入区缺失："+layout);
        if(layout.GetProperty("legacyWidgets").GetInt32()!=0||layout.GetProperty("legacyReset").GetBoolean())
            throw new InvalidOperationException("智能体旧画布组件仍存在："+layout);
        var sidebar=layout.GetProperty("sidebar");var main=layout.GetProperty("main");
        var thread=layout.GetProperty("thread");var composer=layout.GetProperty("composer");var page=layout.GetProperty("page");
        if(sidebar.GetProperty("width").GetDouble()<200||main.GetProperty("width").GetDouble()<420||
            thread.GetProperty("height").GetDouble()<180||composer.GetProperty("width").GetDouble()<420||
            composer.GetProperty("bottom").GetDouble()>page.GetProperty("bottom").GetDouble()+1)
            throw new InvalidOperationException("智能体对话页布局尺寸不正确："+layout);
        reactChecks.Add(new{name="智能体标准对话布局",passed=true});

        var sidebarOpen=await ReactValueAsync("document.querySelector('.agents-app')?.classList.contains('sidebar-open')===true");
        if(!sidebarOpen.GetBoolean())
        {
            await webView.ExecuteScriptAsync("document.querySelector('.agents-sidebar-toggle')?.click()");
            await WaitForUiAsync("document.querySelector('.agents-app')?.classList.contains('sidebar-open')===true");
        }
        await webView.ExecuteScriptAsync("document.querySelector('.agents-sidebar-toggle')?.click()");
        await WaitForUiAsync("document.querySelector('.agents-app')?.classList.contains('sidebar-closed')===true");
        await webView.ExecuteScriptAsync("document.querySelector('.agents-sidebar-toggle')?.click()");
        await WaitForUiAsync("document.querySelector('.agents-app')?.classList.contains('sidebar-open')===true");
        reactChecks.Add(new{name="智能体会话侧栏收起展开",passed=true});
    }

    private async Task CheckAgentConversationUiAsync()
    {
        await webView.ExecuteScriptAsync("document.querySelector('.agents-new-chat')?.click()");
        await WaitForUiAsync("!!document.querySelector('.agents-welcome')&&document.querySelector('#agentInput')?.value===''");
        await ReactCheckAsync("智能体新对话移除快捷提示","!document.querySelector('.agents-prompt-card')&&document.querySelector('#agentInput')?.disabled===false");

        var history=await ReactValueAsync("""
            (()=>{
              const raw=localStorage.getItem('chuangjie.agents.workspace.v1');
              const parsed=raw?JSON.parse(raw):{conversations:[]};
              return {conversationCount:parsed.conversations?.length??0,items:document.querySelectorAll('.agents-conversation-item').length};
            })()
            """);
        if(history.GetProperty("conversationCount").GetInt32()<1||history.GetProperty("items").GetInt32()<1)
            throw new InvalidOperationException("智能体会话历史没有保存或显示："+history);
        await webView.ExecuteScriptAsync("document.querySelector('.agents-conversation-item')?.click()");
        await WaitForUiAsync("document.querySelector('#page-agents')?.textContent.includes('第一轮')===true");
        reactChecks.Add(new{name="智能体历史会话持久化与切换",passed=true});
    }

    private async Task SendAgentMessageAsync(string text)
    {
        await SetReactInputAsync("#agentInput",text);
        await WaitForUiAsync("document.querySelector('#agentSend')?.disabled===false");
        await webView.ExecuteScriptAsync("document.querySelector('#agentSend').click()");
    }

    private sealed class AiFixtureServer : IAsyncDisposable
    {
        private readonly TcpListener listener=new(IPAddress.Loopback,0);
        private readonly CancellationTokenSource lifetime=new();
        private readonly Task loop;
        private readonly List<string> requests=[];
        private readonly List<(string Path,string Authorization)> modelRequests=[];
        private readonly object gate=new();
        private int failNext;
        private TimeSpan delayNext;

        public AiFixtureServer()
        {
            listener.Start();
            loop=Task.Run(LoopAsync);
        }

        public string Url=>$"http://127.0.0.1:{((IPEndPoint)listener.LocalEndpoint).Port}";

        public IReadOnlyList<string> Requests
        {
            get{lock(gate)return requests.ToArray();}
        }

        public IReadOnlyList<(string Path,string Authorization)> ModelRequests
        {
            get{lock(gate)return modelRequests.ToArray();}
        }

        public void FailNext()=>Interlocked.Exchange(ref failNext,1);

        public void DelayNext(TimeSpan delay)
        {
            lock(gate)delayNext=delay;
        }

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
                    var request=await ReadRequestAsync(stream,lifetime.Token);
                    lock(gate)
                    {
                        requests.Add(request.Body);
                        if(request.Method=="GET"&&request.Path.EndsWith("/models",StringComparison.Ordinal))
                            modelRequests.Add((request.Path,request.Authorization));
                    }
                    var fail=Interlocked.Exchange(ref failNext,0)==1;
                    TimeSpan delay;
                    lock(gate){delay=delayNext;delayNext=TimeSpan.Zero;}
                    if(delay>TimeSpan.Zero)await Task.Delay(delay,lifetime.Token);
                    var status=fail?401:200;
                    var response=fail
                        ?"{\"error\":{\"message\":\"fixture unauthorized\"}}"
                        :request.Path.EndsWith("/models",StringComparison.Ordinal)
                            ?"""{"data":[{"id":"fixture-model"},{"id":"fixture-other-model"}]}"""
                            :JsonSerializer.Serialize(new
                            {
                                choices=new[]{new{message=new{content="回复："+LastUser(request.Body)}}},
                                usage=new{completion_tokens=12}
                            });
                    var bytes=Encoding.UTF8.GetBytes(response);
                    var reason=fail?"Unauthorized":"OK";
                    var header=Encoding.ASCII.GetBytes($"HTTP/1.1 {status} {reason}\r\nContent-Type: application/json\r\nContent-Length: {bytes.Length}\r\nConnection: close\r\n\r\n");
                    await stream.WriteAsync(header,lifetime.Token);
                    await stream.WriteAsync(bytes,lifetime.Token);
                }
            }
            catch(OperationCanceledException){}
            catch(IOException){}
            catch(ObjectDisposedException){}
        }

        private static string LastUser(string body)
        {
            using var document=JsonDocument.Parse(body);
            var messages=document.RootElement.GetProperty("messages");
            for(var index=messages.GetArrayLength()-1;index>=0;index--)
            {
                var message=messages[index];
                if(message.GetProperty("role").GetString()=="user"&&message.TryGetProperty("content",out var content)&&content.ValueKind==JsonValueKind.String)
                    return content.GetString()??"";
            }
            return "";
        }

        private sealed record AiFixtureRequest(string Method,string Path,string Authorization,string Body);

        private static async Task<AiFixtureRequest> ReadRequestAsync(NetworkStream stream,CancellationToken ct)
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
            var requestLine=headers.Split("\r\n",StringSplitOptions.RemoveEmptyEntries)[0];
            var fields=requestLine.Split(' ',3,StringSplitOptions.RemoveEmptyEntries);
            if(fields.Length<2)throw new InvalidDataException("测试 API 收到无效的 HTTP 请求。");
            var length=0;
            var authorization="";
            foreach(var line in headers.Split("\r\n",StringSplitOptions.RemoveEmptyEntries))
            {
                if(line.StartsWith("Content-Length:",StringComparison.OrdinalIgnoreCase))
                    int.TryParse(line["Content-Length:".Length..].Trim(),out length);
                else if(line.StartsWith("Authorization:",StringComparison.OrdinalIgnoreCase))
                    authorization=line["Authorization:".Length..].Trim();
            }
            var body=new byte[length];
            var offset=0;
            while(offset<length)
            {
                var read=await stream.ReadAsync(body.AsMemory(offset,length-offset),ct);
                if(read==0)break;
                offset+=read;
            }
            return new(fields[0],fields[1],authorization,Encoding.UTF8.GetString(body,0,offset));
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
