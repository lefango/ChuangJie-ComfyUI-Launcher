namespace ChuangJie.Launcher.Core;

internal enum InitializationStage { PythonDownload,PythonInstall,GitDownload,GitInstall,Checkout,VirtualEnvironment,Torch,Requirements,Verify,Sage,Health }

internal sealed class InitializationProgressTracker:IDisposable
{
    // pip discovers transitive dependencies during installation. These phase/byte budgets
    // estimate total work; an individual file completing must never finish the whole job.
    private static readonly Phase[] Phases=[
        new("准备 Python",0,4,32L<<20,true),new("安装 Python",4,9),
        new("准备 Git",9,11,16L<<20,true),new("配置 Git",11,13),
        new("准备 ComfyUI 内核",13,17),new("创建独立运行环境",17,20),
        new("下载并安装 PyTorch",20,80,2200L<<20),new("下载并安装 ComfyUI 依赖",80,96,512L<<20),
        new("验证依赖与版本",96,97),new("准备 SageAttention 依赖",97,99,256L<<20),new("执行环境健康检查",99,100)
    ];
    private sealed record Phase(string Detail,double Start,double End,long EstimatedBytes=0,bool SingleFile=false);
    private readonly object gate=new();
    private readonly Action<DependencyInstallProgress>? report;
    private readonly TimeProvider clock;
    private readonly ITimer? timer;
    private readonly Queue<(DateTimeOffset At,long Bytes)> samples=[];
    private readonly Dictionary<string,long> resourceProgress=new(StringComparer.Ordinal);
    private DateTimeOffset stageStarted,lastByteAt,lastEmit,lastAdvance;
    private int current=-1;
    private double percent,etaBaseline;
    private long received,downloaded,workBytes;
    private long? fileTotal;
    private string resource="";
    private int anonymousResource;
    private bool downloading,finished,disposed,waitingForBytes;

    public InitializationProgressTracker(Action<DependencyInstallProgress>? report,TimeProvider? timeProvider=null)
    {
        this.report=report;clock=timeProvider??TimeProvider.System;lastAdvance=clock.GetUtcNow();
        if(report!=null)timer=clock.CreateTimer(_=>Refresh(),null,TimeSpan.FromSeconds(1),TimeSpan.FromSeconds(1));
    }

    public void Begin(InitializationStage stage)
    {
        lock(gate)
        {
            if(disposed||(int)stage<=current)return;
            current=(int)stage;received=downloaded=workBytes=0;fileTotal=null;downloading=finished=false;
            waitingForBytes=false;
            resourceProgress.Clear();resource="anonymous:0";anonymousResource=0;
            stageStarted=clock.GetUtcNow();samples.Clear();samples.Enqueue((stageStarted,0));
            Advance(Phases[current].Start);etaBaseline=percent;Emit(true);
        }
    }

    public void Download(InitializationStage stage,DownloadProgress item)
    {
        lock(gate)
        {
            if(disposed||finished||(int)stage!=current||item.Received<0)return;
            var now=clock.GetUtcNow();
            if((downloaded==0&&item.Received==0)||(downloaded>0&&!waitingForBytes&&now-lastByteAt>TimeSpan.FromSeconds(3)))
            {stageStarted=now;etaBaseline=percent;samples.Clear();samples.Enqueue((now,downloaded));waitingForBytes=true;}
            var reset=item.Received<received||(fileTotal is >0&&received>=fileTotal&&item.Total!=fileTotal);
            var nextResource=item.ResourceId??resource;
            if(item.ResourceId==null&&reset&&fileTotal is >0&&received>=fileTotal)
                nextResource="anonymous:"+(++anonymousResource);
            if(reset||nextResource!=resource)received=0;
            resource=nextResource;
            var delta=Math.Max(0,item.Received-received);
            downloaded+=delta;received=item.Received;fileTotal=item.Total;downloading=true;
            var previous=resourceProgress.GetValueOrDefault(resource);
            if(item.Received>previous){workBytes+=item.Received-previous;resourceProgress[resource]=item.Received;}
            if(delta>0){lastByteAt=now;waitingForBytes=false;}
            samples.Enqueue((now,downloaded));
            while(samples.Count>2&&now-samples.ElementAt(1).At>TimeSpan.FromSeconds(5))samples.Dequeue();
            var phase=Phases[current];
            var fraction=phase.SingleFile&&item.Total is >0?(double)item.Received/item.Total.Value:
                phase.EstimatedBytes>0?(double)workBytes/phase.EstimatedBytes:0;
            Advance(phase.Start+(phase.End-phase.Start)*Math.Clamp(fraction,0,.9));Emit(false);
        }
    }

    public void Installing(InitializationStage stage)
    {
        lock(gate)
        {
            if(disposed||finished||(int)stage!=current)return;
            downloading=false;samples.Clear();
            var phase=Phases[current];Advance(phase.Start+(phase.End-phase.Start)*.95);Emit(true);
        }
    }

    public void CompleteStage(InitializationStage stage)
    {
        lock(gate)
        {
            if(disposed||(int)stage!=current)return;
            finished=true;downloading=false;samples.Clear();Advance(Phases[current].End);Emit(true);
        }
    }

    public void Refresh(){lock(gate){if(!disposed&&current>=0)Emit(true);}}

    private void Advance(double next)
    {
        if(next>percent){percent=next;lastAdvance=clock.GetUtcNow();}
    }

    private void Emit(bool force)
    {
        var now=clock.GetUtcNow();
        if(!force&&now-lastEmit<TimeSpan.FromMilliseconds(250))return;
        double? speed=null;
        if(downloading&&samples.Count>1&&now-lastByteAt<=TimeSpan.FromSeconds(3))
        {
            var first=samples.Peek();var seconds=(now-first.At).TotalSeconds;
            if(seconds>=.5)speed=Math.Max(0,(downloaded-first.Bytes)/seconds);
        }
        var elapsed=(now-stageStarted).TotalSeconds;
        var measuredAdvance=percent-etaBaseline;
        double? remaining=percent>=100?0:downloading&&speed is >0&&measuredAdvance>0&&elapsed>=3
            &&now-lastAdvance<TimeSpan.FromSeconds(15)?elapsed*(100-percent)/measuredAdvance:null;
        lastEmit=now;
        report?.Invoke(new("ComfyUI 首次初始化",percent>=100?"初始化完成":Phases[current].Detail,"",percent,speed,remaining));
    }

    public void Dispose()
    {
        lock(gate){disposed=true;}
        timer?.Dispose();
    }
}
