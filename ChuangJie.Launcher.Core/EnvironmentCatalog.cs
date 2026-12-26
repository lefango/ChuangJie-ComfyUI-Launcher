namespace ChuangJie.Launcher.Core;

public sealed record EnvironmentPaths(string ComfyUi,string Python,string Git,string VirtualEnvironment)
{
    public string PythonExecutable=>Path.Combine(Python,"python.exe");
}

public sealed record EnvironmentCatalogEntry(
    string ComfyUiVersion,string PythonVersion,string TorchVersion,string TorchVisionVersion,
    string TorchAudioVersion,string CudaVersion,string GitVersion)
{
    public EnvironmentPaths Paths(string root)
    {
        root=Path.GetFullPath(root);
        return new(
            Path.Combine(root,$"comfyui-{ComfyUiVersion}"),
            Path.Combine(root,"tools",$"python-{PythonVersion}"),
            Path.Combine(root,"tools",$"git-{GitVersion}"),
            Path.Combine(root,"tools","envs",$"comfyui-{ComfyUiVersion}-py{PythonVersion}-cu{CudaVersion.Replace(".","")}") );
    }
}

public static class EnvironmentCatalog
{
    public static EnvironmentCatalogEntry FirstInstall {get;}=new(
        "0.46.0","3.13.11","2.14.0+cu130","0.29.0+cu130","2.11.0+cu130","13.0","2.39.2.windows.1");
}
