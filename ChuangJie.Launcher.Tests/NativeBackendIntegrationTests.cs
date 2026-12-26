using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class NativeBackendIntegrationTests
{
    public static IEnumerable<TestCase> Cases => [
        new("core/process preparation removes null environment entries", ProcessPreparationEnvironment),
        new("core/config fallback preserves schema and UTF-8 compatibility", ConfigCompatibilityFallback),
        new("core/native adapter contract when DLL is colocated", NativeAdapterContract),
        new("core/native config store roundtrip when DLL is colocated", NativeConfigStoreRoundtrip)
    ];

    private static Task ProcessPreparationEnvironment()
    {
        var info = ProcessRunner.StartInfo(new CommandSpec(
            "python",
            ["-m", "pip", "install", "fixture"],
            Environment: new Dictionary<string, string?>
            {
                ["PYTHONIOENCODING"] = null,
                ["CHUANGJIE_TEST_ENV"] = "value",
            }));

        Test.True(!info.Environment.ContainsKey("PYTHONIOENCODING"));
        Test.Equal("value", info.Environment["CHUANGJIE_TEST_ENV"]);
        Test.Equal("1", info.Environment["PYTHONUNBUFFERED"]);
        Test.Equal("1", info.Environment["PYTHONDONTWRITEBYTECODE"]);
        var arguments = info.ArgumentList.ToArray();
        var progressIndex = Array.IndexOf(arguments, "--progress-bar");
        Test.True(progressIndex >= 0 && progressIndex + 1 < arguments.Length && arguments[progressIndex + 1] == "raw");
        return Task.CompletedTask;
    }

    private static async Task ConfigCompatibilityFallback()
    {
        if (NativeLauncherBackend.NativeAvailable) return;

        var path = Path.Combine(Test.Fixture("config-compatibility"), "settings.json");
        var json = """{"SCHEMAVERSION":1,"PROFILES":[{"NAME":"兼容配置"}],"NETWORK":{},"AI":{}}""";
        await File.WriteAllTextAsync(path,
            json,
            new System.Text.UTF8Encoding(encoderShouldEmitUTF8Identifier: true));

        var loaded = await new ConfigStore(path).LoadAsync();
        Test.Equal("兼容配置", loaded.Profiles[0].Name);
        Test.True(loaded.Ai != null && loaded.Ai.Configs != null);
    }

    private static Task NativeAdapterContract()
    {
        if (!NativeLauncherBackend.NativeAvailable) return Task.CompletedTask;

        var prepared = NativeLauncherBackend.PrepareProcess(
            ["-m", "pip", "install", "fixture"],
            new Dictionary<string, string?>
            {
                ["PYTHONIOENCODING"] = null,
                ["CHUANGJIE_TEST_ENV"] = "值",
            });

        Test.True(prepared.PipInstall);
        Test.True(prepared.Arguments.Contains("--progress-bar"));
        Test.Equal("raw", prepared.Arguments[Array.IndexOf(prepared.Arguments.ToArray(), "--progress-bar") + 1]);
        Test.True(!prepared.Environment.TryGetValue("PYTHONIOENCODING", out var removedEncoding) || removedEncoding is null);
        Test.Equal("值", prepared.Environment["CHUANGJIE_TEST_ENV"]);
        Test.Equal("1", prepared.Environment["PYTHONDONTWRITEBYTECODE"]);

        var withoutOverrides = NativeLauncherBackend.PrepareProcess(["python", "--version"], null);
        Test.Equal("1", withoutOverrides.Environment["PYTHONUNBUFFERED"]);
        Test.Equal("1", withoutOverrides.Environment["PYTHONDONTWRITEBYTECODE"]);
        return Task.CompletedTask;
    }

    private static async Task NativeConfigStoreRoundtrip()
    {
        if (!NativeLauncherBackend.NativeAvailable) return;

        var path = Path.Combine(Test.Fixture("native-config"), "settings.json");
        var store = new ConfigStore(path);
        await store.SaveAsync(new AppSettings
        {
            Profiles = [new EnvironmentProfile { Name = "Native 配置" }],
            LaunchDestination = "browser",
        });

        var loaded = await store.LoadAsync();
        Test.Equal("Native 配置", loaded.Profiles[0].Name);
        Test.Equal("browser", loaded.LaunchDestination);
        Test.True(NativeLauncherBackend.ConfigRead(path).Exists);
    }
}
