using System.IO;
using System.Text.Json;
using ChuangJie.Launcher.Core;
using Microsoft.AspNetCore.DataProtection;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private MaterialShareStore? shareStore;
    private ShareServer? shareServer;
    private Uri? shareOrigin;
    private readonly ShareTunnel shareTunnel = new();
    private readonly ShareTunnel[] shareRelays = Enumerable.Range(0,9).Select(_ => new ShareTunnel()).ToArray();
    private readonly SemaphoreSlim shareGate = new(1,1);
    private readonly CancellationTokenSource shareLifetime = new();
    private string? shareNetworkError;
    private Task? shareMaintenance;
    private Task? shareRelayStartup;
    private DateTimeOffset nextPrimaryAttempt;
    private DateTimeOffset nextRelayAttempt;

    private ShareRoutes CurrentShareRoutes() =>
        new(shareTunnel.Address,shareRelays.Select(relay => relay.Address).OfType<Uri>().ToArray());

    private MaterialShareStore ShareStore
    {
        get
        {
            if (shareStore != null) return shareStore;
            var directory = Path.Combine(dataRoot,"shares");
            var provider = DataProtectionProvider.Create(new DirectoryInfo(Path.Combine(directory,"keys")),
                builder => builder.SetApplicationName("ChuangJie Launcher Shares").ProtectKeysWithDpapi());
            var protector = provider.CreateProtector("LastDownloadPassword.v1");
            return shareStore = new(directory,protector.Protect,protector.Unprotect);
        }
    }

    private async Task DispatchSharesAsync(JsonElement payload)
    {
        var requestId = PayloadString(payload,"requestId");
        if (requestId.Length is 0 or >160) throw new InvalidDataException("分享请求标识无效。");
        await shareGate.WaitAsync();
        try
        {
            if (closing) return;
            var database = ShareStore;
            var action = PayloadString(payload,"action");
            var body = payload.TryGetProperty("body",out var value) ? value : default;
            switch (action)
            {
                case "list": break;
                case "retry": await StartShareTunnelAsync(); break;
                case "create":
                {
                    var selection = ReadShareSelection(body);
                    await RequireShareContentAsync(selection);
                    var duration = body.GetProperty("duration").GetInt32();
                    var unit = PayloadString(body,"unit");
                    var note = PayloadString(body,"note");
                    var password = PayloadString(body,"password");
                    var reuse = body.TryGetProperty("reusePassword",out var setting) && setting.ValueKind == JsonValueKind.True;
                    await Task.Run(() => database.Create(selection,duration,unit,note,password,reuse),shareLifetime.Token);
                    await StartShareTunnelAsync();
                    break;
                }
                case "edit":
                {
                    var selection = ReadShareSelection(body);
                    database.Change(PayloadString(body,"token"),action,selection);
                    break;
                }
                case "cancel": case "delete":
                    database.Change(PayloadString(body,"token"),action);
                    break;
                default: throw new InvalidDataException("未知的分享操作。");
            }
            var (shares,defaults) = database.List();
            var address = shareTunnel.Address;
            PostUi(new
            {
                type="shares.result",requestId,ok=true,
                shares = shares.Select(share => new { share.Token,share.ExpiresAt,share.Note,share.Selection,share.Cancelled,
                    share.HasPassword,url = address == null || share.Cancelled ? null : new Uri(address,$"/s/{share.Token}/").AbsoluteUri }),
                defaults = new { defaults.Selection,defaults.Duration,defaults.Unit,defaults.Note,hasPassword=defaults.ProtectedPassword != null },
                networkError = shareNetworkError ?? (address == null && shares.Any(share => !share.Cancelled) ? "分享隧道未连接。" : null)
            });
        }
        catch (Exception ex)
        {
            if (!closing) PostUi(new { type="shares.result",requestId,ok=false,error=ex.Message });
        }
        finally { shareGate.Release(); }
    }

    private static ShareSelection ReadShareSelection(JsonElement body)
    {
        var selection = body.GetProperty("selection").Deserialize<ShareSelection>(new JsonSerializerOptions(JsonSerializerDefaults.Web));
        if (selection?.Categories == null || selection.Materials == null ||
            selection.Categories.Keys.Concat(selection.Materials.Keys).Any(id => id.Length is 0 or >160))
            throw new InvalidDataException("分享选择无效。");
        return selection;
    }

    private async Task RequireShareContentAsync(ShareSelection selection)
    {
        await materialGate.WaitAsync(shareLifetime.Token);
        try
        {
            var snapshot = await Task.Run(() => selection.Apply(MaterialLibrary.ReadRaw()),shareLifetime.Token);
            if (!selection.All && snapshot.Materials.Count == 0 && snapshot.Categories.Count == 0)
                throw new InvalidDataException("请选择要分享的素材或分类。");
        }
        finally { materialGate.Release(); }
    }

    private async Task StartShareTunnelAsync()
    {
        if (testing || closing) return;
        if (shareTunnel.Address == null) nextPrimaryAttempt = DateTimeOffset.UtcNow.AddMinutes(5);
        try
        {
            if (shareOrigin == null)
            {
                var server = new ShareServer(ShareStore,MaterialLibrary,materialGate,
                    Path.Combine(LauncherPaths.LogsRoot(dataRoot),"shares"),AppendLog,CurrentShareRoutes);
                shareOrigin = await server.StartAsync(shareLifetime.Token);
                shareServer = server;
            }
            using var http = UpdateClient();
            await shareTunnel.StartAsync(shareOrigin,Path.Combine(InstallationRoot,"tools","share"),http,shareLifetime.Token);
            shareNetworkError = null;
            StartShareRelays();
        }
        catch (OperationCanceledException) when (closing) {}
        catch (Exception ex)
        {
            shareNetworkError = "分享隧道连接失败。请检查网络后重试。";
            AppendLog(shareNetworkError+" "+ex.GetType().Name+" "+ex.Message);
        }
    }

    private void StartShareRelays()
    {
        var now = DateTimeOffset.UtcNow;
        if (closing || shareOrigin == null || shareTunnel.Address == null || shareRelayStartup is { IsCompleted:false } ||
            now < nextRelayAttempt || shareRelays.All(relay => relay.Address != null)) return;
        nextRelayAttempt = now.AddMinutes(5);
        shareRelayStartup = StartShareRelaysAsync(shareOrigin);
    }

    private async Task StartShareRelaysAsync(Uri origin)
    {
        using var http = UpdateClient();
        var cache = Path.Combine(InstallationRoot,"tools","share");
        foreach (var relay in shareRelays.Where(relay => relay.Address == null))
        {
            try { await relay.StartAsync(origin,cache,http,shareLifetime.Token); }
            catch (OperationCanceledException) when (shareLifetime.IsCancellationRequested) { return; }
            catch (Exception ex)
            {
                AppendLog("分享辅助隧道连接失败："+ex.Message);
                break;
            }
        }
    }

    private async Task MaintainSharesAsync()
    {
        var directory = Path.Combine(dataRoot,"shares");
        try
        {
            if (File.Exists(Path.Combine(directory,"shares.json")))
            {
                await shareGate.WaitAsync(shareLifetime.Token);
                try { if (ShareStore.List().Shares.Any(share => !share.Cancelled)) await StartShareTunnelAsync(); }
                finally { shareGate.Release(); }
            }
            using var timer = new PeriodicTimer(TimeSpan.FromMinutes(1));
            while (await timer.WaitForNextTickAsync(shareLifetime.Token))
            {
                if (File.Exists(Path.Combine(directory,"shares.json")))
                {
                    await shareGate.WaitAsync(shareLifetime.Token);
                    try
                    {
                        if (!ShareStore.List().Shares.Any(share => !share.Cancelled)) continue;
                        if (shareTunnel.Address != null) StartShareRelays();
                        else if (DateTimeOffset.UtcNow >= nextPrimaryAttempt) await StartShareTunnelAsync();
                    }
                    finally { shareGate.Release(); }
                }
            }
        }
        catch (OperationCanceledException) when (shareLifetime.IsCancellationRequested) {}
        catch (Exception ex) { AppendLog("读取分享记录失败："+ex.Message); }
    }

    private async Task CloseSharesAsync()
    {
        shareLifetime.Cancel();
        if (shareMaintenance != null) await shareMaintenance;
        await shareGate.WaitAsync();
        try
        {
            try { if (shareRelayStartup != null) await shareRelayStartup; }
            finally
            {
                foreach (var relay in shareRelays) relay.Dispose();
                shareTunnel.Dispose();
                if (shareServer != null) await shareServer.DisposeAsync();
            }
        }
        catch (Exception ex) { AppendLog("关闭分享服务失败："+ex.Message); }
        finally { shareGate.Release(); }
    }
}
