using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class TelaModelLibraryTests
{
    public static IEnumerable<TestCase> Cases =>
    [
        new("Tela model library enumerates direct and one-level category files", EnumerateNestedModels),
        new("Tela model library rejects traversal and deeper paths", RejectUnsafePaths),
    ];

    private static Task EnumerateNestedModels()
    {
        var root = Test.Fixture("tela-model-library");
        var category = Path.Combine(root, "diffusion_models");
        var nested = Path.Combine(category, "Minimax-h3");
        Directory.CreateDirectory(nested);
        File.WriteAllBytes(Path.Combine(category, "nested.safetensors"), [1]);
        File.WriteAllBytes(Path.Combine(nested, "nested.safetensors"), [2]);
        File.WriteAllBytes(Path.Combine(nested, "ignored.bin"), [3]);

        var files = TelaModelLibrary.Enumerate(root, "diffusion_models");
        Test.Equal(2, files.Count);
        Test.True(files.Any(file => file.RelativePath == "nested.safetensors"));
        Test.True(files.Any(file => file.RelativePath == "Minimax-h3/nested.safetensors"));
        Test.Equal(Path.GetFullPath(Path.Combine(nested, "nested.safetensors")),
            TelaModelLibrary.Resolve(root, "diffusion_models", "Minimax-h3/nested.safetensors"));
        return Task.CompletedTask;
    }

    private static async Task RejectUnsafePaths()
    {
        var root = Test.Fixture("tela-model-library-unsafe");
        var category = Path.Combine(root, "diffusion_models");
        Directory.CreateDirectory(category);
        await Test.ThrowsAsync<InvalidDataException>(() => Task.Run(() => TelaModelLibrary.Resolve(root, "diffusion_models", "../outside.safetensors")));
        await Test.ThrowsAsync<InvalidDataException>(() => Task.Run(() => TelaModelLibrary.Resolve(root, "diffusion_models", "one/two/model.safetensors")));
        await Test.ThrowsAsync<InvalidDataException>(() => Task.Run(() => TelaModelLibrary.Resolve(root, "unknown", "model.safetensors")));
    }
}
