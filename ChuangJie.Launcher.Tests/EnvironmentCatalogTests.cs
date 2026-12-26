using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class EnvironmentCatalogTests
{
    public static IEnumerable<TestCase> Cases => [new("environment catalog pins first install versions and English paths", PinnedBaseline)];
    private static Task PinnedBaseline()
    {
        var item=EnvironmentCatalog.FirstInstall;
        Test.Equal("0.46.0",item.ComfyUiVersion);
        Test.Equal("3.13.11",item.PythonVersion);
        Test.Equal("2.14.0+cu130",item.TorchVersion);
        Test.Equal("0.29.0+cu130",item.TorchVisionVersion);
        Test.Equal("2.11.0+cu130",item.TorchAudioVersion);
        Test.Equal("13.0",item.CudaVersion);
        Test.Equal("2.39.2.windows.1",item.GitVersion);
        var root=Test.Fixture("catalog-root");var paths=item.Paths(root);
        Test.Equal(Path.Combine(root,"comfyui-0.46.0"),paths.ComfyUi);
        Test.Equal(Path.Combine(root,"tools","python-3.13.11"),paths.Python);
        Test.Equal(Path.Combine(paths.Python,"python.exe"),paths.PythonExecutable);
        Test.Equal(Path.Combine(root,"tools","git-2.39.2.windows.1"),paths.Git);
        Test.Equal(Path.Combine(root,"tools","envs","comfyui-0.46.0-py3.13.11-cu130"),paths.VirtualEnvironment);
        return Task.CompletedTask;
    }
}
