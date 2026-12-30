using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Text.Json;

Console.OutputEncoding = new UTF8Encoding(encoderShouldEmitUTF8Identifier: false);
Console.SetError(new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(encoderShouldEmitUTF8Identifier: false))
{
    AutoFlush = true,
});

if (args.Length == 0)
{
    return 64;
}

switch (args[0])
{
    case "inspect":
        Console.WriteLine(JsonSerializer.Serialize(new
        {
            Arguments = args.Skip(1).ToArray(),
            WorkingDirectory = Environment.CurrentDirectory,
            FixtureValue = Environment.GetEnvironmentVariable("CJ_FIXTURE_VALUE"),
            FixtureRemoved = Environment.GetEnvironmentVariable("CJ_FIXTURE_REMOVED"),
        }));
        return 0;

    case "emit":
        Console.WriteLine(args.ElementAtOrDefault(1) ?? "fixture stdout");
        Console.Error.WriteLine(args.ElementAtOrDefault(2) ?? "fixture stderr");
        return int.TryParse(args.ElementAtOrDefault(3), out var exitCode) ? exitCode : 0;

    case "slow-emit":
        return await SlowEmitAsync(args.Skip(1).ToArray());

    case "crash":
        Console.Error.WriteLine(args.ElementAtOrDefault(1) ?? "fixture startup failure");
        return int.TryParse(args.ElementAtOrDefault(2), out var crashCode) ? crashCode : 17;

    case "hold":
        return await HoldAsync(args.Skip(1).ToArray());

    case "serve":
        return await ServeAsync(args.Skip(1).ToArray());

    case "-u":
        return await ServeComfyAsync(args.Skip(1).ToArray());

    default:
        return 64;
}

static async Task PublishPidAsync(string path)
{
    var temporary = path + "." + Environment.ProcessId + ".tmp";
    await File.WriteAllTextAsync(temporary, Environment.ProcessId.ToString());
    File.Move(temporary, path, overwrite: true);
}

static async Task<int> HoldAsync(string[] arguments)
{
    var pidFile = arguments.ElementAtOrDefault(0);
    if (!string.IsNullOrWhiteSpace(pidFile))
    {
        await PublishPidAsync(pidFile);
    }

    if (arguments.Contains("--spawn-child", StringComparer.Ordinal))
    {
        var childArgumentIndex = Array.IndexOf(arguments, "--spawn-child") + 1;
        var childPidFile = arguments.ElementAtOrDefault(childArgumentIndex);
        if (string.IsNullOrWhiteSpace(childPidFile))
        {
            return 64;
        }

        if (!await StartChildAsync(childPidFile))
        {
            return 65;
        }
    }

    await Task.Delay(Timeout.InfiniteTimeSpan);
    return 0;
}

static async Task<int> SlowEmitAsync(string[] arguments)
{
    var pidFile = arguments.ElementAtOrDefault(0);
    if (!string.IsNullOrWhiteSpace(pidFile))
    {
        await PublishPidAsync(pidFile);
    }

    var childPidFile = arguments.ElementAtOrDefault(1);
    if (!string.IsNullOrWhiteSpace(childPidFile) && !await StartChildAsync(childPidFile))
    {
        return 65;
    }

    Console.WriteLine("ready for cancellation");
    await Task.Delay(Timeout.InfiniteTimeSpan);
    return 0;
}

static async Task<int> ServeComfyAsync(string[] arguments)
{
    var portIndex = Array.IndexOf(arguments, "--port");
    if (portIndex < 0 || !int.TryParse(arguments.ElementAtOrDefault(portIndex + 1), out var port))
    {
        return 64;
    }

    var readyDelay = Environment.GetEnvironmentVariable("CJ_FIXTURE_READY_DELAY_MS") ?? "0";
    var lifetime = Environment.GetEnvironmentVariable("CJ_FIXTURE_LIFETIME_MS") ?? "0";
    var parentPidFile = Environment.GetEnvironmentVariable("CJ_FIXTURE_PARENT_PID_FILE") ?? string.Empty;
    var childPidFile = Environment.GetEnvironmentVariable("CJ_FIXTURE_CHILD_PID_FILE") ?? string.Empty;
    Console.WriteLine("fixture server starting");
    return await ServeAsync([port.ToString(), readyDelay, lifetime, parentPidFile, childPidFile]);
}

static async Task<int> ServeAsync(string[] arguments)
{
    if (!int.TryParse(arguments.ElementAtOrDefault(0), out var port) || port is < 1 or > 65535)
    {
        return 64;
    }

    if (!int.TryParse(arguments.ElementAtOrDefault(1), out var readyDelayMs) || readyDelayMs < 0)
    {
        return 64;
    }

    var readyAt = DateTime.UtcNow + TimeSpan.FromMilliseconds(readyDelayMs);
    var lifetimeMs = int.TryParse(arguments.ElementAtOrDefault(2), out var parsedLifetime)
        ? parsedLifetime
        : 0;
    var exitAt = lifetimeMs > 0 ? DateTime.UtcNow + TimeSpan.FromMilliseconds(lifetimeMs) : DateTime.MaxValue;
    var parentPidFile = arguments.ElementAtOrDefault(3);
    var childPidFile = arguments.ElementAtOrDefault(4);
    if (!string.IsNullOrWhiteSpace(parentPidFile))
    {
        await PublishPidAsync(parentPidFile);
    }

    if (!string.IsNullOrWhiteSpace(childPidFile) && !await StartChildAsync(childPidFile))
    {
        return 65;
    }

    var listener = new TcpListener(IPAddress.Loopback, port);
    listener.Start();
    try
    {
        while (true)
        {
            if (DateTime.UtcNow >= exitAt)
            {
                return 0;
            }

            if (!listener.Pending())
            {
                await Task.Delay(20);
                continue;
            }

            using var client = await listener.AcceptTcpClientAsync();
            await using var stream = client.GetStream();
            using var reader = new StreamReader(stream, Encoding.ASCII, leaveOpen: true);
            string? line;
            do
            {
                line = await reader.ReadLineAsync();
            } while (!string.IsNullOrEmpty(line));

            var ready = DateTime.UtcNow >= readyAt;
            var body = ready ? "{\"system\":{}}" : "not ready";
            var status = ready ? "200 OK" : "503 Service Unavailable";
            var response = $"HTTP/1.1 {status}\r\nContent-Type: application/json\r\nContent-Length: {Encoding.UTF8.GetByteCount(body)}\r\nConnection: close\r\n\r\n{body}";
            var bytes = Encoding.UTF8.GetBytes(response);
            await stream.WriteAsync(bytes);
            await stream.FlushAsync();
        }
    }
    finally
    {
        listener.Stop();
    }
}

static async Task<bool> StartChildAsync(string pidFile)
{
    using var child = Process.Start(new ProcessStartInfo(
        Environment.ProcessPath ?? throw new InvalidOperationException("Fixture executable path is unavailable"))
    {
        UseShellExecute = false,
        ArgumentList = { "hold", pidFile },
    });
    if (child is null)
    {
        return false;
    }

    var deadline = DateTime.UtcNow + TimeSpan.FromSeconds(10);
    while (!File.Exists(pidFile) && DateTime.UtcNow < deadline)
    {
        await Task.Delay(20);
    }

    return File.Exists(pidFile);
}
