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
                var native = NativeLauncherBackend.ConfigRead(Path.GetFullPath(path));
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
            var content = JsonSerializer.Serialize(settings, Json);
            if (NativeLauncherBackend.NativeAvailable)
            {
                ct.ThrowIfCancellationRequested();
                NativeLauncherBackend.ConfigSave(Path.GetFullPath(path), content);
                return;
            }

            var temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!);
                await File.WriteAllTextAsync(temp, content, ct);
                if (File.Exists(path)) File.Copy(path, path + ".bak", true);
                File.Move(temp, path, true);
            }
            finally { if (File.Exists(temp)) File.Delete(temp); }
        }
        finally { gate.Release(); }
    }
}

public static class LauncherNativeBackend
{
    public static void EnsureAvailable() => NativeLauncherBackend.EnsureAvailable();
}
