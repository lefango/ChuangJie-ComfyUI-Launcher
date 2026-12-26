namespace ChuangJie.Launcher.Core;

public static class ModelFileMover
{
    static readonly HashSet<string> Extensions = new(StringComparer.OrdinalIgnoreCase)
        { ".safetensors", ".ckpt", ".pt", ".pt2", ".pth", ".bin", ".pkl", ".sft", ".gguf" };

    public static string Move(string installation, string scope, string[] parts, string source)
    {
        var folder = scope switch
        {
            "model" => "diffusion_models", "clip" => "text_encoders", "vae" => "vae", "lora" => "loras",
            _ => throw new InvalidDataException("未知模型类型")
        };
        if (!Path.IsPathFullyQualified(source) || !File.Exists(source) ||
            !Extensions.Contains(Path.GetExtension(source)) ||
            (File.GetAttributes(source) & FileAttributes.ReparsePoint) != 0)
            throw new InvalidDataException("只支持直接拖入本地模型文件");
        var target = Path.GetFullPath(installation);
        foreach (var segment in new[] { ModsLibrary.FolderName, folder }.Concat(parts))
        {
            if (string.IsNullOrWhiteSpace(segment) || segment.Trim() != segment ||
                segment.EndsWith('.') || segment.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0)
                throw new InvalidDataException("分类路径无效");
            target = Path.Combine(target, segment);
            if (!Directory.Exists(target) || (File.GetAttributes(target) & FileAttributes.ReparsePoint) != 0)
                throw new IOException("分类目录不存在或为链接，请刷新");
        }
        var destination = Path.Combine(target, Path.GetFileName(source));
        if (File.Exists(destination)) throw new IOException("目标已有同名文件，已保留原文件");
        File.Move(source, destination, overwrite: false);
        if (File.Exists(source)) throw new IOException("文件已复制，但原文件仍在，请检查源目录权限");
        return destination;
    }
}
