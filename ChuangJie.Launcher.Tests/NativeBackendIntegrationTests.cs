using System.Diagnostics;
using System.Collections.Concurrent;
using System.Net;
using System.Net.Sockets;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class NativeBackendIntegrationTests
{
    public static IEnumerable<TestCase> Cases => [
        new("core/process preparation removes null environment entries", ProcessPreparationEnvironment),
        new("core/process runner preserves argv, cwd, environment and output", ProcessRunShortCommand),
        new("core/process runner reports short timeout and reaps process", ProcessTimeout),
        new("core/process runner honors cancellation before launch", ProcessCancellationBeforeLaunch),
        new("core/process runner reports output before running cancellation", ProcessCancellationAfterOutput),
        new("core/old ABI v1 DLL falls back for process execution", LegacyAbiProcessFallback),
        new("core/launch service reaches ready, streams logs and stops its owned process tree", LaunchServicePublicLifecycle),
        new("core/native launch session reaches ready, streams logs and releases owned process tree", NativeLaunchSessionLifecycle),
        new("core/config fallback preserves schema and UTF-8 compatibility", ConfigCompatibilityFallback),
        new("core/native adapter contract when DLL is colocated", NativeAdapterContract),
        new("core/native config store roundtrip when DLL is colocated", NativeConfigStoreRoundtrip),
        new("core/native HTTPS uses colocated TLS backend plugin", NativeHttpsDownload)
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

    private static async Task ProcessRunShortCommand()
    {
        AssertNativeOperation("process.run");
        var fixture = ProcessFixtureExecutable();
        var root = Test.Fixture("process-short-command");
        var workingDirectory = Path.Combine(root, "工作目录 有空格");
        Directory.CreateDirectory(workingDirectory);

        var previousValue = Environment.GetEnvironmentVariable("CJ_FIXTURE_REMOVED");
        Environment.SetEnvironmentVariable("CJ_FIXTURE_REMOVED", "inherited");
        try
        {
            var inspected = await new ProcessRunner().RunAsync(new CommandSpec(
                fixture,
                ["inspect", string.Empty, "中文 参数", "空格 与引号 \"都保留\"", @"尾反斜杠\"],
                workingDirectory,
                new Dictionary<string, string?>
                {
                    ["CJ_FIXTURE_VALUE"] = "environment 中文 value",
                    ["CJ_FIXTURE_REMOVED"] = null,
                }));

            Test.Equal(0, inspected.ExitCode);
            using var reportDocument = JsonDocument.Parse(inspected.StandardOutput);
            var report = reportDocument.RootElement;
            Test.Equal(Path.GetFullPath(workingDirectory), Path.GetFullPath(report.GetProperty("WorkingDirectory").GetString()!));
            Test.Equal("environment 中文 value", report.GetProperty("FixtureValue").GetString());
            Test.True(report.GetProperty("FixtureRemoved").ValueKind == JsonValueKind.Null);
            var receivedArguments = report.GetProperty("Arguments").EnumerateArray().Select(value => value.GetString()).ToArray();
            Test.True(receivedArguments.SequenceEqual([string.Empty, "中文 参数", "空格 与引号 \"都保留\"", @"尾反斜杠\"]));
        }
        finally
        {
            Environment.SetEnvironmentVariable("CJ_FIXTURE_REMOVED", previousValue);
        }

        var emitted = await new ProcessRunner().RunAsync(new CommandSpec(
            fixture,
            ["emit", "fixture stdout 中文", "fixture stderr 中文", "23"]));
        Test.Equal(23, emitted.ExitCode);
        Test.True(emitted.StandardOutput.Contains("fixture stdout 中文", StringComparison.Ordinal));
        Test.True(emitted.StandardError.Contains("fixture stderr 中文", StringComparison.Ordinal));

        await Test.ThrowsAsync<Exception>(() => new ProcessRunner().RunAsync(new CommandSpec(
            Path.Combine(root, "missing-executable.exe"), [])));
    }

    private static async Task ProcessCancellationBeforeLaunch()
    {
        var root = Test.Fixture("process-cancel-before-start");
        var pidFile = Path.Combine(root, "must-not-start.pid");
        using var cancellation = new CancellationTokenSource();
        cancellation.Cancel();

        await Test.ThrowsAsync<OperationCanceledException>(() => new ProcessRunner().RunAsync(
            new CommandSpec(ProcessFixtureExecutable(), ["hold", pidFile]),
            cancellationToken: cancellation.Token));
        Test.True(!File.Exists(pidFile), "cancelled command created its child PID file");
    }

    private static async Task ProcessTimeout()
    {
        AssertNativeOperation("process.run");
        var root = Test.Fixture("process-short-timeout");
        var pidFile = Path.Combine(root, "child.pid");
        var result = await new ProcessRunner().RunAsync(new CommandSpec(
            ProcessFixtureExecutable(),
            ["hold", pidFile])
        {
            Timeout = TimeSpan.FromMilliseconds(500),
        });

        Test.True(result.TimedOut, "process runner did not mark the command as timed out");
        Test.True(!result.Success, "timed out process was reported as successful");
        Test.True(File.Exists(pidFile), "timed fixture did not report its PID");
        await WaitForProcessExit(int.Parse(await File.ReadAllTextAsync(pidFile)));
    }

    private static async Task ProcessCancellationAfterOutput()
    {
        AssertNativeOperation("process.run");
        var root = Test.Fixture("process-cancel-after-output");
        var pidFile = Path.Combine(root, "child.pid");
        using var cancellation = new CancellationTokenSource();
        var observedOutput = false;
        var runner = new ProcessRunner();
        var run = runner.RunAsync(
            new CommandSpec(ProcessFixtureExecutable(), ["slow-emit", pidFile]),
            line =>
            {
                if (line == "ready for cancellation")
                {
                    observedOutput = true;
                    cancellation.Cancel();
                }
            },
            cancellation.Token);

        await Test.ThrowsAsync<OperationCanceledException>(() => run);
        Test.True(observedOutput, "output callback did not run before cancellation");
        Test.True(File.Exists(pidFile), "fixture did not report its PID before output");
        var pid = int.Parse(await File.ReadAllTextAsync(pidFile));
        await WaitForProcessExit(pid);
    }

    private static async Task NativeLaunchSessionLifecycle()
    {
        AssertNativeOperation("launch.start");
        if (!NativeLauncherBackend.NativeAvailable || !NativeLauncherBackend.SupportsOperation("launch.start"))
            return;

        var fixture = ProcessFixtureExecutable();
        var root = Test.Fixture("native-launch-session");
        var parentPidFile = Path.Combine(root, "parent.pid");
        var childPidFile = Path.Combine(root, "child.pid");
        var port = ReserveLoopbackPort();
        using var started = NativeLauncherBackend.Invoke(JsonSerializer.Serialize(new
        {
            op = "launch.start",
            executable = fixture,
            arguments = new[] { "-u", "--port", port.ToString() },
            workingDirectory = root,
            environment = new Dictionary<string, string>
            {
                ["CJ_FIXTURE_READY_DELAY_MS"] = "100",
                ["CJ_FIXTURE_PARENT_PID_FILE"] = parentPidFile,
                ["CJ_FIXTURE_CHILD_PID_FILE"] = childPidFile,
            },
            host = "127.0.0.1",
            port,
            readyTimeoutMs = 5000,
        }));
        var start = started.RootElement;
        var sessionId = start.GetProperty("sessionId").GetString()!;
        Test.True(start.GetProperty("pid").ValueKind == JsonValueKind.Number);
        var running = await WaitForNativeLaunchState(sessionId, "running", TimeSpan.FromSeconds(7));
        Test.True(running.GetProperty("address").GetString()!.Contains(port.ToString(), StringComparison.Ordinal));
        Test.True(File.Exists(parentPidFile) && File.Exists(childPidFile), "fixture did not create parent and child PID files");

        using var logs = NativeLauncherBackend.Invoke(JsonSerializer.Serialize(new
        {
            op = "launch.logs",
            sessionId,
            cursor = 0,
            limit = 100,
        }));
        var entries = logs.RootElement.GetProperty("entries").EnumerateArray().ToArray();
        Test.True(entries.Any(entry =>
            entry.GetProperty("stream").GetString() == "stdout" &&
            entry.GetProperty("text").GetString()!.Contains("fixture server starting", StringComparison.Ordinal)),
            "Native launch logs omitted fixture startup output");
        var cursor = logs.RootElement.GetProperty("cursor").GetInt64();
        Test.True(cursor > 0, "Native launch log cursor did not advance");

        using var stopped = NativeLauncherBackend.Invoke(JsonSerializer.Serialize(new { op = "launch.stop", sessionId }));
        Test.Equal("stopped", stopped.RootElement.GetProperty("state").GetString());
        var childPid = int.Parse(await File.ReadAllTextAsync(childPidFile));
        await WaitForProcessExit(childPid);

        using var released = NativeLauncherBackend.Invoke(JsonSerializer.Serialize(new { op = "launch.release", sessionId }));
        Test.True(released.RootElement.GetProperty("ok").GetBoolean());
        try
        {
            using var missing = NativeLauncherBackend.Invoke(JsonSerializer.Serialize(new { op = "launch.status", sessionId }));
            throw new Exception("released launch session remained registered");
        }
        catch (NativeLauncherException error)
        {
            Test.Equal("session_not_found", error.Code);
        }
    }

    private static void AssertNativeOperation(string operation)
    {
        var expectNative = Environment.GetEnvironmentVariable("CJ_EXPECT_NATIVE") == "1";
        if (expectNative)
        {
            Test.True(NativeLauncherBackend.NativeAvailable, "colocated Native DLL did not load");
            string[] requiredOperations =
            [
                "process.prepare",
                "process.run",
                "process.read",
                "process.cancel",
                "launch.start",
                "launch.status",
                "launch.logs",
                "launch.stop",
                "launch.release",
            ];
            foreach (var requiredOperation in requiredOperations)
                Test.True(NativeLauncherBackend.SupportsOperation(requiredOperation),
                    $"loaded Native DLL lacks {requiredOperation} while testing {operation}");
        }
    }

    private static async Task LegacyAbiProcessFallback()
    {
        if (Environment.GetEnvironmentVariable("CJ_EXPECT_LEGACY_ABI") != "1")
            return;

        Test.True(NativeLauncherBackend.NativeAvailable, "legacy ABI v1 DLL did not load");
        Test.True(NativeLauncherBackend.SupportsOperation("process.prepare"), "legacy ABI v1 lost process.prepare");
        Test.True(!NativeLauncherBackend.SupportsOperation("process.run"), "legacy ABI v1 unexpectedly reports process.run");
        Test.True(!NativeLauncherBackend.SupportsOperation("launch.start"), "legacy ABI v1 unexpectedly reports launch.start");

        var result = await new ProcessRunner().RunAsync(new CommandSpec(
            ProcessFixtureExecutable(),
            ["emit", "legacy DLL managed fallback", "legacy stderr", "0"]));
        Test.Equal(0, result.ExitCode);
        Test.True(result.StandardOutput.Contains("legacy DLL managed fallback", StringComparison.Ordinal));
        Test.True(result.StandardError.Contains("legacy stderr", StringComparison.Ordinal));
    }

    private static async Task LaunchServicePublicLifecycle()
    {
        AssertNativeOperation("launch.start");
        var fixture = ProcessFixtureExecutable();
        var root = Test.Fixture("launch-service-session");
        var comfyRoot = Path.Combine(root, "comfy");
        Directory.CreateDirectory(comfyRoot);
        await File.WriteAllTextAsync(Path.Combine(comfyRoot, "main.py"), "# isolated launch fixture");
        var parentPidFile = Path.Combine(root, "parent.pid");
        var childPidFile = Path.Combine(root, "child.pid");
        var port = ReserveLoopbackPort();
        var fixtureEnvironment = new Dictionary<string, string?>
        {
            ["CJ_FIXTURE_READY_DELAY_MS"] = Environment.GetEnvironmentVariable("CJ_FIXTURE_READY_DELAY_MS"),
            ["CJ_FIXTURE_PARENT_PID_FILE"] = Environment.GetEnvironmentVariable("CJ_FIXTURE_PARENT_PID_FILE"),
            ["CJ_FIXTURE_CHILD_PID_FILE"] = Environment.GetEnvironmentVariable("CJ_FIXTURE_CHILD_PID_FILE"),
        };
        Environment.SetEnvironmentVariable("CJ_FIXTURE_READY_DELAY_MS", "100");
        Environment.SetEnvironmentVariable("CJ_FIXTURE_PARENT_PID_FILE", parentPidFile);
        Environment.SetEnvironmentVariable("CJ_FIXTURE_CHILD_PID_FILE", childPidFile);
        try
        {
            var profile = new EnvironmentProfile
            {
                PythonPath = fixture,
                ComfyPath = comfyRoot,
                Launch = new LaunchOptions { Port = port },
            };
            await using var service = new LaunchService(new ProcessRunner());
            var output = new ConcurrentQueue<string>();
            service.Log += line => output.Enqueue(line);
            await service.StartAsync(profile, new NetworkSettings());
            Test.Equal(LaunchState.Running, service.Status.State);
            Test.True(service.Status.ProcessId is > 0);
            Test.True(output.Any(line => line.Contains("fixture server starting", StringComparison.Ordinal)),
                "launch service did not publish fixture output");
            Test.True(File.Exists(parentPidFile) && File.Exists(childPidFile), "launch service fixture did not create PID files");
            var childPid = int.Parse(await File.ReadAllTextAsync(childPidFile));
            await service.StopAsync();
            Test.Equal(LaunchState.Stopped, service.Status.State);
            await WaitForProcessExit(childPid);
        }
        finally
        {
            foreach (var (name, value) in fixtureEnvironment)
                Environment.SetEnvironmentVariable(name, value);
        }
    }

    private static int ReserveLoopbackPort()
    {
        using var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();
        var port = ((IPEndPoint)listener.LocalEndpoint).Port;
        listener.Stop();
        return port;
    }

    private static async Task<JsonElement> WaitForNativeLaunchState(string sessionId, string expectedState, TimeSpan timeout)
    {
        var deadline = DateTime.UtcNow + timeout;
        while (DateTime.UtcNow < deadline)
        {
            using var status = NativeLauncherBackend.Invoke(JsonSerializer.Serialize(new { op = "launch.status", sessionId }));
            var root = status.RootElement.Clone();
            if (root.GetProperty("state").GetString() == expectedState)
                return root;
            if (root.GetProperty("state").GetString() == "failed")
                throw new Exception($"Native launch failed before reaching {expectedState}: {root.GetProperty("errorCode")}");
            await Task.Delay(25);
        }

        throw new Exception($"Native launch did not reach {expectedState}");
    }

    private static string ProcessFixtureExecutable()
    {
        var path = Path.Combine(AppContext.BaseDirectory, "process-fixture", "ChuangJie.Launcher.ProcessFixture.exe");
        Test.True(File.Exists(path), $"process fixture executable is missing: {path}");
        return path;
    }

    private static async Task WaitForProcessExit(int processId)
    {
        var deadline = DateTime.UtcNow + TimeSpan.FromSeconds(10);
        while (DateTime.UtcNow < deadline)
        {
            try
            {
                using var process = Process.GetProcessById(processId);
                if (process.HasExited) return;
            }
            catch (ArgumentException)
            {
                return;
            }

            await Task.Delay(25);
        }

        throw new Exception($"Fixture process {processId} did not exit");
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

    private static async Task NativeHttpsDownload()
    {
        if (Environment.GetEnvironmentVariable("CJ_TEST_NATIVE_HTTPS") != "1") return;

        Test.True(NativeLauncherBackend.NativeAvailable, "colocated Native DLL did not load");
        Test.True(NativeLauncherBackend.SupportsOperation("network.download"),
            "colocated Native DLL does not expose network.download");
        var plugin = Path.Combine(AppContext.BaseDirectory, "tls", "qschannelbackend.dll");
        Test.True(File.Exists(plugin), $"colocated Schannel plugin is missing: {plugin}");

        var destination = Path.Combine(Test.Fixture("native-https-download"), "example.html");
        var downloads = new DownloadService(policy: new DownloadPolicy
        {
            AttemptsPerSource = 1,
            MinimumBytesPerSecond = 0,
            RetryDelay = TimeSpan.Zero,
            SlowSpeedWindow = TimeSpan.FromSeconds(1),
        });
        await downloads.DownloadFromSourcesAsync(
            [new Uri("https://example.com/")],
            destination,
            ct: CancellationToken.None);
        Test.True(File.Exists(destination) && new FileInfo(destination).Length > 0,
            "Native HTTPS download did not write the response body");
    }
}
