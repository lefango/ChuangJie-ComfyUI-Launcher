using System.Diagnostics;
using System.Text;

namespace ChuangJie.Launcher.Core;

public sealed class ProcessRunner : IProcessRunner
{
    internal static ProcessStartInfo StartInfo(CommandSpec command)
    {
        var info = new ProcessStartInfo(command.FileName) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true, StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8 };
        if (command.WorkingDirectory != null) info.WorkingDirectory = command.WorkingDirectory;
        var arguments = command.Arguments;
        IReadOnlyDictionary<string, string?>? environment = command.Environment;
        var pipInstall = IsPipInstall(arguments);
        var nativeAvailable = NativeLauncherBackend.NativeAvailable;
        if (nativeAvailable)
        {
            var prepared = NativeLauncherBackend.PrepareProcess(arguments, environment);
            arguments = prepared.Arguments;
            environment = prepared.Environment;
            pipInstall = prepared.PipInstall;
        }

        for(var i=0;i<arguments.Count;i++)
        {
            info.ArgumentList.Add(arguments[i]);
            if(!nativeAvailable&&pipInstall&&i==2&&!arguments.Contains("--progress-bar"))
            {info.ArgumentList.Add("--progress-bar");info.ArgumentList.Add("raw");}
        }
        if (!nativeAvailable)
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
        cancellationToken.ThrowIfCancellationRequested();
        using var process = new Process { StartInfo = StartInfo(command) }; process.Start();
        var stdout = new StringBuilder(); var stderr = new StringBuilder();
        var progress=IsPipInstall(command.Arguments)?new PipProgressReporter(onOutput,command.OnDownloadProgress):null;
        var outputGate=new object();
        async Task Pump(StreamReader reader, StringBuilder target,CancellationToken token)
        {
            while (true)
            {
                string? line;
                try { line = await reader.ReadLineAsync(token); }
                catch (OperationCanceledException) when (token.IsCancellationRequested) { break; }
                if (line is null) break;
                target.AppendLine(line);
                lock (outputGate) { if (progress?.TryReport(line) != true) onOutput?.Invoke(line); }
            }
        }
        using var pumpCancellation = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        var pumps = Task.WhenAll(Pump(process.StandardOutput, stdout,pumpCancellation.Token), Pump(process.StandardError, stderr,pumpCancellation.Token));
        try
        {
            await process.WaitForExitAsync(cancellationToken);
            try { await pumps.WaitAsync(TimeSpan.FromSeconds(5),cancellationToken); }
            catch (TimeoutException) { pumpCancellation.Cancel(); }
        }
        catch
        {
            KillOwned(process);
            try { await process.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(5)); } catch (TimeoutException) { }
            pumpCancellation.Cancel();
            try { await pumps.WaitAsync(TimeSpan.FromSeconds(5)); } catch (TimeoutException) { }
            throw;
        }
        return new(process.ExitCode, stdout.ToString(), stderr.ToString());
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
