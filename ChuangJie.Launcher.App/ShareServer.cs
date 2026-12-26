using System.Collections.Concurrent;
using System.IO;
using System.IO.Compression;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using ChuangJie.Launcher.Core;
using ImageMagick;
using Microsoft.AspNetCore.Builder;
using Microsoft.AspNetCore.Hosting;
using Microsoft.AspNetCore.Http;
using Microsoft.Extensions.Hosting;
using Microsoft.Extensions.Logging;

namespace ChuangJie.Launcher.App;

internal sealed class ShareServer(MaterialShareStore store, MaterialLibraryService library, SemaphoreSlim materialGate,
    string logs, Action<string> reportError, Func<ShareRoutes>? routes = null) : IAsyncDisposable
{
    private sealed record UnlockRequest(string? Password);
    private sealed record BatchRequest(string[]? Ids, bool Parallel);
    private sealed record Ticket(string Token, HashSet<string>? Ids, DateTimeOffset ExpiresAt);
    private sealed record DownloadFile(string Id,string Name,string Cover,string UpdatedAt);
    private sealed class ArchiveJob(string token,List<DownloadFile> entries)
    {
        public string Token { get; } = token;
        public List<DownloadFile> Entries { get; } = entries;
        public HashSet<string> Ids { get; } = entries.Select(file => file.Id).ToHashSet(StringComparer.Ordinal);
        public DateTimeOffset LastAccess { get; set; } = DateTimeOffset.UtcNow;
        public CancellationTokenSource Cancellation { get; } = new();
        public Task<FileStream> File { get; set; } = null!;
    }

    private const string CookieName = "cj-share";
    private const string ArchiveName = "创界素材.zip";
    private readonly byte[] cookieKey = RandomNumberGenerator.GetBytes(32);
    private readonly ShareRelayAccess relayAccess = new(routes ?? (() => new(null,[])));
    private readonly ConcurrentDictionary<string,Ticket> tickets = new();
    private readonly Dictionary<string,ArchiveJob> archives = new();
    private readonly object archiveGate = new();
    private readonly SemaphoreSlim archiveSlots = new(4,4);
    private Timer? archiveTimer;
    private readonly object logGate = new();
    private WebApplication? app;

    public async Task<Uri> StartAsync(CancellationToken cancellation)
    {
        var builder = WebApplication.CreateSlimBuilder(new WebApplicationOptions { Args = [], EnvironmentName = Environments.Production });
        builder.Logging.ClearProviders();
        builder.WebHost.ConfigureKestrel(options =>
        {
            options.AddServerHeader = false;
            options.Limits.MaxRequestBodySize = 1024 * 1024;
            options.Listen(IPAddress.Loopback,0);
        });
        var server = builder.Build();
        server.Use(async (context,next) =>
        {
            var headers = context.Response.Headers;
            headers.CacheControl = "no-store";
            headers["X-Content-Type-Options"] = "nosniff";
            headers["X-Frame-Options"] = "DENY";
            headers["Referrer-Policy"] = "no-referrer";
            headers["Cross-Origin-Resource-Policy"] = "same-origin";
            headers["Content-Security-Policy"] = "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; connect-src 'self' https://*.trycloudflare.com; base-uri 'none'; frame-ancestors 'none'; form-action 'none'";
            try { await relayAccess.Handle(context,next); }
            catch (OperationCanceledException) when (context.RequestAborted.IsCancellationRequested) {}
            catch (Exception ex)
            {
                reportError("分享请求处理失败："+ex.GetType().Name+" "+ex.Message);
                if (context.Response.HasStarted) context.Abort();
                else context.Response.StatusCode = StatusCodes.Status500InternalServerError;
            }
        });
        server.MapGet("/s/{token}/", Page);
        server.MapGet("/s/{token}/share.css", (string token) => Asset(token,"share.css","text/css; charset=utf-8"));
        server.MapGet("/s/{token}/share.js", (string token) => Asset(token,"share.js","text/javascript; charset=utf-8"));
        server.MapGet("/s/{token}/catalog", Catalog);
        server.MapGet("/s/{token}/preview", Preview);
        server.MapMethods("/s/{token}/download", [HttpMethods.Get, HttpMethods.Head], SingleDownload);
        server.MapGet("/s/{token}/archive/{ticket}", BatchDownload);
        server.MapMethods("/s/{token}/archive-file/{ticket}", [HttpMethods.Get, HttpMethods.Head], ReadArchive);
        server.MapDelete("/s/{token}/archive-file/{ticket}", ReleaseArchive);
        server.MapPost("/s/{token}/unlock", Unlock);
        server.MapPost("/s/{token}/archive", PrepareBatch);
        try
        {
            await server.StartAsync(cancellation);
            app = server;
            archiveTimer = new Timer(_ => ExpireArchives(),null,TimeSpan.FromMinutes(1),TimeSpan.FromMinutes(1));
            return new Uri(server.Urls.Single());
        }
        catch { await server.DisposeAsync(); throw; }
    }

    private IResult Page(HttpContext context,string token)
    {
        var share = Find(token);
        if (share == null) return Results.Content("分享已过期、取消或不存在。","text/plain; charset=utf-8",statusCode:404);
        if (!context.Request.Path.Value!.EndsWith('/')) return Results.Redirect($"/s/{token}/");
        Log("visit",share,context);
        return Static("index.html","text/html; charset=utf-8");
    }

    private IResult Asset(string token,string name,string contentType) =>
        Find(token) == null ? Results.NotFound() : Static(name,contentType);

    private static IResult Static(string name,string contentType) =>
        Results.File(Path.Combine(AppContext.BaseDirectory,"share",name),contentType);

    private async Task<IResult> Catalog(HttpContext context,string token)
    {
        var share = Find(token);
        if (share == null) return Results.NotFound();
        var snapshot = await Snapshot(share,context.RequestAborted);
        return Results.Json(new
        {
            share.Note, share.ExpiresAt,
            unlocked = CanDownload(context,share),
            categories = snapshot.Categories.Select(category => new { category.Id,category.Name,category.Parent,cover = category.Cover != null }),
            materials = snapshot.Materials.Select(item => new { item.Id,item.Name,item.CategoryId,item.Note,
                cover = item.Cover != null, item.UpdatedAt, extension = Path.GetExtension(item.Cover) }),
            snapshot.Revision
        });
    }

    private async Task<IResult> Preview(HttpContext context,string token,string id,bool? folder)
    {
        var share = Find(token);
        if (share == null) return Results.NotFound();
        var snapshot = await Snapshot(share,context.RequestAborted);
        var relative = folder == true ? snapshot.Categories.Find(category => category.Id == id)?.Cover
            : snapshot.Materials.Find(item => item.Id == id)?.Cover;
        if (relative == null) return Results.NotFound();
        try
        {
            await using var source = await OpenImage(share.Token,id,relative,folder == true,context.RequestAborted);
            using var picture = new MagickImage(source,new MagickReadSettings { FrameIndex = 0,FrameCount = 1,
                Format = ImageFormat(relative) });
            picture.AutoOrient();
            picture.Resize(new MagickGeometry("640x640>"));
            picture.Strip();
            return Results.Bytes(picture.ToByteArray(MagickFormat.WebP),"image/webp");
        }
        catch (Exception ex) when (ex is MagickException or FileNotFoundException or DirectoryNotFoundException)
        {
            return Results.NotFound();
        }
    }

    private async Task<IResult> Unlock(HttpContext context,string token)
    {
        if (!AcceptJson(context)) return Results.StatusCode(415);
        var share = Find(token);
        if (share == null) return Results.NotFound();
        if (CanDownload(context,share)) return Results.NoContent();
        var size = context.Features.Get<Microsoft.AspNetCore.Http.Features.IHttpMaxRequestBodySizeFeature>();
        if (size is { IsReadOnly:false }) size.MaxRequestBodySize = 4096;
        UnlockRequest? input;
        try { input = await context.Request.ReadFromJsonAsync<UnlockRequest>(context.RequestAborted); }
        catch (JsonException) { return Results.BadRequest(); }
        if (input?.Password == null || !share.VerifyPassword(input.Password))
        {
            Log("password_failed",share,context);
            return Results.StatusCode(401);
        }
        context.Response.Cookies.Append(CookieName,CookieValue(share),
            new CookieOptions { Secure=true,HttpOnly=true,SameSite=Microsoft.AspNetCore.Http.SameSiteMode.Lax,Expires=share.ExpiresAt,Path=$"/s/{token}/" });
        return Results.NoContent();
    }

    private async Task<IResult> SingleDownload(HttpContext context,string token,string id)
    {
        var share = Find(token);
        if (share == null) return Results.NotFound();
        if (!CanDownload(context,share)) return Results.StatusCode(401);
        var snapshot = await Snapshot(share,context.RequestAborted);
        var item = snapshot.Materials.Find(candidate => candidate.Id == id);
        if (item?.Cover == null) return Results.NotFound();
        FileStream source;
        try { source = await OpenImage(token,item.Id,item.Cover,false,context.RequestAborted); }
        catch (Exception ex) when (ex is FileNotFoundException or DirectoryNotFoundException) { return Results.NotFound(); }
        var filename = item.Name + Path.GetExtension(item.Cover);
        try
        {
            var changed = File.GetLastWriteTimeUtc(source.SafeFileHandle).Ticks;
            var created = File.GetCreationTimeUtc(source.SafeFileHandle).Ticks;
            var identity = Encoding.UTF8.GetBytes($"{item.Cover}\n{item.UpdatedAt}\n{source.Length:x}\n{changed:x}\n{created:x}");
            var tag = new Microsoft.Net.Http.Headers.EntityTagHeaderValue($"\"{Convert.ToHexStringLower(SHA256.HashData(identity))}\"");
            relayAccess.Offer(context,tag.ToString());
            var range = context.Request.GetTypedHeaders().Range;
            if (HttpMethods.IsGet(context.Request.Method) && (range == null || range.Ranges.FirstOrDefault()?.From == 0))
                Log("download",share,context,1,id);
            context.Response.Headers.CacheControl = "no-store, no-transform";
            return Results.Stream(source,"application/octet-stream",filename,entityTag:tag,enableRangeProcessing:true);
        }
        catch
        {
            await source.DisposeAsync();
            throw;
        }
    }

    private async Task<IResult> PrepareBatch(HttpContext context,string token)
    {
        if (!AcceptJson(context)) return Results.StatusCode(415);
        var share = Find(token);
        if (share == null) return Results.NotFound();
        if (!CanDownload(context,share)) return Results.StatusCode(401);
        BatchRequest? input;
        try { input = await context.Request.ReadFromJsonAsync<BatchRequest>(context.RequestAborted); }
        catch (JsonException) { return Results.BadRequest(); }
        if (input == null || input.Ids is { Length:0 } || input.Ids?.Any(id => string.IsNullOrEmpty(id) || id.Length > 160) == true)
            return Results.BadRequest();
        var now = DateTimeOffset.UtcNow;
        foreach (var candidate in tickets)
            if (candidate.Value.ExpiresAt <= now) tickets.TryRemove(candidate.Key,out _);
        var ticket = Convert.ToHexStringLower(RandomNumberGenerator.GetBytes(24));
        var ids = input.Ids?.ToHashSet(StringComparer.Ordinal);
        if (input.Parallel)
        {
            var entries = await BatchEntries(share,ids,context.RequestAborted);
            if (entries.Count == 0) return Results.NotFound();
            lock (archiveGate)
            {
                if (!archiveSlots.Wait(0)) return Results.StatusCode(503);
                var job = new ArchiveJob(token,entries);
                job.File = Task.Run(() => WriteArchive(share,entries,job.Cancellation.Token));
                archives.Add(ticket,job);
            }
            return Results.Json(new { url = $"archive-file/{ticket}", name = ArchiveName },statusCode:202);
        }
        var expires = now.AddMinutes(2);
        tickets[ticket] = new(token,ids,share.ExpiresAt < expires ? share.ExpiresAt : expires);
        return Results.Json(new { url = $"archive/{ticket}" });
    }

    private async Task<IResult> BatchDownload(HttpContext context,string token,string ticket)
    {
        var share = Find(token);
        if (share == null) return Results.NotFound();
        if (!CanDownload(context,share)) return Results.StatusCode(401);
        if (!tickets.TryGetValue(ticket,out var request) || request.Token != token ||
            !tickets.TryRemove(ticket,out _) || request.ExpiresAt <= DateTimeOffset.UtcNow) return Results.NotFound();
        var entries = await BatchEntries(share,request.Ids,context.RequestAborted);
        if (entries.Count == 0) return Results.NotFound();
        if (!archiveSlots.Wait(0)) return Results.StatusCode(503);
        context.Response.OnCompleted(() =>
        {
            archiveSlots.Release();
            return Task.CompletedTask;
        });
        var file = await WriteArchive(share,entries,context.RequestAborted);
        Log("download",share,context,entries.Count,entries.Count == 1 ? entries[0].Id : null);
        return Results.Stream(file,"application/zip",ArchiveName);
    }

    private async Task<List<DownloadFile>> BatchEntries(MaterialShare share,HashSet<string>? ids,CancellationToken cancellation)
    {
        var snapshot = await Snapshot(share,cancellation);
        return SelectEntries(snapshot,ids);
    }

    private static List<DownloadFile> SelectEntries(MaterialLibrary snapshot,HashSet<string>? ids)
    {
        var entries = snapshot.Materials.Where(item => item.Cover != null && (ids == null || ids.Contains(item.Id)))
            .Select(item => new DownloadFile(item.Id,item.Name + Path.GetExtension(item.Cover),item.Cover!,item.UpdatedAt)).ToList();
        return ids == null || entries.Count == ids.Count ? entries : [];
    }

    private async Task<IResult> ReadArchive(HttpContext context,string token,string ticket)
    {
        var share = Find(token);
        if (share == null) return Results.NotFound();
        if (!CanDownload(context,share)) return Results.StatusCode(401);
        ArchiveJob job;
        lock (archiveGate)
        {
            if (!archives.TryGetValue(ticket,out var existing) || existing.Token != token) return Results.NotFound();
            job = existing;
            job.LastAccess = DateTimeOffset.UtcNow;
            if (!job.File.IsCompleted)
            {
                context.Response.Headers.RetryAfter = "1";
                return Results.StatusCode(202);
            }
            if (!job.File.IsCompletedSuccessfully)
            {
                archives.Remove(ticket);
                _ = DisposeArchive(job);
                return Results.StatusCode(500);
            }
        }
        FileStream file;
        await materialGate.WaitAsync(context.RequestAborted);
        try
        {
            share = Find(token);
            if (share == null) return Results.NotFound();
            if (!CanDownload(context,share)) return Results.StatusCode(401);
            var current = SelectEntries(share.Selection.Apply(library.ReadRaw()),job.Ids);
            lock (archiveGate)
            {
                if (!archives.TryGetValue(ticket,out var existing) || existing != job) return Results.NotFound();
                if (!current.SequenceEqual(job.Entries))
                {
                    archives.Remove(ticket);
                    _ = DisposeArchive(job);
                    return Results.StatusCode(409);
                }
                file = new FileStream(job.File.Result.Name,FileMode.Open,FileAccess.Read,
                    FileShare.ReadWrite | FileShare.Delete,65536,FileOptions.Asynchronous | FileOptions.SequentialScan);
            }
        }
        finally { materialGate.Release(); }
        var range = context.Request.GetTypedHeaders().Range;
        if (HttpMethods.IsGet(context.Request.Method) && (range == null || range.Ranges.FirstOrDefault()?.From == 0))
            Log("download",share,context,job.Entries.Count);
        context.Response.Headers.CacheControl = "no-store, no-transform";
        var tag = new Microsoft.Net.Http.Headers.EntityTagHeaderValue($"\"{ticket}\"");
        relayAccess.Offer(context,tag.ToString());
        return Results.Stream(file,"application/zip",ArchiveName,entityTag:tag,enableRangeProcessing:true);
    }

    private IResult ReleaseArchive(HttpContext context,string token,string ticket)
    {
        var share = Find(token);
        if (share == null) return Results.NotFound();
        if (!CanDownload(context,share)) return Results.StatusCode(401);
        ArchiveJob job;
        lock (archiveGate)
        {
            if (!archives.TryGetValue(ticket,out var existing) || existing.Token != token) return Results.NotFound();
            job = existing;
            archives.Remove(ticket);
        }
        _ = DisposeArchive(job);
        return Results.NoContent();
    }

    private void ExpireArchives()
    {
        var scanStarted = DateTimeOffset.UtcNow;
        var cutoff = scanStarted.AddMinutes(-10);
        List<ArchiveJob> expired = [];
        HashSet<string>? activeShares = null;
        lock (archiveGate)
            if (archives.Count == 0) return;
        try { activeShares = store.List().Shares.Where(share => !share.Cancelled).Select(share => share.Token).ToHashSet(); }
        catch (Exception ex) { reportError("分享 ZIP 清理失败："+ex.GetType().Name+" "+ex.Message); }
        lock (archiveGate)
        {
            foreach (var entry in archives.Where(entry => entry.Value.LastAccess <= cutoff ||
                         entry.Value.File.IsFaulted || entry.Value.File.IsCanceled ||
                         (entry.Value.LastAccess <= scanStarted && activeShares != null &&
                          !activeShares.Contains(entry.Value.Token))).ToArray())
            {
                archives.Remove(entry.Key);
                expired.Add(entry.Value);
            }
        }
        foreach (var job in expired) _ = DisposeArchive(job);
    }

    private async Task DisposeArchive(ArchiveJob job)
    {
        try
        {
            await job.Cancellation.CancelAsync();
            await using var file = await job.File;
        }
        catch (OperationCanceledException) when (job.Cancellation.IsCancellationRequested) {}
        catch (Exception ex) { reportError("分享 ZIP 准备失败："+ex.GetType().Name+" "+ex.Message); }
        finally
        {
            job.Cancellation.Dispose();
            archiveSlots.Release();
        }
    }

    private async Task<FileStream> WriteArchive(MaterialShare share,IReadOnlyList<DownloadFile> entries,CancellationToken cancellation)
    {
        var directory=Path.Combine(Path.GetTempPath(),"ChuangJie","share-downloads");
        Directory.CreateDirectory(directory);
        var temporary=Path.Combine(directory,Guid.NewGuid().ToString("N")+".zip");
        var output=new FileStream(temporary,FileMode.CreateNew,FileAccess.ReadWrite,FileShare.Read | FileShare.Delete,65536,
            FileOptions.Asynchronous | FileOptions.DeleteOnClose);
        try
        {
            var used = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            await using (var archive = await ZipArchive.CreateAsync(output,ZipArchiveMode.Create,true,Encoding.UTF8,cancellation))
            {
                foreach (var file in entries)
                {
                    var stem = Path.GetFileNameWithoutExtension(file.Name);
                    var extension = Path.GetExtension(file.Name);
                    var name = file.Name;
                    for (var suffix = 2; !used.Add(name); suffix++) name = $"{stem} ({suffix}){extension}";
                    await using var source = await OpenImage(share.Token,file.Id,file.Cover,false,cancellation);
                    await using var entry = await archive.CreateEntry(name,CompressionLevel.NoCompression).OpenAsync(cancellation);
                    await source.CopyToAsync(entry,cancellation);
                }
            }
            await output.FlushAsync(cancellation);
            output.Position = 0;
            return output;
        }
        catch
        {
            await output.DisposeAsync();
            throw;
        }
    }

    private async Task<MaterialLibrary> Snapshot(MaterialShare share,CancellationToken cancellation)
    {
        await materialGate.WaitAsync(cancellation);
        try { return share.Selection.Apply(library.ReadRaw()); }
        finally { materialGate.Release(); }
    }

    private async Task<FileStream> OpenImage(string token,string id,string relative,bool folder,CancellationToken cancellation)
    {
        _ = ImageFormat(relative);
        await materialGate.WaitAsync(cancellation);
        try
        {
            var current = Find(token);
            if (current == null) throw new FileNotFoundException();
            var allowed = current.Selection.Apply(library.ReadRaw());
            var currentPath = folder ? allowed.Categories.Find(item => item.Id == id)?.Cover
                : allowed.Materials.Find(item => item.Id == id)?.Cover;
            if (!string.Equals(relative,currentPath,StringComparison.Ordinal)) throw new FileNotFoundException();
            var path = library.ResolveLibraryPath(relative);
            return new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read | FileShare.Delete,65536,
                FileOptions.Asynchronous | FileOptions.SequentialScan);
        }
        finally { materialGate.Release(); }
    }

    private static MagickFormat ImageFormat(string path) => Path.GetExtension(path).ToLowerInvariant() switch
    {
        ".png" => MagickFormat.Png, ".jpg" or ".jpeg" => MagickFormat.Jpeg, ".webp" => MagickFormat.WebP,
        ".gif" => MagickFormat.Gif, ".bmp" => MagickFormat.Bmp, ".avif" => MagickFormat.Avif,
        _ => throw new InvalidDataException("不支持的图片格式。")
    };

    private MaterialShare? Find(string token) =>
        token.Length == 48 && token.All(Uri.IsHexDigit) ? store.Find(token) : null;

    private static bool AcceptJson(HttpContext context) =>
        context.Request.HasJsonContentType() && context.Request.Headers["X-Share-Request"] == "1";

    private string CookieValue(MaterialShare share) =>
        Convert.ToHexString(HMACSHA256.HashData(cookieKey,Encoding.UTF8.GetBytes(share.Token)));

    private bool CanDownload(HttpContext context,MaterialShare share)
    {
        if (!share.HasPassword || relayAccess.IsAuthorized(context)) return true;
        return context.Request.Cookies.TryGetValue(CookieName,out var cookie) && cookie.Length == 64 &&
            CryptographicOperations.FixedTimeEquals(Encoding.UTF8.GetBytes(cookie),Encoding.UTF8.GetBytes(CookieValue(share)));
    }

    private void Log(string action,MaterialShare share,HttpContext context,int? count=null,string? materialId=null)
    {
        var now = DateTimeOffset.UtcNow;
        var forwarded = context.Request.Headers["CF-Connecting-IP"].ToString();
        var visitor = IPAddress.TryParse(forwarded,out var address) ? address : context.Connection.RemoteIpAddress;
        var id = Convert.ToHexStringLower(SHA256.HashData(Encoding.UTF8.GetBytes(share.Token)))[..16];
        try
        {
            lock (logGate)
            {
                Directory.CreateDirectory(logs);
                File.AppendAllText(Path.Combine(logs,$"{now:yyyy-MM-dd}.jsonl"),
                    JsonSerializer.Serialize(new { time=now,action,share=id,ip=visitor?.ToString(),count,materialId }) + "\n");
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        { reportError("分享日志写入失败："+ex.GetType().Name); }
    }

    public async ValueTask DisposeAsync()
    {
        if (app == null) return;
        using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(3));
        try { await app.StopAsync(timeout.Token); }
        finally
        {
            if (archiveTimer != null) await archiveTimer.DisposeAsync();
            ArchiveJob[] pending;
            lock (archiveGate)
            {
                pending = archives.Values.ToArray();
                archives.Clear();
            }
            await Task.WhenAll(pending.Select(DisposeArchive));
            await app.DisposeAsync();
            app = null;
        }
    }
}
