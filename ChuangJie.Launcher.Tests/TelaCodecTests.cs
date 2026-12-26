using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class TelaCodecTests
{
    public static IEnumerable<TestCase> Cases =>
    [
        new("Tela discovers a single compatible codec in each shared category", DiscoversCategorizedCodecs),
        new("Tela keeps official root codec defaults and avoids ambiguous alternatives", RespectsDefaultCodecs),
    ];

    private static Task DiscoversCategorizedCodecs()
    {
        var root = Test.Fixture("tela-codec-categories");
        try
        {
            var text = AddModel(root, "text_encoders/Minimax-h3/qwen3vl_32b_heretic_minimax_h3_nvfp4.safetensors");
            var video = AddModel(root, "vae/Minimax-h3/minimax_h3_video_vae_mt_fp16.safetensors");
            var audio = AddModel(root, "vae/Minimax-h3/minimax_h3_audio_vae_mt_fp32.safetensors");
            AddModel(root, "text_encoders/other/qwen3vl_8b_int8_convrot.safetensors");
            AddModel(root, "vae/other/ostris_h3_image_vae_fp16.safetensors");
            Test.True(TelaCodecLibrary.GetArguments(root).SequenceEqual(new[]
            {
                "--text-encoder", text, "--video-vae-decode", video, "--audio-vae", audio,
            }));
            return Task.CompletedTask;
        }
        finally { Directory.Delete(root, true); }
    }

    private static Task RespectsDefaultCodecs()
    {
        var root = Test.Fixture("tela-codec-defaults");
        try
        {
            AddModel(root, "text_encoders/qwen3vl_32b_minimax_h3_int8_convrot.safetensors");
            AddModel(root, "text_encoders/Minimax-h3/qwen3vl_32b_heretic_minimax_h3_nvfp4.safetensors");
            AddModel(root, "vae/one/minimax_h3_video_vae_mt_fp16.safetensors");
            AddModel(root, "vae/two/minimax_h3_video_vae_mt_fp16.safetensors");
            Test.Equal(0, TelaCodecLibrary.GetArguments(root).Count);
            return Task.CompletedTask;
        }
        finally { Directory.Delete(root, true); }
    }

    private static string AddModel(string root, string relativePath)
    {
        var path = Path.GetFullPath(Path.Combine(root, relativePath));
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllText(path, "fixture");
        return path;
    }
}
