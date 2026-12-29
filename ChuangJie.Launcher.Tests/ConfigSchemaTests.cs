using System.Text;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class ConfigSchemaTests
{
    private const string ExpectedConfigModeEnvironmentVariable = "CHUANGJIE_TEST_CONFIG_NATIVE_MODE";

    public static IEnumerable<TestCase> Cases =>
    [
        new("core/config schema returns defaults for a missing file", MissingConfiguration),
        new("core/config schema reads BOM UTF-8, case-insensitive fields, and LocalAi", ReadsLegacyCompatibleConfiguration),
        new("core/config schema rejects invalid files without overwriting them", RejectsInvalidConfiguration),
        new("core/config schema save backs up exact old bytes and roundtrips", SavesWithBackup),
    ];

    private static async Task MissingConfiguration()
    {
        AssertConnectionMode();

        await WithTemporaryDirectory(async directory =>
        {
            var path = Path.Combine(directory, "中文", "settings.json");
            var loaded = await new ConfigStore(path).LoadAsync();

            Test.Equal(1, loaded.SchemaVersion);
            Test.Equal(0, loaded.Profiles.Count);
            Test.True(loaded.Network is not null);
            Test.True(!File.Exists(path));
            Test.True(!Directory.Exists(Path.GetDirectoryName(path)));
        });
    }

    private static async Task ReadsLegacyCompatibleConfiguration()
    {
        AssertConnectionMode();

        await WithTemporaryDirectory(async directory =>
        {
            var path = Path.Combine(directory, "配置", "settings.json");
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            const string json = """{"SCHEMAVERSION":1,"PROFILES":[{"NAME":"旧字段中文"}],"NETWORK":{},"AI":{},"LOCALAI":{"Provider":"legacy","Token":"保留"}}""";
            var utf8 = new UTF8Encoding(encoderShouldEmitUTF8Identifier: true);
            byte[] content = [.. utf8.GetPreamble(), .. utf8.GetBytes(json)];
            await File.WriteAllBytesAsync(path, content);

            var loaded = await new ConfigStore(path).LoadAsync();

            Test.Equal("旧字段中文", loaded.Profiles[0].Name);
            Test.True(loaded.Ai is not null && loaded.Ai.Configs is not null);
            Test.Equal(JsonValueKind.Object, loaded.LegacyLocalAiConfig.ValueKind);
            Test.Equal("legacy", loaded.LegacyLocalAiConfig.GetProperty("Provider").GetString());
            Test.Equal("保留", loaded.LegacyLocalAiConfig.GetProperty("Token").GetString());
        });
    }

    private static async Task RejectsInvalidConfiguration()
    {
        AssertConnectionMode();

        await WithTemporaryDirectory(async directory =>
        {
            var cases = new[]
            {
                ("broken.json", "{ this is not json"),
                ("unsupported-schema.json", """{"SchemaVersion":99,"Profiles":[],"Network":{}}"""),
            };

            foreach (var (fileName, content) in cases)
            {
                var path = Path.Combine(directory, fileName);
                var originalBytes = Encoding.UTF8.GetBytes(content);
                await File.WriteAllBytesAsync(path, originalBytes);

                await Test.ThrowsAsync<InvalidDataException>(() => new ConfigStore(path).LoadAsync());

                var retainedBytes = await File.ReadAllBytesAsync(path);
                Test.True(originalBytes.SequenceEqual(retainedBytes), $"Configuration changed after rejecting {fileName}.");
            }
        });
    }

    private static async Task SavesWithBackup()
    {
        AssertConnectionMode();

        await WithTemporaryDirectory(async directory =>
        {
            var path = Path.Combine(directory, "settings.json");
            var oldJson = Encoding.UTF8.GetBytes("""{"SchemaVersion":1,"Profiles":[],"Network":{}}""");
            byte[] oldBytes = [.. new UTF8Encoding(encoderShouldEmitUTF8Identifier: true).GetPreamble(), .. oldJson];
            await File.WriteAllBytesAsync(path, oldBytes);

            var store = new ConfigStore(path);
            await store.SaveAsync(new AppSettings
            {
                Profiles = [new EnvironmentProfile { Name = "更新后的配置" }],
                LaunchDestination = "browser",
            });

            var backupBytes = await File.ReadAllBytesAsync(path + ".bak");
            Test.True(oldBytes.SequenceEqual(backupBytes), "The backup did not preserve the original bytes.");

            var loaded = await store.LoadAsync();
            Test.Equal("更新后的配置", loaded.Profiles[0].Name);
            Test.Equal("browser", loaded.LaunchDestination);
        });
    }

    private static void AssertConnectionMode()
    {
        var nativeAvailable = NativeLauncherBackend.NativeAvailable;
        var supportsLoad = nativeAvailable && NativeLauncherBackend.SupportsOperation("config.schema.load");
        var supportsSave = nativeAvailable && NativeLauncherBackend.SupportsOperation("config.schema.save");

        Test.Equal(supportsLoad, supportsSave);

        var actualMode = !nativeAvailable ? "managed" : supportsLoad ? "schema" : "legacy";
        var expectedMode = Environment.GetEnvironmentVariable(ExpectedConfigModeEnvironmentVariable);
        if (expectedMode is not null)
        {
            Test.True(expectedMode is "managed" or "legacy" or "schema",
                $"{ExpectedConfigModeEnvironmentVariable} must be managed, legacy, or schema.");
            Test.Equal(expectedMode, actualMode);
        }
    }

    private static async Task WithTemporaryDirectory(Func<string, Task> action)
    {
        var directory = Path.Combine(Path.GetTempPath(), "ChuangJie-ConfigSchema-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            await action(directory);
        }
        finally
        {
            if (Directory.Exists(directory)) Directory.Delete(directory, recursive: true);
        }
    }
}
