using System.Net;
using System.Net.Http.Headers;
using System.Text;
using System.Text.Json;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class TelaServiceTests
{
    public static IEnumerable<TestCase> Cases =>
    [
        new("tela request payload maps references, audio path and latent upscaler", Payload),
        new("tela HTTP job lifecycle uses documented endpoints", Lifecycle),
        new("tela job response requires id and progress", MissingFields),
        new("tela request policy rejects relative reference audio", InvalidRequest),
        new("tela request policy rejects nested or absolute HTTP upscaler IDs", RejectUnaddressableUpscaler)
    ];

    private static Task Payload()
    {
        var request = new TelaRenderRequest
        {
            Prompt = "a paper boat on a quiet lake",
            References = [new TelaAssetReference { Id = "image-1", Kind = TelaAssetKind.Image, Path = Path.GetFullPath("reference.png") }],
            AudioMode = "path",
            AudioPath = Path.GetFullPath("voice.wav"),
            Frames = 73,
            Width = 736,
            Height = 1024,
            StageOneSteps = 6,
            StageTwoSteps = 2,
            LatentUpscaler = "minimax_h3_latent_upscaler_3d_conv_v1_bf16.safetensors"
        };

        var payload = TelaService.BuildVideoPayload(request);
        Test.Equal("forced", (string)payload["audio"]!);
        Test.Equal("352x512", (string)payload["size"]!);
        Test.Equal(8, (int)payload["steps"]!);
        Test.Equal("voice.wav", Path.GetFileName(((string[])payload["refs"]!)[1]));
        var options = (string[])payload["options"]!;
        Test.Equal($"latent-upscaler={request.LatentUpscaler}:6+2:size=736x1024", options.Single());
        var singlePass = TelaService.BuildVideoPayload(request with { StageTwoSteps = null, LatentUpscaler = null });
        Test.Equal("736x1024", (string)singlePass["size"]!);
        Test.Equal(6, (int)singlePass["steps"]!);
        Test.Equal(0, ((string[])singlePass["options"]!).Length);
        return Task.CompletedTask;
    }

    private static async Task Lifecycle()
    {
        var handler = new Handler(request => request.RequestUri!.AbsolutePath switch
        {
            "/v1/videos" when request.Method == HttpMethod.Post => Json(HttpStatusCode.Accepted, "{\"id\":\"job-1\",\"status\":\"queued\",\"progress\":0}"),
            "/v1/videos/job-1" when request.Method == HttpMethod.Get => Json(HttpStatusCode.OK, "{\"id\":\"job-1\",\"status\":\"in_progress\",\"progress\":42.5,\"preview_available\":true}"),
            "/v1/videos/job-1/preview" => new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent([137, 80, 78, 71]) },
            "/v1/videos/job-1/content" => new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent([0, 1, 2]) { Headers = { ContentType = new MediaTypeHeaderValue("video/mp4") } } },
            "/v1/videos/job-1" when request.Method == HttpMethod.Delete => new HttpResponseMessage(HttpStatusCode.NoContent),
            _ => new HttpResponseMessage(HttpStatusCode.NotFound)
        });
        using var http = new HttpClient(handler) { BaseAddress = new Uri("http://127.0.0.1:8765/") };
        var service = new TelaService(http);
        var request = new TelaRenderRequest { Prompt = "test", Seconds = 1 };
        var submitted = await service.SubmitVideoAsync(request);
        Test.Equal("job-1", submitted.Id);
        Test.Equal(TelaJobStatus.Queued, submitted.Status);
        var state = await service.GetJobAsync(submitted.Id);
        Test.Equal(42.5, state.Progress);
        Test.True(state.PreviewAvailable);
        Test.Equal(4, (await service.DownloadPreviewAsync(submitted.Id))!.Length);
        using var output = new MemoryStream();
        await service.DownloadVideoAsync(submitted.Id, output);
        Test.Equal(3L, output.Length);
        await service.CancelJobAsync(submitted.Id);
        Test.True(handler.Paths.SequenceEqual(["/v1/videos", "/v1/videos/job-1", "/v1/videos/job-1/preview", "/v1/videos/job-1/content", "/v1/videos/job-1"]));
    }

    private static async Task MissingFields()
    {
        var missingId = new Handler(_ => Json(HttpStatusCode.Accepted, "{\"status\":\"queued\",\"progress\":0}"));
        using (var http = new HttpClient(missingId) { BaseAddress = new Uri("http://127.0.0.1:8765/") })
            await Test.ThrowsAsync<InvalidDataException>(() => new TelaService(http).SubmitVideoAsync(new() { Prompt = "test", Seconds = 1 }));

        var missingProgress = new Handler(_ => Json(HttpStatusCode.OK, "{\"id\":\"job-1\",\"status\":\"queued\"}"));
        using var second = new HttpClient(missingProgress) { BaseAddress = new Uri("http://127.0.0.1:8765/") };
        await Test.ThrowsAsync<InvalidDataException>(() => new TelaService(second).GetJobAsync("job-1"));
    }

    private static Task InvalidRequest()
    {
        var request = new TelaRenderRequest { Prompt = "test", AudioMode = "path", AudioPath = "relative.wav" };
        try
        {
            TelaRequestPolicy.Validate(request);
            throw new Exception("relative audio path accepted");
        }
        catch (ArgumentException)
        {
            return Task.CompletedTask;
        }
    }

    private static async Task RejectUnaddressableUpscaler()
    {
        var request = new TelaRenderRequest
        {
            Prompt = "test",
            Width = 512,
            Height = 512,
            StageOneSteps = 4,
            StageTwoSteps = 2,
            LatentUpscaler = Path.GetFullPath("nested/upscaler.safetensors"),
        };
        await Test.ThrowsAsync<ArgumentException>(() => Task.Run(() => TelaRequestPolicy.Validate(request)));
    }

    private static HttpResponseMessage Json(HttpStatusCode status, string value)
        => new(status) { Content = new StringContent(value, Encoding.UTF8, "application/json") };

    private sealed class Handler(Func<HttpRequestMessage, HttpResponseMessage> responder) : HttpMessageHandler
    {
        public List<string> Paths { get; } = [];

        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
        {
            if (request.Method == HttpMethod.Post) Test.True(request.Content?.Headers.ContentLength is > 0);
            Paths.Add(request.RequestUri!.AbsolutePath);
            return Task.FromResult(responder(request));
        }
    }
}
