using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public static class PreferenceImporter
{
    public static string Import(EnvironmentProfile profile)
    {
        var file = Path.Combine(profile.RootPath, ".launcher", "preference.json");
        using var json = JsonDocument.Parse(File.ReadAllText(file));
        if (!json.RootElement.TryGetProperty("args", out var args) || args.ValueKind != JsonValueKind.Object)
            throw new InvalidDataException("绘世配置缺少 args 对象");
        var value = profile.Launch with { ExtraArguments = [..profile.Launch.ExtraArguments] };
        bool Flag(string key) => args.TryGetProperty(key, out var x) && x.ValueKind == JsonValueKind.True;
        string? Text(string key) => args.TryGetProperty(key, out var x) && x.ValueKind == JsonValueKind.String ? x.GetString() : null;
        if (Text("server_name") is { Length: > 0 } host) value.Host = host;
        else if (Flag("listen")) value.Host = "0.0.0.0";
        if (args.TryGetProperty("port", out var port) && port.TryGetInt32(out var p)) value.Port = p;
        foreach (var mode in new[] { "highvram", "normalvram", "lowvram", "novram" }) if (Flag(mode)) value.VramMode = mode;
        if (Flag("cpu")) value.Device = "cpu";
        if (Flag("force_fp32")) value.Precision = "fp32";
        else if (Flag("force_fp16")) value.Precision = "fp16";
        if (Flag("disable_xformers")) value.Attention = "disable-xformers";
        if (Flag("use_pytorch_cross_attention")) value.Attention = "pytorch";
        value.DisableCustomNodes = Flag("disable_all_custom_nodes");
        value.DisableCudaMalloc = Flag("disable_cuda_malloc");
        if (Text("preview_method") is "none" or "auto" or "latent2rgb" or "taesd") value.PreviewMethod = Text("preview_method")!;
        _ = LaunchService.BuildArguments(profile with { Launch = value });
        profile.Launch = value;
        return "已只读导入绘世兼容的启动设置；代理、未知参数及补丁未自动导入。原配置未改动。";
    }
}
