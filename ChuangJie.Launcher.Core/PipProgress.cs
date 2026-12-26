using System.Diagnostics;
using System.Globalization;

namespace ChuangJie.Launcher.Core;

public static class PipProgressFormatter
{
    public static double? TryGetPercent(string line)
    {
        if(!TryParse(line,out var received,out var total)||total<=0)return null;
        return Math.Clamp(100d*received/total,0,100);
    }

    public static string? TryFormat(string line)
    {
        if(!TryParse(line,out var received,out var total))return null;
        if(total>0&&received>=total)return $"下载进度：完成 {FormatBytes(total)}";
        return total>0
            ?$"下载进度：{FormatBytes(received)} / {FormatBytes(total)}（{Math.Clamp(100d*received/total,0,100):0}%）"
            :$"下载进度：已下载 {FormatBytes(received)}（总大小未知）";
    }

    internal static bool TryParse(string line,out long received,out long total)
    {
        received=total=0;
        const string prefix="Progress ";
        if(!line.StartsWith(prefix,StringComparison.Ordinal))return false;
        var parts=line.AsSpan(prefix.Length).ToString().Split(" of ",StringSplitOptions.None);
        return parts.Length==2
            &&long.TryParse(parts[0],NumberStyles.None,CultureInfo.InvariantCulture,out received)
            &&long.TryParse(parts[1],NumberStyles.None,CultureInfo.InvariantCulture,out total)
            &&received>=0&&total>=0;
    }

    internal static string FormatBytes(long value)
    {
        var amount=(double)value;var units=new[]{"B","KiB","MiB","GiB","TiB"};var unit=0;
        while(amount>=1024&&unit<units.Length-1){amount/=1024;unit++;}
        return unit==0?$"{value} B":$"{amount:0.0} {units[unit]}";
    }
}

internal sealed class PipProgressReporter(Action<string>? log,Action<DownloadProgress>? downloadProgress=null)
{
    private long lastReceived=-1,lastTotal=-1;
    private double lastPercent=-5;
    private long lastTick;
    private string? resourceId;

    public bool TryReport(string line)
    {
        if(!PipProgressFormatter.TryParse(line,out var received,out var total))
        {
            if(line.StartsWith("Downloading ",StringComparison.Ordinal))
            {
                var target=line["Downloading ".Length..].Split(' ',2)[0];
                resourceId=Uri.TryCreate(target,UriKind.Absolute,out var uri)?Path.GetFileName(uri.AbsolutePath):target;
            }
            return false;
        }
        downloadProgress?.Invoke(new(received,total>0?total:null){ResourceId=resourceId});
        var now=Stopwatch.GetTimestamp();
        var percent=total>0?Math.Clamp(100d*received/total,0,100):double.NaN;
        if(total!=lastTotal||received<lastReceived){lastPercent=-5;lastTick=0;}
        var complete=total>0&&received>=total;
        var due=lastTick==0||complete||(!double.IsNaN(percent)&&percent-lastPercent>=5)
            ||Stopwatch.GetElapsedTime(lastTick,now)>=TimeSpan.FromSeconds(2);
        lastReceived=received;lastTotal=total;
        if(received==0&&!complete)return true;
        if(!due)return true;
        log?.Invoke(PipProgressFormatter.TryFormat(line)!);
        lastPercent=percent;lastTick=now;
        return true;
    }
}
