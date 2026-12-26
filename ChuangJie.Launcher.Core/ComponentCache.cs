using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed class ComponentCache(string directory)
{
    private static readonly JsonSerializerOptions Json=new(JsonSerializerDefaults.Web);
    private sealed record Entry(int Schema,string Key,ComponentPageState Page);
    public static string Identity(EnvironmentProfile p,NetworkSettings network)
        =>Hash(string.Join("\n","components-v1",p.Id,Full(p.RootPath),Full(p.ComfyPath),Full(p.PythonPath),Full(p.GitPath),
            RuntimeInformation.OSDescription,RuntimeInformation.ProcessArchitecture,network.PipIndexUrl,network.ProxyAddress,
            "nuget.org/python|git-for-windows/git|pytorch.org/previous-versions"));
    private static string Full(string path)=>string.IsNullOrWhiteSpace(path)?"":Path.GetFullPath(path).ToUpperInvariant();
    private static string Hash(string value)=>Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(value))).ToLowerInvariant();
    private string FilePath(string component,string key)=>Path.Combine(directory,Hash(component+"|"+key)+".json");
    public ComponentPageState? Load(string component,string key)
    {
        try
        {
            var entry=JsonSerializer.Deserialize<Entry>(File.ReadAllText(FilePath(component,key)),Json);
            if(entry is not {Schema:1,Page:not null}||entry.Key!=key||entry.Page.Key!=key||entry.Page.Component!=component||entry.Page.Options==null)return null;
            return entry.Page with{Loading=false,Error=null};
        }
        catch(Exception ex)when(ex is IOException or UnauthorizedAccessException or JsonException or NotSupportedException){return null;}
    }
    public void Save(ComponentPageState page)
    {
        Directory.CreateDirectory(directory);var path=FilePath(page.Component,page.Key);var temp=path+"."+Guid.NewGuid().ToString("N")+".tmp";
        try
        {
            File.WriteAllText(temp,JsonSerializer.Serialize(new Entry(1,page.Key,page with{Loading=false,Error=null}),Json));
            File.Move(temp,path,true);
        }
        finally{if(File.Exists(temp))File.Delete(temp);}
    }
}
