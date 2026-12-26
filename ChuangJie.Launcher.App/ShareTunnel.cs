using System.Diagnostics;
using System.IO;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ChuangJie.Launcher.App;

internal sealed partial class ShareTunnel : IDisposable
{
    private sealed record Distribution(Uri Url,string Sha256);
    private readonly object stateGate = new();
    private Process? process;
    private Uri? address;
    public Uri? Address
    {
        get { lock (stateGate) return process is { HasExited: false } ? address : null; }
    }

    [GeneratedRegex(@"https://[a-z0-9]+(?:-[a-z0-9]+)*\.trycloudflare\.com(?=\s|/|$)", RegexOptions.CultureInvariant)]
    private static partial Regex PublicAddress();

    public async Task StartAsync(Uri origin,string cache,HttpClient http,CancellationToken cancellation)
    {
        if (Address != null) return;
        Dispose();
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellation);
        timeout.CancelAfter(TimeSpan.FromMinutes(2));
        var executable = await LocateAsync(cache,http,timeout.Token);
        var startup = new ProcessStartInfo(executable) { UseShellExecute=false,CreateNoWindow=true,
            RedirectStandardOutput=true,RedirectStandardError=true };
        foreach (var argument in new[]{ "tunnel","--no-autoupdate","--url",origin.AbsoluteUri })
            startup.ArgumentList.Add(argument);
        var ready = new TaskCompletionSource<Uri>(TaskCreationOptions.RunContinuationsAsynchronously);
        using var registration = timeout.Token.Register(() => ready.TrySetCanceled(timeout.Token));
        Uri? discovered = null;
        var outputGate = new object();
        void ReadOutput(object sender,DataReceivedEventArgs entry)
        {
            if (entry.Data == null) return;
            lock (outputGate)
            {
                var match = PublicAddress().Match(entry.Data);
                if (match.Success) discovered = new Uri(match.Value);
                if (discovered != null) ready.TrySetResult(discovered);
            }
        }
        var tunnel = new Process { StartInfo=startup,EnableRaisingEvents=true };
        tunnel.OutputDataReceived += ReadOutput;
        tunnel.ErrorDataReceived += ReadOutput;
        tunnel.Exited += (_,_) => ready.TrySetException(new IOException("Cloudflare 隧道已退出，请重试。"));
        try
        {
            if (!tunnel.Start()) throw new IOException("无法启动 Cloudflare 隧道。");
            lock (stateGate) process = tunnel;
            tunnel.BeginOutputReadLine();
            tunnel.BeginErrorReadLine();
            var connected = await ready.Task;
            lock (stateGate) address = connected;
        }
        catch (OperationCanceledException) when (!cancellation.IsCancellationRequested)
        {
            if (process == null) tunnel.Dispose(); else Dispose();
            throw new IOException("连接 Cloudflare 隧道超时，请检查网络后重试。");
        }
        catch
        {
            if (process == null) tunnel.Dispose(); else Dispose();
            throw;
        }
    }

    private static async Task<string> LocateAsync(string cache,HttpClient http,CancellationToken cancellation)
    {
        var manifest = Path.Combine(AppContext.BaseDirectory,"share","cloudflared.json");
        var distribution = JsonSerializer.Deserialize<Distribution>(await File.ReadAllTextAsync(manifest,cancellation),
            new JsonSerializerOptions(JsonSerializerDefaults.Web)) ?? throw new IOException("缺少 Cloudflare 发行清单。");
        async Task<bool> Verify(string candidate)
        {
            if (!File.Exists(candidate)) return false;
            await using var stream = File.OpenRead(candidate);
            var digest = await SHA256.HashDataAsync(stream,cancellation);
            return Convert.ToHexString(digest).Equals(distribution.Sha256,StringComparison.OrdinalIgnoreCase);
        }

        var bundled = Path.Combine(AppContext.BaseDirectory,"dependencies","cloudflared.exe");
        if (await Verify(bundled)) return bundled;
        Directory.CreateDirectory(cache);
        var cached = Path.Combine(cache,"cloudflared-"+distribution.Sha256[..12]+".exe");
        if (await Verify(cached)) return cached;
        var pending = Path.Combine(cache,Guid.NewGuid().ToString("N")+".pending");
        try
        {
            using var response = await http.GetAsync(distribution.Url,HttpCompletionOption.ResponseHeadersRead,cancellation);
            response.EnsureSuccessStatusCode();
            await using (var stream = File.Create(pending))
                await response.Content.CopyToAsync(stream,cancellation);
            if (!await Verify(pending)) throw new IOException("Cloudflare 隧道程序 SHA-256 校验失败。");
            File.Move(pending,cached,true);
            return cached;
        }
        finally { File.Delete(pending); }
    }

    public void Dispose()
    {
        Process? tunnel;
        lock (stateGate)
        {
            tunnel = process;
            process = null;
            address = null;
        }
        if (tunnel == null) return;
        try { if (!tunnel.HasExited) tunnel.Kill(entireProcessTree:true); }
        catch (InvalidOperationException) {}
        finally { tunnel.Dispose(); }
    }
}
