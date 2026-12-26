using System.Text.Json;
using System.IO;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private MaterialLibraryService? materialLibrary;
    private readonly SemaphoreSlim materialGate=new(1,1);
    private MaterialLibraryService MaterialLibrary=>materialLibrary??=new(InstallationRoot);

    private async Task DispatchMaterialsAsync(JsonElement payload)
    {
        var requestId=PayloadString(payload,"requestId");
        if(string.IsNullOrWhiteSpace(requestId)||requestId.Length>160)throw new ArgumentException("素材请求标识无效。");
        await materialGate.WaitAsync();
        try
        {
            var service=MaterialLibrary;
            var operation=PayloadString(payload,"operation");
            var body=payload.TryGetProperty("body",out var value)?value.Clone():JsonSerializer.SerializeToElement(new{});
            long? revision=payload.TryGetProperty("revision",out var expected)&&expected.TryGetInt64(out var number)?number:null;
            var result=await Task.Run(()=>service.Request(operation,body,revision));
            PostUi(new{type="materials.result",requestId,ok=true,library=result,rootPath=service.RootPath});
        }
        catch(Exception ex)
        {
            AppendLog("素材库同步失败："+ex.Message);
            PostUi(new{type="materials.result",requestId,ok=false,error=ex.Message});
        }
        finally{materialGate.Release();}
    }

    private async Task CheckMaterialFilesAsync()
    {
        if(!testing)throw new InvalidOperationException("素材验收只能使用隔离环境。");
        var transactionPrefix=Path.TrimEndingDirectorySeparator(MaterialLibrary.RootPath)+Path.DirectorySeparatorChar+".transactions"+Path.DirectorySeparatorChar;
        var existingAssets=Directory.EnumerateFiles(MaterialLibrary.RootPath,"*",SearchOption.AllDirectories).Any(path=>
            !path.StartsWith(transactionPrefix,StringComparison.OrdinalIgnoreCase)
            &&Path.GetFileName(path) is not (".library.json" or ".library.lock"));
        await ReactNavigateAsync("materials");
        await WaitForUiAsync("document.querySelector('#createMaterialCategory')?.disabled===false");
        async Task Fill(string selector,string text)
        {
            await webView.ExecuteScriptAsync($$"""
                (()=>{const e=document.querySelector({{JsonSerializer.Serialize(selector)}});
                  Object.getOwnPropertyDescriptor(e instanceof HTMLTextAreaElement?HTMLTextAreaElement.prototype:HTMLInputElement.prototype,'value').set.call(e,{{JsonSerializer.Serialize(text)}});
                  e.dispatchEvent(new Event('input',{bubbles:true}));})()
                """);
            await ReactPaintAsync();
        }
        async Task Click(string selector)
        {
            await webView.ExecuteScriptAsync("document.querySelector("+JsonSerializer.Serialize(selector)+").click()");
            await ReactPaintAsync();
            if(selector is "#materialCategorySave" or "#materialUploadSave" or "#materialEditSave" or "#materialConfirmDelete")
                await WaitForUiAsync("document.querySelector('.materials-page')?.dataset.syncPending==='0'");
        }
        void CheckFile(bool passed,string name)
        {
            reactChecks.Add(new{name="素材实体同步/"+name,passed});
            if(!passed)throw new InvalidOperationException("素材实体同步验收失败："+name);
        }
        if(existingAssets)
        {
            await ReactCheckAsync("已有素材库在离屏验收中保留", "!!document.querySelector('#page-materials .materials-page')");
        }
        else
        {
        await Click("#createMaterialCategory");
        await WaitForUiAsync("!!document.querySelector('#materialCategoryName')");
        await ReactCheckAsync("素材分类移除上级选择","!document.querySelector('#materialCategoryParent')");
        await Fill("#materialCategoryName","验收风景");
        await Click("#materialCategorySave");
        await WaitForUiAsync("!document.querySelector('#materialCategoryForm')");
        CheckFile(Directory.Exists(Path.Combine(MaterialLibrary.RootPath,"验收风景")),"分类名称直接成为目录名称");
        await Click(".materials-category-card .category-cover");
        await webView.ExecuteScriptAsync("""
            (()=>{const canvas=document.createElement('canvas');canvas.width=80;canvas.height=64;
              canvas.getContext('2d').fillRect(0,0,80,64);
              const png=Uint8Array.from(atob(canvas.toDataURL('image/png').split(',')[1]),c=>c.charCodeAt(0));
              const bytes=new Uint8Array(800000);bytes.set(png);
              window.__materialBytes=bytes;
              const dt=new DataTransfer();dt.items.add(new File([bytes],'原始文件名.png',{type:'image/png'}));
              document.querySelector('.materials-page').dispatchEvent(new DragEvent('drop',{bubbles:true,cancelable:true,dataTransfer:dt}));
            })()
            """);
        await WaitForUiAsync("!!document.querySelector('#materialUploadName')");
        await Fill("#materialUploadName","山间日出");
        await Fill("#materialUploadNote","晨光，薄雾\n正向提示词");
        await Click("#materialUploadSave");
        await WaitForUiAsync("!document.querySelector('#materialUploadForm') && !!document.querySelector('.material-image-card')");
        var original=Path.Combine(MaterialLibrary.RootPath,"验收风景","山间日出");
        var bytes=await File.ReadAllBytesAsync(Path.Combine(original,"山间日出.png"));
        CheckFile(bytes.Length==800000,"大于600KB原图导入且不压缩");
        var expected=await ReactValueAsync("btoa(Array.from(window.__materialBytes,c=>String.fromCharCode(c)).join(''))");
        CheckFile(bytes.SequenceEqual(Convert.FromBase64String(expected.GetString()!)),"原图逐字节一致");
        CheckFile(await File.ReadAllTextAsync(Path.Combine(original,"名称.txt"))=="山间日出","名称TXT");
        CheckFile(await File.ReadAllTextAsync(Path.Combine(original,"提示词.txt"))=="晨光，薄雾\n正向提示词","提示词TXT");
        await WaitForUiAsync("document.querySelector('.material-image-card img')?.naturalWidth===80");
        await ReactCheckAsync("素材原图由本地文件映射显示","document.querySelector('.material-image-card img').src.startsWith('https://materials.launcher.local/')");
        await Click(".material-image-card .library-cover-action");
        await WaitForUiAsync("!!document.querySelector('#materialEditName')");
        await Fill("#materialEditName","朝霞");
        await Fill("#materialEditNote","更新后的提示词");
        await Click("#materialEditSave");
        await WaitForUiAsync("!document.querySelector('#materialEditForm')");
        var renamed=Path.Combine(MaterialLibrary.RootPath,"验收风景","朝霞");
        CheckFile(!Directory.Exists(original)&&File.Exists(Path.Combine(renamed,"朝霞.png")),"图片与独立目录同步改名");
        CheckFile(await File.ReadAllTextAsync(Path.Combine(renamed,"提示词.txt"))=="更新后的提示词","编辑提示词同步");
        await Click(".materials-page .breadcrumbs button");
        await Click(".materials-category-actions button");
        await WaitForUiAsync("!!document.querySelector('#materialCategoryName')");
        await Fill("#materialCategoryName","验收风光");
        await Click("#materialCategorySave");
        await WaitForUiAsync("!document.querySelector('#materialCategoryForm')");
        renamed=Path.Combine(MaterialLibrary.RootPath,"验收风光","朝霞");
        CheckFile(File.Exists(Path.Combine(renamed,"朝霞.png"))&&!Directory.Exists(Path.Combine(MaterialLibrary.RootPath,"验收风景")),"分类改名带动图片目录");
        await Click(".materials-category-card .category-cover");
        await Click(".material-image-card .library-cover-action");
        await WaitForUiAsync("!!document.querySelector('#materialEditDelete')");
        await Click("#materialEditDelete");
        await WaitForUiAsync("!!document.querySelector('#materialConfirmDelete')");
        await Click("#materialConfirmDelete");
        await WaitForUiAsync("!document.querySelector('#materialConfirmDelete')");
        CheckFile(!Directory.Exists(renamed),"删除图片同步删除独立目录");
        await Click("#createMaterialCategory");
        await WaitForUiAsync("!!document.querySelector('#materialCategoryName')");
        await Fill("#materialCategoryName","子分类");
        await Click("#materialCategorySave");
        await WaitForUiAsync("!document.querySelector('#materialCategoryForm')");
        await Click(".materials-category-card .category-cover");
        await webView.ExecuteScriptAsync("""
            (()=>{const dt=new DataTransfer();dt.items.add(new File([window.__materialBytes],'子分类图片.png',{type:'image/png'}));
              document.querySelector('.materials-page').dispatchEvent(new DragEvent('drop',{bubbles:true,cancelable:true,dataTransfer:dt}));})()
            """);
        await WaitForUiAsync("!!document.querySelector('#materialUploadName')");
        await Fill("#materialUploadNote","随分类一起删除");
        await Click("#materialUploadSave");
        await WaitForUiAsync("!document.querySelector('#materialUploadForm')");
        CheckFile(File.Exists(Path.Combine(MaterialLibrary.RootPath,"验收风光","子分类","子分类图片","子分类图片.png")),"待删除子分类含真实原图");
        await File.WriteAllTextAsync(Path.Combine(MaterialLibrary.RootPath,"验收风光","子分类","附加.txt"),"随确认分类一起删除");
        await Click(".materials-page .breadcrumbs button");
        await Click(".materials-page .breadcrumbs button");
        await Click(".materials-category-actions button");
        await WaitForUiAsync("!!document.querySelector('#materialCategoryDelete')");
        await Click("#materialCategoryDelete");
        await WaitForUiAsync("!!document.querySelector('#materialConfirmDelete')");
        await Click("#materialConfirmDelete");
        await WaitForUiAsync("!document.querySelector('#materialConfirmDelete')");
        CheckFile(!Directory.Exists(Path.Combine(MaterialLibrary.RootPath,"验收风光")),"确认删除非空分类含子分类原图和附加文件");
        CheckFile(MaterialLibrary.Request("library",JsonSerializer.SerializeToElement(new{})).Materials.Count==0,"递归删除后索引无残留图片");
        await ReactCheckAsync("素材同步不使用全局进度弹窗","document.querySelector('#dependencyProgress')?.hidden===true");
        }

        var outputDirectory=Path.Combine(MaterialOutput.RootPath,"workflow-acceptance");
        Directory.CreateDirectory(outputDirectory);
        var outputBytes=Convert.FromBase64String("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAAAAAA6fptVAAAACklEQVR4nGNgAAAAAgABSK+kcQAAAABJRU5ErkJggg==");
        await File.WriteAllBytesAsync(Path.Combine(outputDirectory,"输出原图.png"),outputBytes);
        var outputs=MaterialOutput.ListImages();
        CheckFile(outputs.Any(image=>image.RelativePath=="workflow-acceptance/输出原图.png"),"只读列举 ComfyUI 输出图片");
        await ReactNavigateAsync("material-output");
        await WaitForUiAsync("document.querySelector('#page-material-output .output-image-card img')?.naturalWidth===1");
        await ReactCheckAsync("输出页通过受限本地图片桥读取原图","document.querySelector('#page-material-output .output-image-card img').src.startsWith('https://outputs.launcher.local/')");
        await ReactCheckAsync("输出卡片名称显示一次且路径单独展示","(()=>{const p=document.querySelector('#page-material-output .output-image-card .output-image-meta');return p?.querySelectorAll('.category-name').length===1&&p.querySelector('.category-name')?.textContent==='输出原图.png'&&p.querySelector('small')?.textContent==='workflow-acceptance'})()");
        CheckFile((await File.ReadAllBytesAsync(Path.Combine(outputDirectory,"输出原图.png"))).SequenceEqual(outputBytes),"输出页预览不改写 ComfyUI 原图");

        var videoPath = Path.Combine(MaterialOutput.MediaRootPath, "tela-host-fixture-" + Guid.NewGuid().ToString("N") + ".mp4");
        try
        {
            using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(10));
            CommandResult? videoFixture = null;
            try
            {
                videoFixture = await runner.RunAsync(new CommandSpec("ffmpeg", ["-nostdin", "-v", "error", "-f", "lavfi", "-i",
                    "color=c=black:s=32x32:r=2:d=2", "-an", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-movflags", "+faststart", videoPath]),
                    cancellationToken: timeout.Token);
            }
            catch (System.ComponentModel.Win32Exception) { }
            if (videoFixture?.Success == true)
            {
                await Click("#refreshOutputImages");
                const string video = "document.querySelector('#page-material-output .output-image-card video')";
                await WaitForUiAsync(video + "?.videoWidth===32");
                await ReactCheckAsync("WebView2 播放 Tela MP4 输出并读取时长", video + "?.duration===2 && " + video + ".src.includes('/output_media/')");
                await webView.ExecuteScriptAsync(video + ".currentTime=1.25");
                await WaitForUiAsync("Math.abs(" + video + ".currentTime-1.25)<0.1 && !" + video + ".seeking");
                await CheckReactTelaFavoriteAsync(videoPath, CheckFile);
            }
        }
        finally { if (File.Exists(videoPath)) File.Delete(videoPath); }

        if(!existingAssets)
        {
        var indexFiles=new[] { Path.Combine(MaterialLibrary.RootPath,".library.json"), Path.Combine(MaterialLibrary.RootPath,".library.lock") };
        var allowedEntries=indexFiles.Append(Path.Combine(MaterialLibrary.RootPath,".transactions")).ToHashSet(StringComparer.OrdinalIgnoreCase);
        if(Directory.EnumerateFileSystemEntries(MaterialLibrary.RootPath).Any(path=>!allowedEntries.Contains(path)))
            throw new IOException("离屏素材验收发现未知图库文件，保留这些内容并停止清理。");
        var transactions=Path.Combine(MaterialLibrary.RootPath,".transactions");
        if(Directory.Exists(transactions))
        {
            if(Directory.EnumerateFileSystemEntries(transactions).Any())
                throw new IOException("离屏素材验收发现未完成的事务，保留素材库内容并停止清理。");
            Directory.Delete(transactions);
        }
        foreach(var path in indexFiles)if(File.Exists(path))File.Delete(path);
        CheckFile(!Directory.EnumerateFileSystemEntries(MaterialLibrary.RootPath).Any(),"离屏图库测试夹具完整清理");
        }
    }

    private async Task CheckReactTelaFavoriteAsync(string videoPath, Action<bool, string> checkFile)
    {
        var name = Path.GetFileName(videoPath);
        var jobId = Guid.NewGuid().ToString("N");
        var url = MaterialOutput.BuildMediaUrl("output_media/" + name);
        await ReactNavigateAsync("canvas");
        PostUi(new { type = "tela.job", id = jobId, status = "in_progress", progress = 50, message = "隔离验收任务" });
        PostUi(new { type = "tela.output", jobId, name, url });
        PostUi(new { type = "tela.job", id = jobId, status = "completed", progress = 100, message = "隔离验收成片" });
        const string buttons = "[...document.querySelectorAll('.tela-preview-meta button')]";
        var favorite = buttons + ".find(button=>button.textContent==='收藏到素材库')";
        await WaitForUiAsync(favorite + "?.disabled===false");
        await webView.ExecuteScriptAsync(favorite + ".click()");
        var saved = buttons + ".some(button=>button.textContent==='已收藏' && button.disabled)";
        await WaitForUiAsync(saved);
        await ReactCheckAsync("Tela 成片收藏通过 WebView2 宿主并回显", saved);

        var filename = JsonSerializer.Serialize(name);
        await webView.ExecuteScriptAsync($$$"""
            (()=>{
              window.__telaRepeatedFavorites=0;
              const name={{{filename}}};
              const settled=event=>{
                if(event.data?.type!=='tela.assets.result'||event.data.favoriteName!==name||!Array.isArray(event.data.assets))return;
                if(++window.__telaRepeatedFavorites===2)chrome.webview.removeEventListener('message',settled);
              };
              chrome.webview.addEventListener('message',settled);
              for(let i=0;i<2;i++)chrome.webview.postMessage({command:'tela.favoriteOutput',payload:{name}});
            })()
            """);
        await WaitForUiAsync("window.__telaRepeatedFavorites===2");
        var mediaRoot = LauncherPaths.MediaLibraryRoot(InstallationRoot);
        var copies = Directory.GetFiles(mediaRoot, name, SearchOption.AllDirectories);
        checkFile(copies.Length == 1 && File.Exists(videoPath), "重复收藏只保存一份创界素材副本并保留成片");
        var sourceBytes = await File.ReadAllBytesAsync(videoPath);
        var favoriteBytes = await File.ReadAllBytesAsync(copies[0]);
        checkFile(favoriteBytes.SequenceEqual(sourceBytes), "收藏素材与成片内容一致");
        PostUiSnapshot();
        await ReactNavigateAsync("material-output");
    }
}
