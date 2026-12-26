using System.IO;
using System.Reflection;
using System.Text.Json;
using System.Windows;
using ChuangJie.Launcher.App;
using ChuangJie.Launcher.Core;
using Microsoft.Web.WebView2.Wpf;

namespace LoraHostProbe;

// Test-only, invisible WPF host. No simulated IO, desktop input or production install.
public static class Entry
{
    [STAThread]
    public static int Main(string[] args)
    {
        Console.OutputEncoding=new System.Text.UTF8Encoding(false);
        var scenarioPath=Path.GetFullPath(args[0]);
        using var scenario=JsonDocument.Parse(File.ReadAllText(scenarioPath));
        var root=scenario.RootElement;
        var data=Path.GetFullPath(root.GetProperty("dataRoot").GetString()!);
        if(!File.Exists(Path.Combine(Directory.GetParent(data)!.FullName,".cj-lora-host-probe")))
            throw new InvalidOperationException("Probe requires an owned isolated run marker.");
        Directory.CreateDirectory(data);
        var settings=JsonSerializer.Deserialize<AppSettings>(root.GetProperty("settings").GetRawText(),new JsonSerializerOptions{PropertyNameCaseInsensitive=true})!;
        foreach(var profile in settings.Profiles)
            if(!File.Exists(Path.Combine(profile.ComfyPath,".cj-lora-host-fixture")))throw new InvalidOperationException("Not an owned ComfyUI fixture.");
        var records=new List<object>();var exit=0;
        var report=Path.GetFullPath(root.GetProperty("report").GetString()!);
        var app=new Application{ShutdownMode=ShutdownMode.OnMainWindowClose};
        app.Resources.MergedDictionaries.Add(new ResourceDictionary{Source=new Uri("/创界ComfyUI启动器;component/Theme.xaml",UriKind.Relative)});
        var window=new MainWindow(new ConfigStore(Path.Combine(data,"settings.json")),settings,data,testing:true)
            {Opacity=0,ShowActivated=false,ShowInTaskbar=false,Width=1440,Height=900};
        var web=(WebView2)typeof(MainWindow).GetField("webView",BindingFlags.Instance|BindingFlags.NonPublic)!.GetValue(window)!;
        window.Loaded+=async(_,_)=>
        {
            try
            {
                for(var i=0;i<600;i++)
                {
                    if(web.CoreWebView2!=null&&await web.ExecuteScriptAsync("!!window.launcherLora&&!!window.launcherUi")=="true")break;
                    await Task.Delay(100);
                }
                if(await web.ExecuteScriptAsync("!!window.launcherLora&&window.launcherUi?.version==='react-v3'")!="true")
                    throw new InvalidOperationException("React LoRA compatibility API did not become ready.");
                await web.ExecuteScriptAsync("""
window.__responses=[];window.__errors=[];
chrome.webview.addEventListener('message',e=>{if(e.data.type==='lora.result')window.__responses.push(e.data)});
addEventListener('error',e=>window.__errors.push(e.message));
addEventListener('unhandledrejection',e=>window.__errors.push(String(e.reason)));
window.$=s=>document.querySelector(s);
window.check=(ok,msg)=>{if(!ok)throw Error(msg)};
window.wait=async(fn,ms=140000)=>{const end=Date.now()+ms;while(Date.now()<end){if(fn())return;await new Promise(r=>setTimeout(r,70))}throw Error('condition timed out: '+fn)};
window.settle=()=>new Promise(resolve=>requestAnimationFrame(()=>resolve()));
window.opened=s=>!!$(s)&&$(s).dataset.state==='open'&&!$(s).inert;
window.click=async s=>{check(!!$(s),'missing '+s);check(!$(s).disabled,'disabled '+s);$(s).click();await settle()};
window.fill=async(s,v)=>{
 const el=$(s);check(!!el,'missing '+s);check(!el.disabled,'disabled '+s);
 const proto=el instanceof HTMLTextAreaElement?HTMLTextAreaElement.prototype:el instanceof HTMLSelectElement?HTMLSelectElement.prototype:HTMLInputElement.prototype;
 Object.getOwnPropertyDescriptor(proto,'value').set.call(el,v);
 el.dispatchEvent(new Event(el instanceof HTMLSelectElement?'change':'input',{bubbles:true}));await settle();
};
window.library=async()=>{const r=await launcherLora.request('library',{query:{limit:200,refresh:true}});return r.result};
""");
                foreach(var step in root.GetProperty("steps").EnumerateArray())
                {
                    var name=step.GetProperty("name").GetString()!;
                    var script=step.GetProperty("script").GetString()!;
                    Console.WriteLine("RUN "+name);
                    Console.Out.Flush();
                    await web.ExecuteScriptAsync("window.__step={done:false};(async()=>{"+script+"})().then(value=>window.__step={done:true,ok:true,value:value??null},error=>window.__step={done:true,ok:false,error:String(error),stack:error.stack})");
                    for(var i=0;i<2000&&await web.ExecuteScriptAsync("window.__step.done")!="true";i++)await Task.Delay(100);
                    using var result=JsonDocument.Parse(await web.ExecuteScriptAsync("window.__step"));
                    var value=result.RootElement.Clone();records.Add(new{name,result=value});
                    await File.WriteAllTextAsync(Path.ChangeExtension(report,".progress.json"),JsonSerializer.Serialize(new{records},new JsonSerializerOptions{WriteIndented=true}));
                    if(!value.GetProperty("done").GetBoolean()||!value.GetProperty("ok").GetBoolean())
                        throw new InvalidOperationException(name+": "+value);
                    Console.WriteLine("PASS "+name);
                    Console.Out.Flush();
                }
            }
            catch(Exception ex){exit=1;records.Add(new{error=ex.ToString()});Console.WriteLine(ex);}
            finally
            {
                JsonElement? responses=null,errors=null;
                try
                {
                    using var r=JsonDocument.Parse(await web.ExecuteScriptAsync("window.__responses||[]"));responses=r.RootElement.Clone();
                    using var e=JsonDocument.Parse(await web.ExecuteScriptAsync("window.__errors||[]"));errors=e.RootElement.Clone();
                    if(errors.Value.GetArrayLength()>0)exit=1;
                    await using var png=File.Create(Path.ChangeExtension(report,".png"));
                    await web.CoreWebView2.CapturePreviewAsync(Microsoft.Web.WebView2.Core.CoreWebView2CapturePreviewImageFormat.Png,png);
                }
                catch(Exception ex){exit=1;records.Add(new{captureError=ex.Message});}
                await File.WriteAllTextAsync(report,JsonSerializer.Serialize(new{passed=exit==0,records,responses,errors,realWebView2=true,simulatedTransport=false},new JsonSerializerOptions{WriteIndented=true}));
                window.Close();
            }
        };
        app.Run(window);return exit;
    }
}
