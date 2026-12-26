namespace ChuangJie.Launcher.Core;

public static class TelaCodecLibrary
{
    private static readonly string[] DefaultTextEncoders =
    [
        "qwen3vl_32b_minimax_h3_nvfp4_awq.safetensors",
        "qwen3vl_32b_minimax_h3_nvfp4.safetensors",
        "qwen3vl_32b_minimax_h3_int4.safetensors",
        "qwen3vl_32b_minimax_h3_int8_convrot.safetensors",
        "qwen3vl_32b_minimax_h3_bf16.safetensors",
    ];
    private const string DefaultVideoDecoder = "minimax_h3_video_vae_int8_convrot.safetensors";
    private const string DefaultAudioCodec = "minimax_h3_audio_vae_fp32.safetensors";

    public static IReadOnlyList<string> GetArguments(string modelsRoot)
    {
        var arguments = new List<string>();
        var encoders = TelaModelLibrary.Enumerate(modelsRoot, "text_encoders");
        var vaes = TelaModelLibrary.Enumerate(modelsRoot, "vae");

        if (FindFallback(encoders, DefaultTextEncoders, name =>
            name.StartsWith("qwen3vl_32b_", StringComparison.OrdinalIgnoreCase) &&
            name.Contains("h3", StringComparison.OrdinalIgnoreCase)) is { } text)
            arguments.AddRange(["--text-encoder", text.FullPath]);

        if (FindFallback(vaes, [DefaultVideoDecoder], name =>
            name.StartsWith("minimax_h3_video_vae_", StringComparison.OrdinalIgnoreCase)) is { } video)
            arguments.AddRange(["--video-vae-decode", video.FullPath]);

        if (FindFallback(vaes, [DefaultAudioCodec], name =>
            name.StartsWith("minimax_h3_audio_vae_", StringComparison.OrdinalIgnoreCase)) is { } audio)
            arguments.AddRange(["--audio-vae", audio.FullPath]);

        return arguments;
    }

    private static TelaModelFile? FindFallback(IReadOnlyList<TelaModelFile> files, string[] defaultNames, Func<string, bool> matches)
    {
        // Let Tela choose precision when its standard filenames are available at the category root.
        if (files.Any(file => defaultNames.Contains(file.RelativePath, StringComparer.OrdinalIgnoreCase))) return null;

        var candidates = files.Where(file => matches(Path.GetFileName(file.FullPath))).Take(2).ToArray();
        return candidates.Length == 1 ? candidates[0] : null;
    }
}
