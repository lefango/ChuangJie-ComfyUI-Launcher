using System.IO.Compression;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ChuangJie.Launcher.Core;

public sealed class DiagnosticsService(IProcessRunner runner)
{
    public async Task<IReadOnlyList<DiagnosticItem>> InspectAsync(EnvironmentProfile p, CancellationToken ct = default)
    {
        var items = new List<DiagnosticItem> { new("ComfyUI 入口",File.Exists(Path.Combine(p.ComfyPath,"main.py")),p.ComfyPath), new("Python 解释器",File.Exists(p.PythonPath),p.PythonPath) };
        if (File.Exists(p.PythonPath))
        {
            var r = await runner.RunAsync(new(p.PythonPath,["-c","import sys; print(sys.version); import torch; print('PyTorch',torch.__version__); print('CUDA',torch.version.cuda); print('CUDA available',torch.cuda.is_available()); print('Devices',torch.cuda.device_count())"],p.ComfyPath), cancellationToken: ct);
            items.Add(new("Python / PyTorch / GPU",r.Success,r.StandardOutput + r.StandardError));
            var pip = await runner.RunAsync(new(p.PythonPath,["-m","pip","check"],p.ComfyPath), cancellationToken: ct); items.Add(new("依赖一致性",pip.Success,pip.StandardOutput + pip.StandardError));
        }
        try { var r = await runner.RunAsync(new(p.GitPath,["--version"]),cancellationToken:ct); items.Add(new("Git",r.Success,r.StandardOutput)); }
        catch (Exception ex) when (ex is not OperationCanceledException) { items.Add(new("Git",false,ex.Message)); }
        return items;
    }
    public async Task<string> ExportAsync(EnvironmentProfile p, string targetZip, IReadOnlyList<string> logLines, CancellationToken ct = default)
    {
        var report = await InspectAsync(p,ct); Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(targetZip))!);
        using var stream = new FileStream(targetZip,FileMode.CreateNew);
        using var zip = new ZipArchive(stream,ZipArchiveMode.Create);
        async Task Add(string name,string text) { using var writer = new StreamWriter(zip.CreateEntry(name).Open()); await writer.WriteAsync(text.AsMemory(),ct); }
        await Add("diagnostics.json",JsonSerializer.Serialize(report,new JsonSerializerOptions { WriteIndented=true }));
        var log = string.Join(Environment.NewLine,logLines);
        log = Regex.Replace(log,@"(?i)(token|password|api[_-]?key|authorization)(\s*[:=]\s*)[^\s,;]+","$1$2[已隐藏]");
        log = Regex.Replace(log,@"(https?://)[^/@\s]+:[^/@\s]+@","$1[已隐藏]@");
        await Add("console.txt",log); await Add("about.txt","创界 ComfyUI 启动器：本地诊断，不包含模型、工作流或用户图片。"); return targetZip;
    }
}
