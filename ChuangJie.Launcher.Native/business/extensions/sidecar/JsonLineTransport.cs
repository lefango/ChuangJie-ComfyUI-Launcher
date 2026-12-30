using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace ChuangJie.Launcher.ExtensionHost;

internal sealed class FrameTooLargeException : Exception
{
    public FrameTooLargeException(string message) : base(message)
    {
    }
}

internal sealed class BoundedLineReader
{
    private readonly Stream stream;
    private readonly byte[] buffer = new byte[8192];
    private int offset;
    private int count;

    public BoundedLineReader(Stream stream)
    {
        this.stream = stream;
    }

    public async ValueTask<byte[]?> ReadLineAsync(int maxBytes, CancellationToken cancellationToken)
    {
        using var line = new MemoryStream();
        while (true)
        {
            if (offset == count)
            {
                count = await stream.ReadAsync(buffer, cancellationToken).ConfigureAwait(false);
                offset = 0;
                if (count == 0)
                {
                    if (line.Length == 0)
                        return null;
                    throw new IOException("扩展宿主协议输入在帧结束前中断。");
                }
            }

            var value = buffer[offset++];
            if (value == (byte)'\n')
            {
                var frame = line.ToArray();
                if (frame.Length > 0 && frame[^1] == (byte)'\r')
                    Array.Resize(ref frame, frame.Length - 1);
                return frame;
            }

            if (line.Length >= maxBytes)
                throw new FrameTooLargeException($"扩展宿主请求超过 {maxBytes} 字节上限。");
            line.WriteByte(value);
        }
    }
}

internal sealed class ProtocolWriter
{
    private readonly Stream stream;
    private readonly object gate = new();
    private readonly JsonSerializerOptions jsonOptions = new(JsonSerializerDefaults.Web)
    {
        DefaultIgnoreCondition = System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull,
    };

    public ProtocolWriter(Stream stream)
    {
        this.stream = stream;
    }

    public bool TryWrite(JsonObject frame, int maxBytes, out int written)
    {
        var bytes = JsonSerializer.SerializeToUtf8Bytes(frame, jsonOptions);
        if (bytes.Length > maxBytes)
        {
            written = 0;
            return false;
        }

        lock (gate)
        {
            stream.Write(bytes);
            stream.WriteByte((byte)'\n');
            stream.Flush();
        }
        written = bytes.Length;
        return true;
    }

    public void WriteEvent(JsonObject frame, int maxBytes)
    {
        if (TryWrite(frame, maxBytes, out _))
            return;

        var fallback = new JsonObject
        {
            ["protocol"] = ExtensionProtocol.Version,
            ["type"] = "event",
            ["event"] = new JsonObject
            {
                ["type"] = frame["type"]?.GetValue<string>() ?? "extension.event",
                ["code"] = "event_too_large",
                ["error"] = "扩展事件超过宿主帧上限。",
            },
        };
        TryWrite(fallback, maxBytes, out _);
    }
}

internal static class ExtensionProtocol
{
    public const string Version = "cj-extensions/1";
    public const int DefaultMaxFrameBytes = 1024 * 1024;
    public const int MinMaxFrameBytes = 64 * 1024;
    public const int MaxMaxFrameBytes = 8 * 1024 * 1024;
    public const int MaxRequestIdLength = 128;
    public const int MaxLogCharacters = 16 * 1024;
}
