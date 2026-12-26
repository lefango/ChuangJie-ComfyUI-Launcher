using ChuangJie.Launcher.Core;
namespace ChuangJie.Launcher.Tests;
public static class PreferenceTests
{
    public static IEnumerable<TestCase> Cases=>[new("compatibility/import preserves original file",Import)];
    private static Task Import()
    {
        var root=Test.Fixture("preference");Directory.CreateDirectory(Path.Combine(root,".launcher"));var path=Path.Combine(root,".launcher","preference.json");
        const string json="""{"args":{"listen":true,"server_name":"0.0.0.0","port":8899,"lowvram":true},"network_preference":{"proxy_address":"http://127.0.0.1:7890"}}""";
        File.WriteAllText(path,json);var p=new EnvironmentProfile{RootPath=root};PreferenceImporter.Import(p);Test.Equal("0.0.0.0",p.Launch.Host);Test.Equal(8899,p.Launch.Port);Test.Equal("lowvram",p.Launch.VramMode);Test.Equal(json,File.ReadAllText(path));return Task.CompletedTask;
    }
}
