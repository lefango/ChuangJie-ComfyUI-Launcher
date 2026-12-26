using System.IO;

namespace ChuangJie.Launcher.Core;

public sealed record TelaModelFile(string RelativePath, string FullPath);

/// <summary>Finds safe model files in the launcher's shared model library, including one category subdirectory.
/// </summary>
public static class TelaModelLibrary
{
    private static readonly HashSet<string> SupportedFolders = new(StringComparer.OrdinalIgnoreCase)
    {
        "diffusion_models", "latent_upscale_models", "text_encoders", "vae",
    };

    public static IReadOnlyList<TelaModelFile> Enumerate(string modelsRoot, string folder)
    {
        var root = Path.GetFullPath(modelsRoot);
        var category = ResolveCategory(root, folder);
        if (!Directory.Exists(category)) return [];
        EnsureNoReparsePoints(category);

        var files = new List<TelaModelFile>();
        AddFiles(category, category, files);
        foreach (var subdirectory in Directory.EnumerateDirectories(category).Order(StringComparer.OrdinalIgnoreCase))
        {
            if (IsReparsePoint(subdirectory)) continue;
            AddFiles(category, subdirectory, files);
        }
        return files.OrderBy(file => file.RelativePath, StringComparer.OrdinalIgnoreCase).ToArray();
    }

    public static string Resolve(string modelsRoot, string folder, string relativePath)
    {
        var root = Path.GetFullPath(modelsRoot);
        var category = ResolveCategory(root, folder);
        var components = relativePath.Replace('\\', '/').Split('/', StringSplitOptions.RemoveEmptyEntries);
        if (components.Length is < 1 or > 2 || components.Any(component => component is "." or ".." || component.Contains(':')))
            throw new InvalidDataException("Tela 模型相对路径无效。");
        if (Path.IsPathRooted(relativePath) || components.Any(component => component.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0))
            throw new InvalidDataException("Tela 模型相对路径无效。");

        var path = Path.GetFullPath(Path.Combine(category, Path.Combine(components)));
        if (!path.StartsWith(category + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Tela 模型路径超出分类目录。");
        EnsureNoReparsePoints(path);
        if (!path.EndsWith(".safetensors", StringComparison.OrdinalIgnoreCase) || !File.Exists(path))
            throw new FileNotFoundException($"创界模型库找不到 {relativePath}，请刷新模型列表。", relativePath);
        return path;
    }

    private static string ResolveCategory(string root, string folder)
    {
        if (!SupportedFolders.Contains(folder)) throw new InvalidDataException("Tela 模型分类无效。");
        EnsureNoReparsePoints(root);
        return Path.Combine(root, folder);
    }

    private static void AddFiles(string category, string directory, ICollection<TelaModelFile> files)
    {
        if (IsReparsePoint(directory)) return;
        foreach (var path in Directory.EnumerateFiles(directory, "*.safetensors").Order(StringComparer.OrdinalIgnoreCase))
        {
            if (IsReparsePoint(path)) continue;
            var relativePath = Path.GetRelativePath(category, path).Replace(Path.DirectorySeparatorChar, '/');
            files.Add(new(relativePath, path));
        }
    }

    private static void EnsureNoReparsePoints(string path)
    {
        for (string? current = Path.GetFullPath(path); current != null; current = Path.GetDirectoryName(current))
            if ((File.Exists(current) || Directory.Exists(current)) && IsReparsePoint(current))
                throw new InvalidDataException("Tela 模型路径不支持重解析点。");
    }

    private static bool IsReparsePoint(string path)
        => (File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0;
}
