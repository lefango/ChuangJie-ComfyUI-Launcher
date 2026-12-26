using System.ComponentModel;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Diagnostics;
using System.IO;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private const string HomeDashboardLayoutCheck = """
        (()=>{const start=document.querySelector('#homeStart'), scene=document.querySelector('.launch-scene'),
            panels=document.querySelector('.home-panels'),device=document.querySelector('.home-device-panel'),environment=document.querySelector('.home-environment');
            if(!start||!scene||!panels||!device||!environment)return false;
            const button=start.getBoundingClientRect(),hero=scene.getBoundingClientRect(),gpu=device.getBoundingClientRect(),runtime=environment.getBoundingClientRect();
            return start.closest('.launch-scene')===scene&&device.parentElement===panels&&environment.parentElement===panels
                &&button.left>=hero.left&&button.right<=hero.right+1&&button.top>=hero.top&&button.bottom<=hero.bottom+1
                &&hero.width>700&&gpu.width>260&&runtime.width>260&&hero.bottom<=gpu.top+1&&gpu.right<=runtime.left+1
                &&document.querySelectorAll('#page-home [data-command="launcher.start"]').length===1;})()
        """;

    private sealed record MemoryUsage(double UsedMiB, double TotalMiB);
    private sealed record GpuUsage(string Name, double? Utilization, double? UsedMiB, double? TotalMiB, double? Temperature);
    private sealed record DeviceStatus(MemoryUsage? Memory, GpuUsage? Gpu);

    private DeviceStatus? deviceStatus;
    private long deviceStatusSampledAt;
    private bool readingDeviceStatus;

    private async Task PostDeviceStatusAsync()
    {
        if (readingDeviceStatus) return;
        if (deviceStatus is null || Stopwatch.GetElapsedTime(deviceStatusSampledAt) >= TimeSpan.FromSeconds(3))
        {
            readingDeviceStatus = true;
            try
            {
                deviceStatus = await Task.Run(async () => new DeviceStatus(ReadMemoryUsage(), await ReadGpuUsageAsync()));
                deviceStatusSampledAt = Stopwatch.GetTimestamp();
            }
            finally { readingDeviceStatus = false; }
        }
        PostUi(new { type = "deviceStatus", status = deviceStatus });
    }

    private async Task<GpuUsage?> ReadGpuUsageAsync()
    {
        var systemTool = Path.Combine(Environment.SystemDirectory, "nvidia-smi.exe");
        var legacyTool = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
            "NVIDIA Corporation", "NVSMI", "nvidia-smi.exe");
        var executable = File.Exists(systemTool) ? systemTool : File.Exists(legacyTool) ? legacyTool : "nvidia-smi.exe";
        using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(2));
        try
        {
            var result = await runner.RunAsync(new(executable,
                ["--query-gpu=name,utilization.gpu,memory.used,memory.total,temperature.gpu", "--format=csv,noheader,nounits"]),
                cancellationToken: timeout.Token);
            if (result.ExitCode != 0) return null;
            var firstGpu = result.StandardOutput.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries).FirstOrDefault();
            var fields = firstGpu?.Split(',', StringSplitOptions.TrimEntries);
            if (fields is not { Length: 5 }) return null;
            return new(fields[0], ReadMetric(fields[1]), ReadMetric(fields[2]), ReadMetric(fields[3]), ReadMetric(fields[4]));
        }
        catch (Exception error) when (error is Win32Exception or OperationCanceledException or IOException or InvalidOperationException)
        {
            return null;
        }
    }

    private static double? ReadMetric(string value) =>
        double.TryParse(value, NumberStyles.Float, CultureInfo.InvariantCulture, out var metric) && double.IsFinite(metric)
            ? metric : null;

    private static MemoryUsage? ReadMemoryUsage()
    {
        var status = new MemoryStatus { Length = (uint)Marshal.SizeOf<MemoryStatus>() };
        if (!GlobalMemoryStatusEx(ref status)) return null;
        return new((status.TotalPhysical - status.AvailablePhysical) / 1048576d, status.TotalPhysical / 1048576d);
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct MemoryStatus
    {
        public uint Length, Load;
        public ulong TotalPhysical, AvailablePhysical, TotalPageFile, AvailablePageFile,
            TotalVirtual, AvailableVirtual, AvailableExtendedVirtual;
    }

    [DllImport("kernel32.dll", ExactSpelling = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GlobalMemoryStatusEx(ref MemoryStatus status);
}
