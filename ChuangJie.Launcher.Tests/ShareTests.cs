using System.Text.Json;
using System.Text.Json.Nodes;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class ShareTests
{
    private static MaterialLibrary Library() => new()
    {
        Categories=[new("root","根",""),new("child","子","root"),new("other","其他","")],
        Materials=[new("a","A","root","",null,"1"),new("b","B","child","",null,"1"),new("c","C","other","",null,"1")]
    };

    private static ShareSelection Selection(bool all,string[] included,string[] excluded) => new(all,
        included.ToDictionary(id => id,_ => true),excluded.ToDictionary(id => id,_ => false));

    public static IEnumerable<TestCase> Cases =>
    [
        new("Shares category selection includes descendants and dynamic items",()=>{
            var snapshot=Selection(false,["root"],[]).Apply(Library());
            Test.Equal("a,b",string.Join(",",snapshot.Materials.Select(item => item.Id)));
            Test.Equal("root,child",string.Join(",",snapshot.Categories.Select(item => item.Id)));
            var grown=Library() with { Materials=[..Library().Materials,new("d","D","child","",null,"1")] };
            Test.True(Selection(false,["root"],[]).Apply(grown).Materials.Any(item => item.Id=="d"));
            return Task.CompletedTask;
        }),
        new("Shares explicit material exclusion overrides folder selection",()=>{
            var snapshot=new ShareSelection(false,new(){["root"]=true},new(){["b"]=false}).Apply(Library());
            Test.Equal("a",string.Join(",",snapshot.Materials.Select(item => item.Id)));
            var all=new ShareSelection(true,new(){["other"]=false},new()).Apply(Library());
            Test.Equal("a,b",string.Join(",",all.Materials.Select(item => item.Id)));
            return Task.CompletedTask;
        }),
        new("Shares store verifies passwords, reuses defaults, cancels, edits and expires",async()=>{
            var directory=Test.Fixture("shares");
            try
            {
                var store=new MaterialShareStore(directory,value => value,value => value);
                var share=store.Create(Selection(false,["root"],[]),2,"hours","备注","secret",false);
                Test.True(share.VerifyPassword("secret"));
                Test.True(!share.VerifyPassword("wrong"));
                Test.True(store.List().Defaults.ProtectedPassword=="secret");
                var reused=store.Create(Selection(true,[],[]),30,"minutes","","",true);
                Test.True(reused.VerifyPassword("secret"));
                Test.True(reused.HasPassword);
                var plain=store.Create(Selection(true,[],[]),1,"hours","","",false);
                Test.True(!plain.HasPassword);
                store.Change(share.Token,"cancel");
                Test.True(store.Find(share.Token)==null);
                var edited=store.List().Shares.Single(item => item.Token==reused.Token);
                store.Change(edited.Token,"edit",Selection(false,["other"],[]));
                Test.Equal("other",string.Join(",",store.Find(edited.Token)!.Selection.Categories.Keys));
                var path=Path.Combine(directory,"shares.json");
                var json=JsonNode.Parse(await File.ReadAllTextAsync(path))!;
                foreach (var record in json["shares"]!.AsArray())
                    if (record!["token"]!.GetValue<string>()==plain.Token) record["expiresAt"]=DateTimeOffset.UtcNow.AddMinutes(-1).ToString("O");
                await File.WriteAllTextAsync(path,json.ToJsonString());
                Test.True(store.List().Shares.All(item => item.Token!=plain.Token));
            }
            finally { Directory.Delete(directory,true); }
        })
    ];
}
