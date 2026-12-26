using System.IO;
using System.Text.Json;
using ChuangJie.Launcher.Core;
using Microsoft.Web.WebView2.Core;
using System.Net.Http.Headers;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private MaterialOutputService? materialOutput;
    private MaterialOutputService MaterialOutput => materialOutput ??= new MaterialOutputService(InstallationRoot);

    private void OnOutputImageRequested(object? sender, CoreWebView2WebResourceRequestedEventArgs e)
    {
        if (sender is not CoreWebView2 core || !Uri.TryCreate(e.Request.Uri, UriKind.Absolute, out var uri)
            || uri.Scheme != "https" || uri.Host != MaterialOutputService.ImageHost) return;

        const string headers = "Cross-Origin-Resource-Policy: same-site\r\nX-Content-Type-Options: nosniff\r\n";
        try
        {
            if (e.ResourceContext is not (CoreWebView2WebResourceContext.Image or CoreWebView2WebResourceContext.Media) || e.Request.Method != "GET")
                throw new InvalidDataException("请求不是输出媒体读取操作。");

            var path = MaterialOutput.ResolveMediaPath(Uri.UnescapeDataString(uri.AbsolutePath[1..]));
            var contentType = MaterialOutputImage.ContentType(Path.GetExtension(path));
            var info = new FileInfo(path);
            var rangeHeader = contentType.StartsWith("video/", StringComparison.Ordinal) && e.Request.Headers.Contains("Range")
                ? e.Request.Headers.GetHeader("Range") : null;
            if (string.IsNullOrWhiteSpace(rangeHeader))
            {
                var stream = File.Open(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
                e.Response = core.Environment.CreateWebResourceResponse(stream, 200, "OK", headers + $"Content-Type: {contentType}\r\nAccept-Ranges: bytes\r\nContent-Length: {info.Length}\r\n");
            }
            else
            {
                if (!RangeHeaderValue.TryParse(rangeHeader, out var requested) || requested.Unit != "bytes" || requested.Ranges.Count != 1)
                {
                    e.Response = core.Environment.CreateWebResourceResponse(null, 416, "Range Not Satisfiable", headers + $"Content-Range: bytes */{info.Length}\\r\\n");
                    return;
                }
                var range = requested.Ranges.Single();
                var start = range.From ?? Math.Max(0, info.Length - (range.To ?? 0));
                var end = range.From.HasValue ? range.To ?? info.Length - 1 : info.Length - 1;
                if (start < 0 || end < start || start >= info.Length)
                {
                    e.Response = core.Environment.CreateWebResourceResponse(null, 416, "Range Not Satisfiable", headers + $"Content-Range: bytes */{info.Length}\\r\\n");
                    return;
                }
                end = Math.Min(end, info.Length - 1);
                var length = end - start + 1;
                var stream = File.Open(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
                stream.Position = start;
                var limited = new LimitedReadStream(stream, length);
                e.Response = core.Environment.CreateWebResourceResponse(limited, 206, "Partial Content", headers + $"Content-Type: {contentType}\r\nAccept-Ranges: bytes\r\nContent-Range: bytes {start}-{end}/{info.Length}\r\nContent-Length: {length}\r\n");
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or ArgumentException)
        {
            e.Response = core.Environment.CreateWebResourceResponse(null, 404, "Not Found", headers);
        }
    }

    private sealed class LimitedReadStream(Stream inner, long length) : Stream
    {
        private readonly long start = inner.Position;
        public override bool CanRead => inner.CanRead;
        public override bool CanSeek => inner.CanSeek;
        public override bool CanWrite => false;
        public override long Length => length;
        public override long Position
        {
            get => inner.Position - start;
            set => Seek(value, SeekOrigin.Begin);
        }
        public override int Read(byte[] buffer, int offset, int count)
        {
            var remaining = length - Position;
            return remaining <= 0 ? 0 : inner.Read(buffer, offset, (int)Math.Min(count, remaining));
        }
        public override ValueTask<int> ReadAsync(Memory<byte> buffer, CancellationToken cancellationToken = default)
        {
            var remaining = length - Position;
            return remaining <= 0 ? ValueTask.FromResult(0) : inner.ReadAsync(buffer[..(int)Math.Min(buffer.Length, remaining)], cancellationToken);
        }
        protected override void Dispose(bool disposing) { if (disposing) inner.Dispose(); base.Dispose(disposing); }
        public override void Flush() => throw new NotSupportedException();
        public override long Seek(long offset, SeekOrigin origin)
        {
            var position = origin switch
            {
                SeekOrigin.Begin => offset,
                SeekOrigin.Current => checked(Position + offset),
                SeekOrigin.End => checked(length + offset),
                _ => throw new ArgumentOutOfRangeException(nameof(origin))
            };
            if (position < 0 || position > length) throw new IOException("输出媒体范围超出文件长度。");
            return inner.Seek(start + position, SeekOrigin.Begin) - start;
        }
        public override void SetLength(long value) => throw new NotSupportedException();
        public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();
    }
    private Task DispatchOutputAsync(JsonElement payload)
    {
        var requestId = PayloadString(payload, "requestId");
        if (string.IsNullOrWhiteSpace(requestId) || requestId.Length > 160)
            throw new ArgumentException("输出图片请求标识无效。");
        var operation = PayloadString(payload, "operation");
        if (operation is not ("list" or "library"))
            throw new InvalidDataException("未知的输出图片操作。");
        try
        {
            var images = MaterialOutput.ListImages();
            PostUi(new { type = "output.result", requestId, ok = true, rootPath = MaterialOutput.RootPath, images });
        }
        catch (Exception ex)
        {
            AppendLog("输出图片读取失败：" + ex.Message);
            PostUi(new { type = "output.result", requestId, ok = false, error = ex.Message });
        }
        return Task.CompletedTask;
    }
}








