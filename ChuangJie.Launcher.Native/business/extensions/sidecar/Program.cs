using System.Collections.Concurrent;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Threading.Channels;

namespace ChuangJie.Launcher.ExtensionHost;

internal sealed record HostRequest(JsonElement Root, string Id, string Operation);

internal static class Program
{
    private const int MaxJsonDepth = 32;

    public static async Task<int> Main()
    {
        using var input = Console.OpenStandardInput();
        using var protocolOutput = Console.OpenStandardOutput();
        using var err = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false))
        {
            AutoFlush = true,
        };
        Console.SetOut(TextWriter.Synchronized(err));
        Console.SetError(TextWriter.Synchronized(err));

        var reader = new BoundedLineReader(input);
        var writer = new ProtocolWriter(protocolOutput);
        var session = new ExtensionSession(writer);
        var queue = Channel.CreateUnbounded<HostRequest>(new UnboundedChannelOptions
        {
            SingleReader = true,
            SingleWriter = true,
            AllowSynchronousContinuations = false,
        });
        var active = new ConcurrentDictionary<string, CancellationTokenSource>(StringComparer.Ordinal);
        var pendingCancellations = new ConcurrentDictionary<string, byte>(StringComparer.Ordinal);

        var readerTask = Task.Run(async () =>
        {
            try
            {
                while (true)
                {
                    byte[]? frame;
                    try
                    {
                        frame = await reader.ReadLineAsync(session.MaxFrameBytes, CancellationToken.None)
                            .ConfigureAwait(false);
                    }
                    catch (FrameTooLargeException exception)
                    {
                        WriteImmediateError(writer, session.MaxFrameBytes, "request_too_large", exception.Message);
                        return;
                    }
                    if (frame is null)
                        return;

                    JsonElement root;
                    try
                    {
                        using var document = JsonDocument.Parse(frame, new JsonDocumentOptions
                        {
                            AllowTrailingCommas = false,
                            CommentHandling = JsonCommentHandling.Disallow,
                            MaxDepth = MaxJsonDepth,
                        });
                        root = document.RootElement.Clone();
                    }
                    catch (JsonException exception)
                    {
                        WriteImmediateError(writer, session.MaxFrameBytes, "invalid_request",
                            $"扩展宿主请求不是有效 JSON：{exception.Message}");
                        continue;
                    }

                    if (root.ValueKind != JsonValueKind.Object)
                    {
                        WriteImmediateError(writer, session.MaxFrameBytes, "invalid_request",
                            "扩展宿主请求必须是 JSON 对象。");
                        continue;
                    }

                    var type = ReadString(root, "type");
                    if (string.Equals(type, "cancel", StringComparison.Ordinal))
                    {
                        var cancelId = ReadString(root, "id");
                        if (string.IsNullOrWhiteSpace(cancelId) || cancelId.Length > ExtensionProtocol.MaxRequestIdLength)
                        {
                            WriteImmediateError(writer, session.MaxFrameBytes, "invalid_request",
                                "取消通知缺少有效请求 ID。");
                            continue;
                        }
                        pendingCancellations[cancelId] = 1;
                        if (active.TryGetValue(cancelId, out var cancellation))
                        {
                            try
                            {
                                cancellation.Cancel();
                            }
                            catch (ObjectDisposedException)
                            {
                            }
                        }
                        continue;
                    }

                    var id = ReadString(root, "id");
                    if (string.IsNullOrWhiteSpace(id) || id.Length > ExtensionProtocol.MaxRequestIdLength)
                    {
                        WriteImmediateError(writer, session.MaxFrameBytes, "invalid_request",
                            "扩展宿主请求缺少有效 ID。");
                        continue;
                    }
                    var operation = ReadString(root, "op");
                    if (string.IsNullOrWhiteSpace(operation))
                    {
                        var response = BaseFailure(id, "invalid_request", "扩展宿主请求缺少 op。");
                        writer.TryWrite(response, session.MaxFrameBytes, out _);
                        continue;
                    }

                    await queue.Writer.WriteAsync(new HostRequest(root, id, operation)).ConfigureAwait(false);
                }
            }
            finally
            {
                queue.Writer.TryComplete();
            }
        });

        try
        {
            await foreach (var request in queue.Reader.ReadAllAsync().ConfigureAwait(false))
            {
                using var cancellation = new CancellationTokenSource();
                active[request.Id] = cancellation;
                if (pendingCancellations.TryRemove(request.Id, out _))
                    cancellation.Cancel();

                JsonObject response;
                try
                {
                    response = await session.HandleAsync(request.Root, request.Id, cancellation.Token)
                        .ConfigureAwait(false);
                }
                catch (OperationCanceledException)
                {
                    response = BaseFailure(request.Id, "cancelled", "扩展宿主请求已取消。");
                }
                catch (Exception exception)
                {
                    response = BaseFailure(request.Id, "internal_error",
                        $"扩展宿主内部错误：{exception.GetType().Name}: {exception.Message}");
                }
                finally
                {
                    active.TryRemove(request.Id, out _);
                    pendingCancellations.TryRemove(request.Id, out _);
                }

                response["id"] = request.Id;
                if (!writer.TryWrite(response, session.MaxFrameBytes, out _))
                {
                    var fallback = BaseFailure(request.Id, "response_too_large", "扩展宿主响应超过帧上限。");
                    writer.TryWrite(fallback, session.MaxFrameBytes, out _);
                }

                if (session.ShutdownRequested)
                    break;
            }
        }
        finally
        {
            queue.Writer.TryComplete();
            foreach (var cancellation in active.Values)
            {
                try
                {
                    cancellation.Cancel();
                }
                catch (ObjectDisposedException)
                {
                }
            }
            active.Clear();
        }

        return 0;
    }

    private static string? ReadString(JsonElement root, string property)
    {
        return root.TryGetProperty(property, out var value) && value.ValueKind == JsonValueKind.String
            ? value.GetString()
            : null;
    }

    private static JsonObject BaseFailure(string id, string code, string error)
    {
        return new JsonObject
        {
            ["protocol"] = ExtensionProtocol.Version,
            ["id"] = id,
            ["ok"] = false,
            ["code"] = code,
            ["error"] = error,
        };
    }

    private static void WriteImmediateError(ProtocolWriter writer, int maxFrameBytes, string code, string error)
    {
        writer.TryWrite(BaseFailure(string.Empty, code, error), maxFrameBytes, out _);
    }
}
