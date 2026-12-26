using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed class PluginListCache(string directory)
{
    private sealed record Snapshot(int SchemaVersion,string ProfileId,string ComfyPath,PluginInfo[] Plugins);
    private string CachePath(EnvironmentProfile profile)
        =>Path.Combine(directory,Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(profile.Id)))+".json");
    public IReadOnlyList<PluginInfo> Load(EnvironmentProfile profile)
    {
        try
        {
            var path=CachePath(profile);
            if(!File.Exists(path))return [];
            var snapshot=JsonSerializer.Deserialize<Snapshot>(File.ReadAllText(path));
            if(snapshot is not {SchemaVersion:1 or 2,Plugins:not null}||snapshot.ProfileId!=profile.Id
                ||!Path.GetFullPath(snapshot.ComfyPath).Equals(Path.GetFullPath(profile.ComfyPath),StringComparison.OrdinalIgnoreCase))
                return [];
            return snapshot.SchemaVersion==2?snapshot.Plugins:
                snapshot.Plugins.Select(plugin=>plugin with{UpdatedAt=plugin.IsGit?"未知":"—"}).ToArray();
        }
        catch(Exception ex)when(ex is IOException or UnauthorizedAccessException or JsonException or ArgumentException)
        {return [];}
    }
    public void Save(EnvironmentProfile profile,IReadOnlyList<PluginInfo> plugins)
    {
        Directory.CreateDirectory(directory);
        var path=CachePath(profile);var temp=path+"."+Guid.NewGuid().ToString("N")+".tmp";
        try
        {
            File.WriteAllText(temp,JsonSerializer.Serialize(new Snapshot(2,profile.Id,Path.GetFullPath(profile.ComfyPath),plugins.ToArray())));
            File.Move(temp,path,true);
        }
        finally{if(File.Exists(temp))File.Delete(temp);}
    }
}
