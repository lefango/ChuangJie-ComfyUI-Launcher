using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed record LauncherUiMessage(string Command,JsonElement Payload);

public static class LauncherUiMessageParser
{
    public const int MaxMessageLength=16*1024;
    public const int MaxLoraMessageLength=4*1024*1024;
    public const int MaxMaterialMessageLength=96*1024*1024;
    public const int MaxAiMessageLength=256*1024;
    private static readonly HashSet<string> Commands=new(StringComparer.Ordinal)
    {
        "window.minimize","window.maximize","window.close","window.drag",
        "progress.cancel",
        "components.refresh","components.install","components.package","components.rollback",
        "attention.check","attention.install",
        "launcher.start","launcher.stop","launcher.checkUpdate","launcher.openComfy","device.status",
        "folder.open","settings.setTheme","settings.setValue","settings.reset","settings.openData","settings.showLaunchCommand",
        "environment.check","environment.add","environment.create","environment.select","environment.save","environment.remove","environment.exportSnapshot","environment.testMirror",
        "packages.refresh","packages.install","packages.installCore","packages.uninstall","packages.installRequirements","packages.installTorch","packages.installWheel",
        "patches.refresh","patches.update","kernel.installFirst","kernel.refresh","kernel.switch",
        "plugins.refresh","plugins.install","plugins.enable","plugins.disable","plugins.update","plugins.switch","plugins.uninstall","plugins.confirmSwitch","plugins.cancelSwitch",
        "console.clear","console.save","console.cancel","console.stop",
        "extensions.refresh","extensions.open","extensions.execute","lora.request","models.move","mirrors.save","mirrors.test","materials.request","output.request","shares.request",
        "ai.configs.get","ai.configs.save","ai.models.list","ai.config.test","ai.chat",
        // Tela canvas actions are routed through the same trusted WebView bridge.
        // Keep asset import in this allowlist even though its files arrive as
        // WebView additional objects instead of JSON payload data.
        "tela.status","tela.models","tela.assets","tela.render","tela.cancel",
        "tela.checkUpdates","tela.installVersion","tela.importAsset","tela.favoriteOutput"
    };

    public static bool IsTrustedSource(string source)
        =>Uri.TryCreate(source,UriKind.Absolute,out var uri)
            &&uri.Scheme==Uri.UriSchemeHttps
            &&uri.Host.Equals("launcher.local",StringComparison.OrdinalIgnoreCase)
            &&uri.Port==443
            &&string.IsNullOrEmpty(uri.UserInfo);

    public static LauncherUiMessage Parse(string json)
    {
        if(string.IsNullOrWhiteSpace(json)||json.Length>MaxMaterialMessageLength)throw new InvalidDataException("页面操作消息为空或超过长度限制。");
        try
        {
            using var document=JsonDocument.Parse(json,new JsonDocumentOptions{MaxDepth=12,CommentHandling=JsonCommentHandling.Disallow,AllowTrailingCommas=false});
            var root=document.RootElement;
            if(root.ValueKind!=JsonValueKind.Object)throw new InvalidDataException("页面操作消息必须是 JSON 对象。");
            foreach(var property in root.EnumerateObject())
                if(property.Name is not ("command" or "payload"))throw new InvalidDataException("页面操作消息包含未声明字段。");
            if(!root.TryGetProperty("command",out var command)||command.ValueKind!=JsonValueKind.String)
                throw new InvalidDataException("页面操作消息缺少有效命令。");
            var name=command.GetString()!;
            var maximum=name switch
            {
                "materials.request" or "shares.request"=>MaxMaterialMessageLength,
                "lora.request"=>MaxLoraMessageLength,
                "ai.configs.save" or "ai.chat"=>MaxAiMessageLength,
                "tela.render"=>256*1024,
                _=>MaxMessageLength
            };
            if(json.Length>maximum)throw new InvalidDataException("页面操作消息超过长度限制。");
            if(!Commands.Contains(name))throw new InvalidDataException("页面操作命令未授权："+name);
            var payload=root.TryGetProperty("payload",out var value)?value:JsonDocument.Parse("{}").RootElement;
            if(payload.ValueKind!=JsonValueKind.Object)throw new InvalidDataException("页面操作参数必须是 JSON 对象。");
            return new(name,payload.Clone());
        }
        catch(JsonException ex){throw new InvalidDataException("页面操作消息不是有效 JSON。",ex);}
    }
}
