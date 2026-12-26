using System.IO.Compression;
using System.Net;
using System.Security.Cryptography;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class TelaUpdateTests
{
    public static IEnumerable<TestCase> Cases =>
    [
        new("tela release metadata rejects untrusted URL, hash and CUDA variant", ReleaseValidation),
        new("tela managed versions stay under launcher tools root", ManagedPaths),
        new("tela update downloads verifies extracts and activates a version", InstallAndActivate),
        new("tela update rejects ZIP traversal and declared size mismatch", UnsafeArchive),
        new("tela release fallback uses official checksums and bounded stable history", ReleaseFallback),
        new("tela update can retry a failed verification and activate an existing version", RetryAndLegacyActivation),
        new("tela installed versions can be selected for rollback", RollbackInstalledVersion)
    ];

    private static Task ReleaseValidation()
    {
        var valid = Asset();
        TelaUpdateService.ValidateReleaseAsset(valid);
        foreach (var invalid in new[]
        {
            valid with { DownloadUrl = new Uri("http://github.com/sfumato-ai/tela/releases/download/v0.5.26/tela.zip") },
            valid with { DownloadUrl = new Uri("https://example.com/tela.zip") },
            valid with { Sha256 = new string('0', 63) },
            valid with { Variant = "cu121" }
        })
            try { TelaUpdateService.ValidateReleaseAsset(invalid); throw new Exception("invalid release metadata accepted"); }
            catch (ArgumentException) { }
        return Task.CompletedTask;
    }

    private static Task ManagedPaths()
    {
        var root = Test.Fixture("tela-managed");
        var service = new TelaUpdateService(root);
        var path = service.VersionDirectory("v0.5.26", "cu128");
        Test.True(path.StartsWith(service.VersionsRoot + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase));
        try { service.VersionDirectory("v0.5.26/escape", "cu128"); throw new Exception("version traversal accepted"); }
        catch (ArgumentException) { }
        try { service.VersionDirectory("v0.5.26", "cu128\escape"); throw new Exception("variant traversal accepted"); }
        catch (ArgumentException) { }
        return Task.CompletedTask;
    }

    private static async Task InstallAndActivate()
    {
        var archive = Zip("tela.exe", "fixture executable");
        var root = Test.Fixture("tela-install");
        using var http = new HttpClient(new Handler(archive));
        var runner = new FakeRunner();
        var service = new TelaUpdateService(root, new DownloadService(http, new DownloadPolicy { AttemptsPerSource = 1, RetryDelay = TimeSpan.Zero }), runner);
        var asset = Asset(archive);
        var installed = await service.InstallAsync(asset, runDoctor: true);
        Test.True(File.Exists(installed.Executable));
        Test.True(installed.Directory.StartsWith(service.VersionsRoot, StringComparison.OrdinalIgnoreCase));
        Test.Equal(2, runner.Commands.Count);
        await service.ActivateAsync(installed);
        var current = service.ReadCurrent();
        Test.True(current != null);
        Test.Equal(installed.Executable, current!.Executable);
        Test.Equal(installed.Version, current.Version);
    }

    private static async Task UnsafeArchive()
    {
        var root = Test.Fixture("tela-unsafe");
        var traversal = Zip("../escaped.exe", "unsafe");
        using var firstHttp = new HttpClient(new Handler(traversal));
        var first = new TelaUpdateService(root, new DownloadService(firstHttp, new DownloadPolicy { AttemptsPerSource = 1, RetryDelay = TimeSpan.Zero }), new FakeRunner());
        await Test.ThrowsAsync<InvalidDataException>(() => first.InstallAsync(Asset(traversal)));
        Test.True(!File.Exists(Path.Combine(root, "escaped.exe")));

        var valid = Zip("tela.exe", "valid");
        using var secondHttp = new HttpClient(new Handler(valid));
        var second = new TelaUpdateService(Path.Combine(root, "size"), new DownloadService(secondHttp, new DownloadPolicy { AttemptsPerSource = 1, RetryDelay = TimeSpan.Zero }), new FakeRunner());
        await Test.ThrowsAsync<InvalidDataException>(() => second.InstallAsync(Asset(valid) with { Size = valid.Length + 1 }));
    }

    private static async Task ReleaseFallback()
    {
        using var http = new HttpClient(new ReleaseFallbackHandler());
        var service = new TelaUpdateService(Test.Fixture("tela-release-fallback"), metadataClient: http);
        var assets = await service.ReadReleaseAssetsAsync(new Uri("https://api.github.com/repos/sfumato-ai/tela/releases?per_page=10"), 3);
        Test.Equal(6, assets.Count);
        Test.True(assets.All(asset => asset.Size is > 0 && asset.Sha256.Length == 64));
        Test.True(assets.Any(asset => asset.Version == "v0.5.26" && asset.Variant == "cu134"));
        Test.True(assets.All(asset => asset.DownloadUrl.Host.Equals("github.com", StringComparison.OrdinalIgnoreCase)));
    }

    private static async Task RetryAndLegacyActivation()
    {
        var root = Test.Fixture("tela-retry");
        var archive = Zip("bin/tela.exe", "retry fixture");
        using var http = new HttpClient(new Handler(archive));
        var runner = new FirstHelpFailsRunner();
        var service = new TelaUpdateService(root, new DownloadService(http, new DownloadPolicy { AttemptsPerSource = 1, RetryDelay = TimeSpan.Zero }), runner);
        await Test.ThrowsAsync<InvalidDataException>(() => service.InstallAsync(Asset(archive)));
        var installed = await service.InstallAsync(Asset(archive));
        Test.Equal(2, runner.Commands.Count);
        Test.True(File.Exists(installed.Executable));
        await service.ActivateAsync(installed);
        Test.Equal(installed.Version, service.ReadCurrent()!.Version);
        var secondVariant = Asset(archive) with
        {
            Variant = "cu134",
            DownloadUrl = new Uri("https://github.com/sfumato-ai/tela/releases/download/v0.5.26/tela-windows-x86_64-cu134.zip")
        };
        await service.InstallAsync(secondVariant);
        var unverified = service.VersionDirectory("v0.5.25", "cu128");
        Directory.CreateDirectory(unverified);
        await File.WriteAllBytesAsync(Path.Combine(unverified, "tela.exe"), [1, 2, 3, 4]);
        var malformedReceipt = service.VersionDirectory("v0.5.24", "cu128");
        Directory.CreateDirectory(malformedReceipt);
        await File.WriteAllBytesAsync(Path.Combine(malformedReceipt, "tela.exe"), [1, 2, 3, 4]);
        await File.WriteAllTextAsync(Path.Combine(malformedReceipt, ".tela-receipt.json"), "[]");
        var installedVersions = service.ListInstalled();
        Test.Equal(2, installedVersions.Count);
        Test.True(installedVersions.Any(item => item.Variant == "cu128"));
        Test.True(installedVersions.Any(item => item.Variant == "cu134"));

        var legacyRoot = Test.Fixture("tela-legacy-activate");
        var legacy = new TelaUpdateService(legacyRoot, runner: new FakeRunner());
        var directory = legacy.VersionDirectory("v0.5.26", "cu128");
        Directory.CreateDirectory(directory);
        var executable = Path.Combine(directory, "tela.exe");
        await File.WriteAllBytesAsync(executable, [1, 2, 3, 4]);
        var oldVersion = new TelaManagedVersion { Version = "v0.5.26", Variant = "cu128", Directory = directory, Executable = executable, Sha256 = new string('a', 64), InstalledAt = DateTimeOffset.UtcNow };
        await legacy.ActivateAsync(oldVersion);
        Test.Equal(oldVersion.Version, legacy.ReadCurrent()!.Version);
    }

    private static async Task RollbackInstalledVersion()
    {
        var root = Test.Fixture("tela-rollback");
        var olderArchive = Zip("tela.exe", "older verified build");
        var newerArchive = Zip("tela.exe", "newer verified build");
        using var http = new HttpClient(new MultiArchiveHandler(olderArchive, newerArchive));
        var service = new TelaUpdateService(root, new DownloadService(http, new DownloadPolicy { AttemptsPerSource = 1, RetryDelay = TimeSpan.Zero }), new FakeRunner());
        var olderAsset = Asset(olderArchive) with
        {
            Version = "v0.5.25",
            DownloadUrl = new Uri("https://github.com/sfumato-ai/tela/releases/download/v0.5.25/tela-windows-x86_64-cu128.zip")
        };
        var newer = await service.InstallAsync(Asset(newerArchive));
        var older = await service.InstallAsync(olderAsset);

        var installed = service.ListInstalled();
        Test.Equal(2, installed.Count);
        Test.True(installed.Any(item => item.Version == older.Version && item.Sha256 == older.Sha256));
        Test.True(installed.Any(item => item.Version == newer.Version && item.Sha256 == newer.Sha256));

        await service.ActivateAsync(newer);
        Test.Equal(newer.Version, service.ReadCurrent()!.Version);
        await service.ActivateAsync(older);
        Test.Equal(older.Version, service.ReadCurrent()!.Version);
        await service.ActivateAsync(newer);
        Test.Equal(newer.Version, service.ReadCurrent()!.Version);
    }

    private static TelaReleaseAsset Asset(byte[]? archive = null)
    {
        var bytes = archive ?? Zip("tela.exe", "fixture executable");
        return new()
        {
            Version = "v0.5.26",
            Variant = "cu128",
            DownloadUrl = new Uri("https://github.com/sfumato-ai/tela/releases/download/v0.5.26/tela-windows-x86_64-cu128.zip"),
            Sha256 = Convert.ToHexString(SHA256.HashData(bytes)),
            Size = bytes.Length
        };
    }

    private static byte[] Zip(string name, string value)
    {
        using var stream = new MemoryStream();
        using (var archive = new ZipArchive(stream, ZipArchiveMode.Create, leaveOpen: true))
        using (var output = archive.CreateEntry(name).Open())
            output.Write(System.Text.Encoding.UTF8.GetBytes(value));
        return stream.ToArray();
    }

    private sealed class Handler(byte[] payload) : HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
            => Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent(payload) });
    }

    private sealed class MultiArchiveHandler(byte[] older, byte[] newer) : HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
        {
            var payload = request.RequestUri!.AbsolutePath.Contains("/v0.5.25/", StringComparison.OrdinalIgnoreCase) ? older : newer;
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent(payload) });
        }
    }

    private sealed class ReleaseFallbackHandler : HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
        {
            var path = request.RequestUri!.AbsolutePath;
            if (request.RequestUri.Host.Equals("api.github.com", StringComparison.OrdinalIgnoreCase))
                return Task.FromResult(new HttpResponseMessage(HttpStatusCode.Forbidden) { RequestMessage = request });
            if (path.Equals("/sfumato-ai/tela/releases/latest", StringComparison.OrdinalIgnoreCase))
                return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { RequestMessage = new HttpRequestMessage(HttpMethod.Get, "https://github.com/sfumato-ai/tela/releases/tag/v0.5.26"), Content = new StringContent("latest") });
            if (path.Equals("/sfumato-ai/tela/releases.atom", StringComparison.OrdinalIgnoreCase))
            {
                var atom = string.Join("", new[] { "v0.5.26", "v0.5.25", "v0.5.24", "v0.5.23" }.Select(tag => $"<entry><link href='{tag}'/></entry>"));
                atom = string.Join("", new[] { "v0.5.26", "v0.5.25", "v0.5.24", "v0.5.23" }.Select(tag => $"<entry><link href='https://github.com/sfumato-ai/tela/releases/tag/{tag}'/></entry>"));
                return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { RequestMessage = request, Content = new StringContent($"<feed>{atom}</feed>") });
            }
            if (path.EndsWith("/SHA256SUMS.txt", StringComparison.OrdinalIgnoreCase))
            {
                var tag = path.Split('/')[5];
                var lines = new[] { "cu128", "cu134" }.Select(variant =>
                {
                    var name = $"tela-windows-x86_64-{variant}.zip";
                    var digest = Convert.ToHexString(SHA256.HashData(System.Text.Encoding.UTF8.GetBytes(tag + name))).ToLowerInvariant();
                    return $"{digest}  {name}";
                });
                return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { RequestMessage = request, Content = new StringContent(string.Join((char)10, lines)) });
            }
            if (request.Method == HttpMethod.Head && path.Contains("/releases/download/", StringComparison.OrdinalIgnoreCase))
            {
                var content = new ByteArrayContent(new byte[128]);
                content.Headers.ContentLength = 128;
                return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { RequestMessage = request, Content = content });
            }
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.NotFound) { RequestMessage = request });
        }
    }

    private sealed class FakeRunner : IProcessRunner
    {
        public List<CommandSpec> Commands { get; } = [];
        public Task<CommandResult> RunAsync(CommandSpec command, Action<string>? onOutput = null, CancellationToken cancellationToken = default)
        {
            Commands.Add(command);
            return Task.FromResult(new CommandResult(0, "Tela fixture", ""));
        }
    }

    private sealed class FirstHelpFailsRunner : IProcessRunner
    {
        public List<CommandSpec> Commands { get; } = [];
        private int HelpCount { get; set; }
        public Task<CommandResult> RunAsync(CommandSpec command, Action<string>? onOutput = null, CancellationToken cancellationToken = default)
        {
            Commands.Add(command);
            if (command.Arguments.SequenceEqual(["--help"]) && ++HelpCount == 1)
                return Task.FromResult(new CommandResult(1, "", "verification failed"));
            return Task.FromResult(new CommandResult(0, "Tela fixture", ""));
        }
    }
}
