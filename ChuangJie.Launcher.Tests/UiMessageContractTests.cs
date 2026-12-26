using System.Text.Json;
using System.Text.RegularExpressions;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class UiMessageContractTests
{
    public static IEnumerable<TestCase> Cases =>
    [new("web UI message bridge accepts declared commands and rejects unknown or malformed messages",MessageContract),
     new("every literal React action is accepted by the native command contract",MarkupCommands),
     new("web UI message bridge trusts only the mapped HTTPS origin",TrustedOrigin),
     new("canvas grants loopback access only to the active ComfyUI origin",CanvasLoopbackPermission),
     new("web UI message bridge accepts Tela output favorite with an output name",TelaFavoriteCommand),
     new("web UI message bridge rejects every retired local AI command",RejectRetiredAiCommands)];

    private static Task TelaFavoriteCommand()
    {
        var message=LauncherUiMessageParser.Parse("{\"command\":\"tela.favoriteOutput\",\"payload\":{\"name\":\"tela_20261225.mp4\"}}");
        Test.Equal("tela.favoriteOutput",message.Command);
        Test.Equal("tela_20261225.mp4",message.Payload.GetProperty("name").GetString());
        Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>LauncherUiMessageParser.Parse("{\"command\":\"tela.favoriteOutputs\",\"payload\":{}}"))).GetAwaiter().GetResult();
        return Task.CompletedTask;
    }

    private static Task MessageContract()
    {
        var message=LauncherUiMessageParser.Parse("{\"command\":\"kernel.refresh\",\"payload\":{}}");
        Test.Equal("kernel.refresh",message.Command);
        Test.True(message.Payload.ValueKind==JsonValueKind.Object);
        var firstInstall=LauncherUiMessageParser.Parse("{\"command\":\"kernel.installFirst\",\"payload\":{}}");
        Test.Equal("kernel.installFirst",firstInstall.Command);
        Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>LauncherUiMessageParser.Parse("{\"command\":\"process.start-anything\",\"payload\":{}}"))).GetAwaiter().GetResult();
        Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>LauncherUiMessageParser.Parse("{\"command\":\"launcher.start\",\"payload\":{\"path\":\"C:\\\\Users\"},\"script\":\"alert(1)\"}"))).GetAwaiter().GetResult();
        Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>LauncherUiMessageParser.Parse("[]"))).GetAwaiter().GetResult();
        return Task.CompletedTask;
    }

    private static Task MarkupCommands()
    {
        var sourceRoot=new DirectoryInfo(AppContext.BaseDirectory);
        while(sourceRoot!=null&&!File.Exists(Path.Combine(sourceRoot.FullName,"ChuangJie.Launcher.App","ChuangJie.Launcher.App.csproj")))sourceRoot=sourceRoot.Parent!;
        if(sourceRoot==null)throw new DirectoryNotFoundException("Could not locate the launcher source root.");
        var files=Directory.GetFiles(Path.Combine(sourceRoot.FullName,"frontend","src"),"*.*",SearchOption.AllDirectories)
            .Where(path=>path.EndsWith(".tsx",StringComparison.Ordinal)||path.EndsWith(".ts",StringComparison.Ordinal));
        var commands=new HashSet<string>(StringComparer.Ordinal);
        foreach(var file in files)
        foreach(Match match in Regex.Matches(File.ReadAllText(file),"(?:data-command=|sendCommand\\()\"([a-z]+(?:\\.[A-Za-z]+)+)\""))
        {
            commands.Add(match.Groups[1].Value);
        }
        Test.True(commands.Count>=30,"React command coverage unexpectedly empty.");
        foreach(var command in commands)
        {
            var json=JsonSerializer.Serialize(new {command,payload=new {}});
            LauncherUiMessageParser.Parse(json);
        }
        return Task.CompletedTask;
    }

    private static Task TrustedOrigin()
    {
        Test.True(LauncherUiMessageParser.IsTrustedSource("https://launcher.local/index.html"));
        Test.True(!LauncherUiMessageParser.IsTrustedSource("https://example.com/index.html"));
        Test.True(!LauncherUiMessageParser.IsTrustedSource("http://launcher.local/index.html"));
        Test.True(!LauncherUiMessageParser.IsTrustedSource("file:///C:/launcher/index.html"));
        var drag=LauncherUiMessageParser.Parse("{\"command\":\"window.drag\",\"payload\":{}}");
        Test.Equal("window.drag",drag.Command);
        foreach(var command in new[]{"ai.configs.get","ai.configs.save","ai.models.list","ai.config.test","ai.chat"})
        {
            var message=LauncherUiMessageParser.Parse(JsonSerializer.Serialize(new{command,payload=new{}}));
            Test.Equal(command,message.Command);
        }
        var onlineChat=JsonSerializer.Serialize(new{command="ai.chat",payload=new{messages=new[]{new{role="user",content=new string('x',20_000)}}}});
        Test.True(onlineChat.Length>LauncherUiMessageParser.MaxMessageLength);
        Test.Equal("ai.chat",LauncherUiMessageParser.Parse(onlineChat).Command);
        return Task.CompletedTask;
    }

    private static Task CanvasLoopbackPermission()
    {
        var comfyAddress=new Uri("http://127.0.0.1:8188/");
        Test.True(ComfyCanvasPermissionPolicy.AllowsLoopbackNetwork("http://127.0.0.1:8188/",comfyAddress,false));
        Test.True(ComfyCanvasPermissionPolicy.AllowsLoopbackNetwork("https://launcher.local/index.html",comfyAddress,true));
        Test.True(!ComfyCanvasPermissionPolicy.AllowsLoopbackNetwork("http://127.0.0.1:8189/",comfyAddress,false));
        Test.True(!ComfyCanvasPermissionPolicy.AllowsLoopbackNetwork("https://localhost:8188/",comfyAddress,false));
        Test.True(!ComfyCanvasPermissionPolicy.AllowsLoopbackNetwork("https://launcher.local/index.html",new Uri("http://192.168.1.20:8188/"),true));
        Test.True(!ComfyCanvasPermissionPolicy.AllowsLoopbackNetwork("http://127.0.0.1:8188/",null,false));
        return Task.CompletedTask;
    }

    private static async Task RejectRetiredAiCommands()
    {
        foreach(var command in new[]{
            "ai.chat.local","localAi.status","localAi.install","localAi.uninstall","localAi.cancel","localAi.versions",
            "localAi.assets.status","localAi.assets.install","localAi.assets.cancel","localAi.assets.cleanup",
            "localAi.settings.get","localAi.settings.save","localAi.runtime.status","localAi.runtime.start","localAi.runtime.stop"})
        {
            var json=JsonSerializer.Serialize(new{command,payload=new{requestId="retired-command"}});
            await Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>LauncherUiMessageParser.Parse(json)));
        }
    }
}
