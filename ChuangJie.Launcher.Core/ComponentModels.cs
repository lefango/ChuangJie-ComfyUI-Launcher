namespace ChuangJie.Launcher.Core;

public sealed record ComponentOption(string Id,string Version,string Detail,string Source)
{
    public string? DownloadUrl {get;init;}
    public string? Sha256 {get;init;}
    public string? Sha512 {get;init;}
    public string[] Packages {get;init;}=[];
    public string? IndexUrl {get;init;}
    public string? PythonTag {get;init;}
    public string? Cuda {get;init;}
}
public sealed record ComponentDetection
{
    public string PythonPath {get;init;}="";
    public string PythonVersion {get;init;}="";
    public string BasePythonPath {get;init;}="";
    public string PythonTag {get;init;}="";
    public string Platform {get;init;}="";
    public bool IsVenv {get;init;}
    public string GitPath {get;init;}="";
    public string GitVersion {get;init;}="";
    public string TorchVersion {get;init;}="";
    public string TorchVisionVersion {get;init;}="";
    public string TorchAudioVersion {get;init;}="";
    public string CudaRuntime {get;init;}="";
    public string DriverVersion {get;init;}="";
    public string DriverCuda {get;init;}="";
    public string[] GpuComputeCapabilities {get;init;}=[];
    public string[] GpuNames {get;init;}=[];
    public string ToolkitVersion {get;init;}="";
    public bool CudaAvailable {get;init;}
    public IReadOnlyList<PythonPackage> Packages {get;init;}=[];
    public string[] Warnings {get;init;}=[];
}
public sealed record ComponentPageState(string Component,string Key)
{
    public ComponentDetection? Detection {get;set;}
    public IReadOnlyList<ComponentOption> Options {get;set;}=[];
    public bool HasCatalog {get;set;}
    public bool Loading {get;set;}
    public string? Error {get;set;}
    public DateTimeOffset? DetectedAt {get;set;}
    public DateTimeOffset? CatalogAt {get;set;}
    public string? CatalogCompatibility {get;set;}
}
