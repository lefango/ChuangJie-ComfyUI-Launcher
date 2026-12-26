using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class MaterialLibraryTests
{
    private static readonly JsonSerializerOptions Json=new(JsonSerializerDefaults.Web);
    private static string Image(int size=700_000)
    {
        var bytes=new byte[size];
        Convert.FromHexString("89504E470D0A1A0A").CopyTo(bytes,0);
        return "data:image/png;base64,"+Convert.ToBase64String(bytes);
    }
    private static MaterialLibrary Send(MaterialLibraryService service,string operation,object body)
        =>service.Request(operation,JsonSerializer.SerializeToElement(body,Json));
    public static IEnumerable<TestCase> Cases=>
    [
        new("Materials original image above 600 KB and two UTF8 documents",()=>Run(service=>{
            var library=Send(service,"material.save",new{id="one",name="山间日出",note="晨光，薄雾",categoryId="",cover=Image()});
            var directory=Path.Combine(service.RootPath,"山间日出");
            Test.Equal(700_000L,new FileInfo(Path.Combine(directory,"山间日出.png")).Length);
            Test.Equal("山间日出",File.ReadAllText(Path.Combine(directory,"名称.txt")));
            Test.Equal("晨光，薄雾",File.ReadAllText(Path.Combine(directory,"提示词.txt")));
            Test.True(library.Materials.Single().Cover!.StartsWith("https://materials.launcher.local/"));
            Test.Equal(1,service.Request("library",JsonSerializer.SerializeToElement(new{})).Materials.Count);
        })),
        new("Materials rename and category move keep original bytes and extra files",()=>Run(service=>{
            Send(service,"category.save",new{id="cat",name="风景",parent=""});
            var first=Send(service,"material.save",new{id="one",name="原名",categoryId="",note="",cover=Image()});
            File.WriteAllText(Path.Combine(service.RootPath,"原名","保留.txt"),"用户资料");
            Send(service,"material.save",new{id="one",name="新名",categoryId="cat",note="新提示词",cover=first.Materials[0].Cover});
            var directory=Path.Combine(service.RootPath,"风景","新名");
            Test.True(!Directory.Exists(Path.Combine(service.RootPath,"原名")));
            Test.True(!File.Exists(Path.Combine(directory,"原名.png")));
            Test.Equal(700_000L,new FileInfo(Path.Combine(directory,"新名.png")).Length);
            Test.Equal("用户资料",File.ReadAllText(Path.Combine(directory,"保留.txt")));
            Test.Equal("新提示词",File.ReadAllText(Path.Combine(directory,"提示词.txt")));
        })),
        new("Materials category rename moves its complete hierarchy",()=>Run(service=>{
            Send(service,"category.save",new{id="cat",name="风景",parent=""});
            Send(service,"category.save",new{id="child",name="山",parent="cat"});
            Send(service,"material.save",new{id="one",name="日出",categoryId="child",note="",cover=Image()});
            Send(service,"category.save",new{id="cat",name="风光",parent=""});
            Test.True(File.Exists(Path.Combine(service.RootPath,"风光","山","日出","日出.png")));
            Test.True(!Directory.Exists(Path.Combine(service.RootPath,"风景")));
        })),
        new("Materials collisions and invalid Windows names preserve previous files",async()=>await RunAsync(async service=>{
            var first=Send(service,"material.save",new{id="one",name="原图",categoryId="",note="旧",cover=Image()});
            Directory.CreateDirectory(Path.Combine(service.RootPath,"占用"));
            File.WriteAllText(Path.Combine(service.RootPath,"占用","私人.txt"),"保留");
            await Test.ThrowsAsync<IOException>(()=>Task.Run(()=>Send(service,"material.save",new{id="one",name="占用",categoryId="",note="新",cover=first.Materials[0].Cover})));
            foreach(var name in new[]{"../逃逸","CON","con.png","带:冒号","尾点."," 名称","名称 "})
                await Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>Send(service,"material.save",new{id="bad",name,categoryId="",note="",cover=Image()})));
            Test.Equal("旧",File.ReadAllText(Path.Combine(service.RootPath,"原图","提示词.txt")));
            Test.Equal("保留",File.ReadAllText(Path.Combine(service.RootPath,"占用","私人.txt")));
        })),
        new("Materials deleting a category removes its complete tree and preserves siblings",()=>Run(service=>{
            Send(service,"category.save",new{id="cat",name="分类",parent=""});
            Send(service,"category.save",new{id="child",name="子分类",parent="cat"});
            Send(service,"category.save",new{id="other",name="保留分类",parent=""});
            Send(service,"material.save",new{id="one",name="图片",categoryId="cat",note="",cover=Image()});
            Send(service,"material.save",new{id="two",name="子图",categoryId="child",note="子提示词",cover=Image()});
            Send(service,"material.save",new{id="keep",name="保留",categoryId="other",note="",cover=Image()});
            var result=Send(service,"category.delete",new{id="cat"});
            Test.Equal("other",result.Categories.Single().Id);
            Test.Equal("keep",result.Materials.Single().Id);
            Test.True(!Directory.Exists(Path.Combine(service.RootPath,"分类")));
            Test.True(File.Exists(Path.Combine(service.RootPath,"保留分类","保留","保留.png")));
        })),
        new("Materials legacy import is durable and never resurrects deleted records",()=>Run(service=>{
            var legacy=new{version=1,categories=new[]{new{id="cat",name="分类",parent=""}},materials=new[]{new{id="one",name="旧图片",categoryId="cat",note="旧词",cover=Image()}}};
            Send(service,"import",legacy);
            Send(service,"material.delete",new{id="one"});
            var reloaded=new MaterialLibraryService(Directory.GetParent(service.RootPath)!.FullName);
            Test.Equal(0,Send(reloaded,"import",legacy).Materials.Count);
            Test.True(File.Exists(Path.Combine(service.RootPath,".library.json")));
        })),
        new("Materials revision prevents stale page overwrite",async()=>await RunAsync(async service=>{
            Send(service,"category.save",new{id="cat",name="分类",parent=""});
            await Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>service.Request("category.save",JsonSerializer.SerializeToElement(new{id="cat",name="覆盖",parent=""}),0)));
            Test.True(Directory.Exists(Path.Combine(service.RootPath,"分类")));
        })),
        new("Materials corrupt index is reported without replacing user data",async()=>await RunAsync(async service=>{
            File.WriteAllText(Path.Combine(service.RootPath,".library.json"),"{broken");
            await Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>Send(service,"library",new{})));
            Test.Equal("{broken",File.ReadAllText(Path.Combine(service.RootPath,".library.json")));
        })),
        new("Materials bridge allows image payload while retaining other command limits",async()=>{
            var message=JsonSerializer.Serialize(new{command="materials.request",payload=new{requestId="one",operation="material.save",body=new{cover=Image()}}});
            Test.Equal("materials.request",LauncherUiMessageParser.Parse(message).Command);
            await Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>LauncherUiMessageParser.Parse(JsonSerializer.Serialize(new{command="settings.setTheme",payload=new{value=Image()}}))));
        }),
        new("Materials unfinished rename is recovered after interruption",()=>Run(service=>{
            Send(service,"material.save",new{id="one",name="原图",categoryId="",note="词",cover=Image()});
            var directory=Path.Combine(service.RootPath,".transactions","interrupted");
            Directory.CreateDirectory(directory);
            var source=Path.Combine(service.RootPath,"原图");
            Directory.Move(source,Path.Combine(directory,"original"));
            File.WriteAllText(Path.Combine(directory,"journal.json"),JsonSerializer.Serialize(new{
                revision=2,moves=new[]{new{source="原图",destination=".transactions/interrupted/original"}}},Json));
            Test.Equal(1,Send(service,"library",new{}).Materials.Count);
            Test.True(File.Exists(Path.Combine(source,"原图.png")));
            Test.True(!Directory.Exists(directory));
        })),
        new("Materials old committed journal never rolls back later successful edits",()=>Run(service=>{
            Send(service,"material.save",new{id="one",name="原图",categoryId="",note="词",cover=Image()});
            var directory=Path.Combine(service.RootPath,".transactions","committed");
            Directory.CreateDirectory(Path.Combine(directory,"original"));
            File.WriteAllText(Path.Combine(directory,"journal.json"),JsonSerializer.Serialize(new{
                revision=1,moves=new[]{new{source="原图",destination=".transactions/committed/original"}}},Json));
            Send(service,"category.save",new{id="cat",name="分类",parent=""});
            Send(service,"library",new{});
            Test.True(File.Exists(Path.Combine(service.RootPath,"原图","原图.png")));
            Test.True(!Directory.Exists(directory));
        })),
        new("Materials image replacement keeps two documents and removes obsolete image",()=>Run(service=>{
            Send(service,"material.save",new{id="one",name="图片",categoryId="",note="旧",cover=Image()});
            Send(service,"material.save",new{id="one",name="图片",categoryId="",note="",cover=Image(800_000)});
            var directory=Path.Combine(service.RootPath,"图片");
            Test.Equal(800_000L,new FileInfo(Path.Combine(directory,"图片.png")).Length);
            Test.Equal("",File.ReadAllText(Path.Combine(directory,"提示词.txt")));
            Test.Equal(3,Directory.GetFiles(directory).Length);
        })),
        new("Materials confirmed category deletion includes extra files inside its directory",()=>Run(service=>{
            Send(service,"category.save",new{id="cat",name="分类",parent=""});
            File.WriteAllText(Path.Combine(service.RootPath,"分类","用户.txt"),"随分类删除");
            File.WriteAllText(Path.Combine(service.RootPath,"保留.txt"),"保留");
            Send(service,"category.delete",new{id="cat"});
            Test.True(!Directory.Exists(Path.Combine(service.RootPath,"分类")));
            Test.Equal("保留",File.ReadAllText(Path.Combine(service.RootPath,"保留.txt")));
        })),
        new("Materials recursive delete rolls back the whole tree when index commit fails",async()=>await RunAsync(async service=>{
            Send(service,"category.save",new{id="cat",name="分类",parent=""});
            Send(service,"category.save",new{id="child",name="子分类",parent="cat"});
            Send(service,"material.save",new{id="one",name="图片",categoryId="child",note="原提示词",cover=Image()});
            var index=Path.Combine(service.RootPath,".library.json");
            File.SetAttributes(index,FileAttributes.ReadOnly);
            try
            {
                await Test.ThrowsAsync<UnauthorizedAccessException>(()=>Task.Run(()=>Send(service,"category.delete",new{id="cat"})));
            }
            finally{File.SetAttributes(index,FileAttributes.Normal);}
            Test.Equal("原提示词",File.ReadAllText(Path.Combine(service.RootPath,"分类","子分类","图片","提示词.txt")));
            Test.Equal(2,Send(service,"library",new{}).Categories.Count);
        })),
        new("Materials deleted legacy subtree is not resurrected during unfinished migration",()=>Run(service=>{
            Send(service,"category.save",new{id="cat",name="分类",parent=""});
            Send(service,"category.save",new{id="child",name="子分类",parent="cat"});
            var original=new{id="one",name="图片",categoryId="child",note="",cover=Image()};
            Send(service,"material.save",original);
            Send(service,"category.delete",new{id="cat"});
            var result=Send(service,"import",new{version=1,
                categories=new[]{new{id="cat",name="分类",parent=""},new{id="child",name="子分类",parent="cat"}},
                materials=new[]{original}});
            Test.Equal(0,result.Materials.Count);
            Test.Equal(0,result.Categories.Count);
            Test.True(result.LegacyHandledIds.Contains("material:one"));
            Test.True(result.LegacyHandledIds.Contains("category:child"));
        })),
        new("Materials case-only rename with image replacement matches requested spelling",()=>Run(service=>{
            Send(service,"material.save",new{id="one",name="image",categoryId="",note="",cover=Image()});
            Send(service,"material.save",new{id="one",name="Image",categoryId="",note="",cover=Image(800_000)});
            Test.Equal("Image",Path.GetFileName(Directory.GetDirectories(service.RootPath).Single(path=>!Path.GetFileName(path).StartsWith('.'))));
            Test.True(Directory.GetFiles(Path.Combine(service.RootPath,"Image")).Any(path=>Path.GetFileName(path)=="Image.png"));
        })),
        new("Materials recovery conflict preserves the unique original backup",async()=>await RunAsync(async service=>{
            Send(service,"material.save",new{id="one",name="原图",categoryId="",note="原资料",cover=Image()});
            var directory=Path.Combine(service.RootPath,".transactions","conflict");
            Directory.CreateDirectory(directory);
            Directory.Move(Path.Combine(service.RootPath,"原图"),Path.Combine(directory,"original"));
            Directory.CreateDirectory(Path.Combine(service.RootPath,"原图"));
            File.WriteAllText(Path.Combine(service.RootPath,"原图","外部文件.txt"),"不覆盖");
            File.WriteAllText(Path.Combine(directory,"journal.json"),JsonSerializer.Serialize(new{
                revision=2,moves=new[]{new{source="原图",destination=".transactions/conflict/original"}}},Json));
            await Test.ThrowsAsync<IOException>(()=>Task.Run(()=>Send(service,"library",new{})));
            Test.True(File.Exists(Path.Combine(directory,"original","原图.png")));
            Test.Equal("不覆盖",File.ReadAllText(Path.Combine(service.RootPath,"原图","外部文件.txt")));
        })),
        new("Materials completed rollback is not repeated after partial cleanup",()=>Run(service=>{
            Send(service,"material.save",new{id="one",name="原图",categoryId="",note="词",cover=Image()});
            var directory=Path.Combine(service.RootPath,".transactions","rolled-back");
            Directory.CreateDirectory(directory);
            File.WriteAllText(Path.Combine(directory,"journal.json"),JsonSerializer.Serialize(new{
                revision=2,phase="rolledBack",moves=new[]{
                    new{source="原图",destination=".transactions/rolled-back/original",undone=true},
                    new{source=".transactions/rolled-back/stage",destination="原图",undone=true}
                }},Json));
            Send(service,"library",new{});
            Test.True(File.Exists(Path.Combine(service.RootPath,"原图","原图.png")));
        })),
        new("Materials partially recorded rollback resumes without moving restored original",()=>Run(service=>{
            Send(service,"material.save",new{id="one",name="原图",categoryId="",note="词",cover=Image()});
            var directory=Path.Combine(service.RootPath,".transactions","rolling-back");
            Directory.CreateDirectory(directory);
            File.WriteAllText(Path.Combine(directory,"journal.json"),JsonSerializer.Serialize(new{
                revision=2,phase="rollingBack",moves=new[]{
                    new{source="原图",destination=".transactions/rolling-back/original",undone=false},
                    new{source=".transactions/rolling-back/stage",destination="原图",undone=true}
                }},Json));
            Send(service,"library",new{});
            Test.True(File.Exists(Path.Combine(service.RootPath,"原图","原图.png")));
        })),
        new("Materials failed legacy migration never resurrects deleted imported entries",async()=>await RunAsync(async service=>{
            var legacy=new{version=1,categories=Array.Empty<object>(),materials=new[]{
                new{id="first",name="已导入",categoryId="",note="",cover=Image()},
                new{id="second",name="冲突项",categoryId="",note="",cover=Image()}
            }};
            Directory.CreateDirectory(Path.Combine(service.RootPath,"冲突项"));
            await Test.ThrowsAsync<IOException>(()=>Task.Run(()=>Send(service,"import",legacy)));
            Send(service,"material.delete",new{id="first"});
            Directory.Delete(Path.Combine(service.RootPath,"冲突项"));
            var reloaded=new MaterialLibraryService(Directory.GetParent(service.RootPath)!.FullName);
            var result=Send(reloaded,"import",legacy);
            Test.True(result.Materials.All(item=>item.Id!="first"));
            Test.Equal("second",result.Materials.Single().Id);
        })),
        new("Materials actual index commit failure restores the original and remains reloadable",async()=>await RunAsync(async service=>{
            var first=Send(service,"material.save",new{id="one",name="原图",categoryId="",note="原提示词",cover=Image()});
            var index=Path.Combine(service.RootPath,".library.json");
            File.SetAttributes(index,FileAttributes.ReadOnly);
            try
            {
                await Test.ThrowsAsync<UnauthorizedAccessException>(()=>Task.Run(()=>Send(service,"material.save",
                    new{id="one",name="改名",categoryId="",note="不应提交",cover=first.Materials[0].Cover})));
            }
            finally{File.SetAttributes(index,FileAttributes.Normal);}
            Test.True(File.Exists(Path.Combine(service.RootPath,"原图","原图.png")));
            Test.Equal("原提示词",File.ReadAllText(Path.Combine(service.RootPath,"原图","提示词.txt")));
            Test.True(!Directory.Exists(Path.Combine(service.RootPath,"改名")));
            Test.Equal("原图",Send(service,"library",new{}).Materials.Single().Name);
        })),
        new("Materials interrupted legacy import respects deleted parent and child categories",async()=>await RunAsync(async service=>{
            var legacy=new{version=1,categories=new[]{new{id="parent",name="父分类",parent=""},new{id="child",name="子分类",parent="parent"}},
                materials=new[]{new{id="one",name="图片",categoryId="child",note="",cover="data:image/invalid;base64,broken"}}};
            await Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>Send(service,"import",legacy)));
            Send(service,"category.delete",new{id="child"});
            Send(service,"category.delete",new{id="parent"});
            var result=Send(service,"import",legacy);
            Test.Equal(0,result.Categories.Count);
            Test.Equal(0,result.Materials.Count);
            Test.True(result.LegacyImported);
        })),
        new("Materials inherited unmarked import can be deleted without later resurrection",()=>Run(service=>{
            var material=new{id="one",name="旧图片",categoryId="",note="",cover=Image()};
            Send(service,"material.save",material);
            Send(service,"material.delete",new{id="one"});
            var result=Send(service,"import",new{version=1,categories=Array.Empty<object>(),materials=new[]{material}});
            Test.Equal(0,result.Materials.Count);
        })),
        new("Materials legacy asset and handled identity commit in the same revision",()=>Run(service=>{
            var result=Send(service,"import",new{version=1,categories=Array.Empty<object>(),
                materials=new[]{new{id="one",name="旧图片",categoryId="",note="",cover=Image()}}});
            Test.True(result.LegacyHandledIds.Contains("material:one"));
            Test.Equal(2L,result.Revision);
        })),
        new("Materials category cover follows rename and supports removal",()=>Run(service=>{
            var created=Send(service,"category.save",new{id="cat",name="风景",parent="",cover=Image(4096)});
            var cover=created.Categories.Single().Cover!;
            Test.True(cover.StartsWith("https://materials.launcher.local/"));
            Test.True(File.Exists(Path.Combine(service.RootPath,"风景",".category-cover.png")));
            Send(service,"category.save",new{id="cat",name="风光",parent="",cover});
            Test.True(File.Exists(Path.Combine(service.RootPath,"风光",".category-cover.png")));
            var unchanged=Send(service,"category.save",new{id="cat",name="风光",parent=""});
            Test.True(unchanged.Categories.Single().Cover!=null);
            var removed=Send(service,"category.save",new{id="cat",name="风光",parent="",cover=""});
            Test.True(removed.Categories.Single().Cover==null);
            Test.True(!File.Exists(Path.Combine(service.RootPath,"风光",".category-cover.png")));
        }))
    ];
    private static Task Run(Action<MaterialLibraryService> action)=>RunAsync(service=>{action(service);return Task.CompletedTask;});
    private static async Task RunAsync(Func<MaterialLibraryService,Task> action)
    {
        var root=Test.Fixture("materials");
        try{await action(new MaterialLibraryService(root));}
        finally{Directory.Delete(root,true);}
    }
}
