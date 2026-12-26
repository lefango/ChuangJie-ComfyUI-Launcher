using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class MaterialOutputTests
{
    public static IEnumerable<TestCase> Cases =>
    [
        new("output images and Tela videos enumerate both media roots",Enumerate),
        new("output image paths stay within the output root",RejectTraversal)
    ];

    private static Task Enumerate()
    {
        var root=Test.Fixture("output-images");
        var service=new MaterialOutputService(root);
        var first=Path.Combine(service.RootPath,"2026","first.png");
        var second=Path.Combine(service.RootPath,"second.jpg");
        var legacy=Path.Combine(service.RootPath,"output_media","legacy.png");
        var video=Path.Combine(service.MediaRootPath,"tela_video.mp4");
        Directory.CreateDirectory(Path.GetDirectoryName(first)!);
        Directory.CreateDirectory(Path.GetDirectoryName(legacy)!);
        File.WriteAllBytes(first,[1,2,3]);
        File.WriteAllBytes(second,[4,5]);
        File.WriteAllBytes(legacy,[1]);
        File.WriteAllBytes(video,[6,7,8,9]);
        File.WriteAllText(Path.Combine(service.RootPath,"ignore.txt"),"not an image");
        File.SetLastWriteTimeUtc(first,DateTime.UtcNow.AddMinutes(-1));
        File.SetLastWriteTimeUtc(second,DateTime.UtcNow);
        var images=service.ListImages();
        Test.Equal(4,images.Count);
        var secondImage=images.Single(item=>item.RelativePath=="second.jpg");
        var nestedImage=images.Single(item=>item.RelativePath=="2026/first.png");
        var generatedVideo=images.Single(item=>item.RelativePath=="output_media/tela_video.mp4");
        Test.Equal(3L,nestedImage.Size);
        Test.Equal("image",nestedImage.Kind);
        Test.Equal("video",generatedVideo.Kind);
        Test.Equal("video/mp4",generatedVideo.MimeType);
        Test.True(nestedImage.Url.StartsWith("https://outputs.launcher.local/2026/first.png?",StringComparison.Ordinal));
        Test.Equal(second,service.ResolveImagePath("second.jpg"));
        Test.Equal(legacy,service.ResolveImagePath("output_media/legacy.png"));
        Test.Equal(video,service.ResolveMediaPath("output_media/tela_video.mp4"));
        Test.True(service.BuildMediaUrl("output_media/tela video.mp4",123).StartsWith("https://outputs.launcher.local/output_media/tela%20video.mp4?v=123",StringComparison.Ordinal));
        return Task.CompletedTask;
    }

    private static Task RejectTraversal()
    {
        var service=new MaterialOutputService(Test.Fixture("output-paths"));
        Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>service.ResolveImagePath("../outside.png"))).GetAwaiter().GetResult();
        Test.ThrowsAsync<InvalidDataException>(()=>Task.Run(()=>service.ResolveImagePath("nested/../outside.png"))).GetAwaiter().GetResult();
        return Task.CompletedTask;
    }
}
