namespace ChuangJie.Launcher.Core;

/// <summary>Shares byte 0 with Python's msvcrt/lockf environment rendezvous.</summary>
public sealed class LoraEnvironmentLease : IDisposable
{
    readonly FileStream stream;
    private LoraEnvironmentLease(FileStream stream)=>this.stream=stream;
    public static async Task<LoraEnvironmentLease> AcquireAsync(string comfyPath,CancellationToken ct=default)
    {
        if(OperatingSystem.IsMacOS())throw new PlatformNotSupportedException("当前启动器的 LoRA 环境锁不支持此平台。");
        var file=Path.Combine(Path.GetFullPath(comfyPath),".chuangjie-lora-environment.lock");
        var stream=new FileStream(file,FileMode.OpenOrCreate,FileAccess.ReadWrite,FileShare.ReadWrite);
        try
        {
            if(stream.Length==0){stream.WriteByte(0);stream.Flush(true);}
            var started=System.Diagnostics.Stopwatch.StartNew();
            while(true)
            {
                ct.ThrowIfCancellationRequested();
                try{stream.Lock(0,1);return new(stream);}
                catch(IOException)when(started.Elapsed<TimeSpan.FromSeconds(20)){await Task.Delay(50,ct);}
                catch(IOException ex){throw new IOException("LoRA 资料事务尚未结束，未启动 ComfyUI；请等待保存或恢复完成后重试。",ex);}
            }
        }
        catch{stream.Dispose();throw;}
    }
    public void Dispose()
    {
        try{if(!OperatingSystem.IsMacOS())stream.Unlock(0,1);}
        finally{stream.Dispose();}
    }
}
