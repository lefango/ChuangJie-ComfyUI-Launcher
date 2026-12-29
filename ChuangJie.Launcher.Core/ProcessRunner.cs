using System.Diagnostics;
using System.Text;
using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed class ProcessRunner : IProcessRunner
{
    private static readonly TimeSpan MaximumTimeout = TimeSpan.FromMilliseconds(uint.MaxValue - 1d);

    internal static ProcessStartInfo StartInfo(CommandSpec command)
    {
        var info = new ProcessStartInfo(command.FileName) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true, StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8 };
        if (command.WorkingDirectory != null) info.WorkingDirectory = command.WorkingDirectory;
        var arguments = command.Arguments;
        IReadOnlyDictionary<string, string?>? environment = command.Environment;
        var pipInstall = IsPipInstall(arguments);
        var nativePrepareAvailable = NativeLauncherBackend.SupportsOperation("process.prepare");
        if (nativePrepareAvailable)
        {
            var prepared = NativeLauncherBackend.PrepareProcess(arguments, environment);
            arguments = prepared.Arguments;
            environment = prepared.Environment;
            pipInstall = prepared.PipInstall;
        }

        for(var i=0;i<arguments.Count;i++)
        {
            info.ArgumentList.Add(arguments[i]);
            if(!nativePrepareAvailable&&pipInstall&&i==2&&!arguments.Contains("--progress-bar"))
            {info.ArgumentList.Add("--progress-bar");info.ArgumentList.Add("raw");}
        }
        if (!nativePrepareAvailable)
        {
            info.Environment["PYTHONIOENCODING"] = "utf-8";
            info.Environment["PYTHONUNBUFFERED"] = "1";
            info.Environment["PYTHONDONTWRITEBYTECODE"] = "1";
        }
        if (environment != null)
            foreach (var (key, value) in environment)
            {
                if (value is null) info.Environment.Remove(key);
                else info.Environment[key] = value;
            }
        return info;
    }
    private static bool IsPipInstall(IReadOnlyList<string> args)=>args.Count>=3&&args[0]=="-m"&&args[1]=="pip"&&args[2]=="install";
    internal static void KillOwned(Process process)
    { try { if (!process.HasExited) process.Kill(entireProcessTree: true); } catch (InvalidOperationException) { } }

    public async Task<CommandResult> RunAsync(CommandSpec command, Action<string>? onOutput = null, CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(command);
        ValidateTimeout(command.Timeout);
        cancellationToken.ThrowIfCancellationRequested();
        if (NativeLauncherBackend.SupportsOperation("process.prepare") &&
            NativeLauncherBackend.SupportsOperation("process.run") &&
            NativeLauncherBackend.SupportsOperation("process.read") &&
            NativeLauncherBackend.SupportsOperation("process.cancel"))
            return await RunNativeAsync(command, onOutput, cancellationToken);

        return await RunManagedAsync(command, onOutput, cancellationToken);
    }

    private static void ValidateTimeout(TimeSpan? timeout)
    {
        if (timeout is { } value && (value <= TimeSpan.Zero || value > MaximumTimeout))
            throw new ArgumentOutOfRangeException(nameof(timeout), "命令超时必须大于零且不超过 49 天。");
    }

    private static async Task<CommandResult> RunNativeAsync(
        CommandSpec command,
        Action<string>? onOutput,
        CancellationToken cancellationToken)
    {
        var operationId = Guid.NewGuid().ToString("N");
        var request = new Dictionary<string, object?>
        {
            ["op"] = "process.run",
            ["operationId"] = operationId,
            ["executable"] = command.FileName,
            ["arguments"] = command.Arguments,
            ["environment"] = command.Environment ?? new Dictionary<string, string?>(),
        };
        if (!string.IsNullOrEmpty(command.WorkingDirectory))
            request["workingDirectory"] = Path.GetFullPath(command.WorkingDirectory);
        if (command.Timeout is { } timeout)
            request["timeoutMs"] = checked((long)Math.Ceiling(timeout.TotalMilliseconds));

        var runTask = Task.Run(() => NativeLauncherBackend.Invoke(JsonSerializer.Serialize(request)));
        var progress = IsPipInstall(command.Arguments)
            ? new PipProgressReporter(onOutput, command.OnDownloadProgress)
            : null;
        var stdoutOffset = 0;
        var stderrOffset = 0;
        var stdoutPending = string.Empty;
        var stderrPending = string.Empty;
        Exception? outputFailure = null;
        var cancelRequested = false;

        void EmitChunk(string chunk, ref int offset, ref string pending)
        {
            pending += chunk;
            offset += chunk.Length;

            var lineStart = 0;
            for (var index = 0; index < pending.Length; index++)
            {
                if (pending[index] == '\n')
                {
                    var line = pending[lineStart..index];
                    if (progress?.TryReport(line) != true) onOutput?.Invoke(line);
                    lineStart = index + 1;
                }
                else if (pending[index] == '\r')
                {
                    if (index + 1 == pending.Length)
                        break;
                    var line = pending[lineStart..index];
                    if (progress?.TryReport(line) != true) onOutput?.Invoke(line);
                    if (pending[index + 1] == '\n')
                        index++;
                    lineStart = index + 1;
                }
            }
            pending = pending[lineStart..];
        }

        void FlushPending(ref string pending)
        {
            if (pending.Length > 0)
            {
                var line = pending.TrimEnd('\r');
                pending = string.Empty;
                if (progress?.TryReport(line) != true) onOutput?.Invoke(line);
            }
        }

        while (!runTask.IsCompleted)
        {
            if ((cancellationToken.IsCancellationRequested || outputFailure is not null) && !cancelRequested)
            {
                try
                {
                    using var cancelResponse = NativeLauncherBackend.Invoke(JsonSerializer.Serialize(new
                    {
                        op = "process.cancel",
                        operationId,
                    }));
                    cancelRequested = ReadBoolean(cancelResponse.RootElement, "cancelRequested");
                }
                catch (Exception ex)
                {
                    outputFailure ??= ex;
                }
            }

            try
            {
                using var readResponse = NativeLauncherBackend.Invoke(JsonSerializer.Serialize(new
                {
                    op = "process.read",
                    operationId,
                    standardOutputOffset = stdoutOffset,
                    standardErrorOffset = stderrOffset,
                }));
                var readRoot = readResponse.RootElement;
                EmitChunk(ReadString(readRoot, "standardOutput"), ref stdoutOffset, ref stdoutPending);
                EmitChunk(ReadString(readRoot, "standardError"), ref stderrOffset, ref stderrPending);
            }
            catch (NativeLauncherException ex) when (ex.Code == "operation_not_found")
            {
                // The run call can still be entering the native operation registry.
            }
            catch (Exception ex)
            {
                outputFailure ??= ex;
            }

            await Task.Delay(TimeSpan.FromMilliseconds(30));
        }

        using var response = await runTask;

        var root = response.RootElement;
        var cancelled = ReadBoolean(root, "cancelled");
        var result = new CommandResult(
            ReadInt32(root, "exitCode"),
            ReadString(root, "standardOutput"),
            ReadString(root, "standardError"))
        {
            TimedOut = ReadBoolean(root, "timedOut"),
        };
        try
        {
            EmitChunk(
                result.StandardOutput.Length > stdoutOffset ? result.StandardOutput[stdoutOffset..] : string.Empty,
                ref stdoutOffset,
                ref stdoutPending);
            EmitChunk(
                result.StandardError.Length > stderrOffset ? result.StandardError[stderrOffset..] : string.Empty,
                ref stderrOffset,
                ref stderrPending);
            FlushPending(ref stdoutPending);
            FlushPending(ref stderrPending);
        }
        catch (Exception ex)
        {
            outputFailure ??= ex;
        }
        if (outputFailure is not null)
            System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(outputFailure).Throw();
        if (cancelled)
            throw new OperationCanceledException("命令已取消。", cancellationToken);
        return result;
    }

    private static int ReadInt32(JsonElement root, string propertyName)
    {
        if (!root.TryGetProperty(propertyName, out var property) || property.ValueKind != JsonValueKind.Number ||
            !property.TryGetInt32(out var value))
            throw new InvalidOperationException($"Native process.run 响应缺少有效的 {propertyName} 字段。");
        return value;
    }

    private static string ReadString(JsonElement root, string propertyName)
    {
        if (!root.TryGetProperty(propertyName, out var property) || property.ValueKind != JsonValueKind.String)
            throw new InvalidOperationException($"Native process.run 响应缺少有效的 {propertyName} 字段。");
        return property.GetString() ?? string.Empty;
    }

    private static bool ReadBoolean(JsonElement root, string propertyName)
    {
        if (!root.TryGetProperty(propertyName, out var property) ||
            property.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
            throw new InvalidOperationException($"Native process.run 响应缺少有效的 {propertyName} 字段。");
        return property.GetBoolean();
    }

    private static async Task<CommandResult> RunManagedAsync(
        CommandSpec command,
        Action<string>? onOutput,
        CancellationToken cancellationToken)
    {
        using var timeoutSource = command.Timeout is not null ? new CancellationTokenSource() : null;
        using var waitCancellation = timeoutSource is null
            ? null
            : CancellationTokenSource.CreateLinkedTokenSource(cancellationToken, timeoutSource.Token);
        using var pumpCancellation = new CancellationTokenSource();
        using var process = new Process { StartInfo = StartInfo(command) }; process.Start();
        if (command.Timeout is { } timeout) timeoutSource!.CancelAfter(timeout);
        var stdout = new StringBuilder(); var stderr = new StringBuilder();
        var progress=IsPipInstall(command.Arguments)?new PipProgressReporter(onOutput,command.OnDownloadProgress):null;
        var outputGate=new object();
        async Task Pump(StreamReader reader, StringBuilder target, CancellationToken token)
        {
            while (true)
            {
                string? line;
                try { line = await reader.ReadLineAsync(token); }
                catch (OperationCanceledException) when (token.IsCancellationRequested) { break; }
                if (line is null) break;
                lock (outputGate)
                {
                    target.AppendLine(line);
                    if (progress?.TryReport(line) != true) onOutput?.Invoke(line);
                }
            }
        }
        var pumps = Task.WhenAll(Pump(process.StandardOutput, stdout, pumpCancellation.Token), Pump(process.StandardError, stderr, pumpCancellation.Token));
        var waitToken = waitCancellation?.Token ?? cancellationToken;
        try
        {
            var exitTask = process.WaitForExitAsync(waitToken);
            if (await Task.WhenAny(exitTask, pumps) == pumps)
                await pumps;
            await exitTask;
            try { await pumps.WaitAsync(TimeSpan.FromSeconds(5), waitToken); }
            catch (TimeoutException)
            {
                pumpCancellation.Cancel();
                try { await pumps.WaitAsync(TimeSpan.FromSeconds(5)); } catch (TimeoutException) { }
            }
        }
        catch (OperationCanceledException) when (timeoutSource?.IsCancellationRequested == true && !cancellationToken.IsCancellationRequested)
        {
            KillOwned(process);
            try { await process.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(5)); } catch (TimeoutException) { }
            try { await pumps.WaitAsync(TimeSpan.FromSeconds(5)); }
            catch (TimeoutException) { pumpCancellation.Cancel(); try { await pumps.WaitAsync(TimeSpan.FromSeconds(5)); } catch (TimeoutException) { } }
            lock (outputGate) return new(process.ExitCode, stdout.ToString(), stderr.ToString()) { TimedOut = true };
        }
        catch
        {
            KillOwned(process);
            try { await process.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(5)); } catch (TimeoutException) { }
            try { await pumps.WaitAsync(TimeSpan.FromSeconds(5)); }
            catch (TimeoutException) { pumpCancellation.Cancel(); try { await pumps.WaitAsync(TimeSpan.FromSeconds(5)); } catch (TimeoutException) { } }
            throw;
        }
        lock (outputGate) return new(process.ExitCode, stdout.ToString(), stderr.ToString());
    }
}

public static class NetworkEnvironment
{
    public static Dictionary<string, string?> Build(NetworkSettings settings)
    {
        var env = new Dictionary<string, string?>();
        if (!string.IsNullOrWhiteSpace(settings.ProxyAddress))
        {
            if (!Uri.TryCreate(settings.ProxyAddress, UriKind.Absolute, out var u) || u.Scheme is not ("http" or "https" or "socks5")) throw new ArgumentException("代理地址格式无效");
            env["HTTP_PROXY"] = env["HTTPS_PROXY"] = env["http_proxy"] = env["https_proxy"] = settings.ProxyAddress;
        }
        if (!string.IsNullOrWhiteSpace(settings.HuggingFaceEndpoint)) env["HF_ENDPOINT"] = settings.HuggingFaceEndpoint;
        return env;
    }
}
