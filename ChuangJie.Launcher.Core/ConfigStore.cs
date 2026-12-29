using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed class ConfigStore(string path)
{
    private readonly SemaphoreSlim gate = new(1, 1);
    private static readonly JsonSerializerOptions Json = new() { WriteIndented = true, PropertyNameCaseInsensitive = true };
    public async Task<AppSettings> LoadAsync(CancellationToken ct = default)
    {
        await gate.WaitAsync(ct);
        try
        {
            ct.ThrowIfCancellationRequested();
            string content;
            if (NativeLauncherBackend.NativeAvailable)
            {
                ct.ThrowIfCancellationRequested();
                var fullPath = Path.GetFullPath(path);
                var supportsSchemaLoad = NativeLauncherBackend.SupportsOperation("config.schema.load");
                ct.ThrowIfCancellationRequested();
                if (supportsSchemaLoad)
                {
                    try
                    {
                        using var response = NativeLauncherBackend.Invoke(JsonSerializer.Serialize(
                            new { op = "config.schema.load", path = fullPath }));
                        return ReadSchemaSettings(response.RootElement);
                    }
                    catch (NativeLauncherException ex) when (ex.Code == "invalid_config")
                    {
                        throw new InvalidDataException($"配置文件损坏，原文件已保留：{path}", ex);
                    }
                }

                var native = NativeLauncherBackend.ConfigRead(fullPath);
                if (!native.Exists) return new();
                content = native.Content ?? string.Empty;
            }
            else
            {
                if (!File.Exists(path)) return new();
                content = await File.ReadAllTextAsync(path, ct);
            }

            try
            {
                var settings = JsonSerializer.Deserialize<AppSettings>(content, Json) ?? throw new JsonException("空配置");
                if (settings.SchemaVersion != 1 || settings.Profiles == null || settings.Network == null) throw new JsonException("不支持的配置格式");
                settings.Ai ??= new();
                settings.Ai.Configs ??= [];
                return settings;
            }
            catch (JsonException ex) { throw new InvalidDataException($"配置文件损坏，原文件已保留：{path}", ex); }
        }
        finally { gate.Release(); }
    }
    public async Task SaveAsync(AppSettings settings, CancellationToken ct = default)
    {
        await gate.WaitAsync(ct);
        try
        {
            ct.ThrowIfCancellationRequested();
            if (NativeLauncherBackend.NativeAvailable)
            {
                var fullPath = Path.GetFullPath(path);
                if (NativeLauncherBackend.SupportsOperation("config.schema.save"))
                {
                    var request = JsonSerializer.Serialize(
                        new { op = "config.schema.save", path = fullPath, settings }, Json);
                    ct.ThrowIfCancellationRequested();
                    try
                    {
                        using var response = NativeLauncherBackend.Invoke(request);
                    }
                    catch (NativeLauncherException ex) when (ex.Code == "invalid_config")
                    {
                        throw new InvalidDataException($"配置内容不符合 schema：{path}", ex);
                    }
                    return;
                }

                var content = JsonSerializer.Serialize(settings, Json);
                ct.ThrowIfCancellationRequested();
                NativeLauncherBackend.ConfigSave(fullPath, content);
                return;
            }

            var managedContent = JsonSerializer.Serialize(settings, Json);
            var temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!);
                await File.WriteAllTextAsync(temp, managedContent, ct);
                if (File.Exists(path)) File.Copy(path, path + ".bak", true);
                File.Move(temp, path, true);
            }
            finally { if (File.Exists(temp)) File.Delete(temp); }
        }
        finally { gate.Release(); }
    }

    private static AppSettings ReadSchemaSettings(JsonElement response)
    {
        if (!response.TryGetProperty("exists", out var exists)
            || exists.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
            throw new InvalidOperationException("Native config.schema.load 响应缺少有效 exists 字段。");
        if (!response.TryGetProperty("settings", out var settingsValue)
            || settingsValue.ValueKind != JsonValueKind.Object)
            throw new InvalidOperationException("Native config.schema.load 响应缺少 settings 对象。");

        AppSettings settings;
        try
        {
            settings = settingsValue.Deserialize<AppSettings>(Json)
                ?? throw new InvalidOperationException("Native config.schema.load 响应的 settings 为空。");
        }
        catch (JsonException ex)
        {
            throw new InvalidOperationException("Native config.schema.load 响应的 settings 格式无效。", ex);
        }

        if (settings.SchemaVersion != 1 || settings.Profiles is null || settings.Network is null)
            throw new InvalidOperationException("Native config.schema.load 响应的 settings 不符合 schema version 1。");
        settings.Ai ??= new();
        settings.Ai.Configs ??= [];
        return settings;
    }
}

public static class LauncherNativeBackend
{
    public static void EnsureAvailable() => NativeLauncherBackend.EnsureAvailable();
}
