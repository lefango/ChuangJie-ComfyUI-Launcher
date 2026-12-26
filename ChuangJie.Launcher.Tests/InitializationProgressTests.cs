using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class InitializationProgressTests
{
    public static IEnumerable<TestCase> Cases=>[
        new("initialization progress/Sage runs after verification before health without completing initialization",SageStage),
        new("initialization progress/download maps into total stage range",DownloadTotal),
        new("initialization progress/file changes and late callbacks never regress",NoRegression),
        new("initialization progress/speed uses transferred bytes across files",Speed),
        new("initialization progress/idle and install clear stale speed",Idle),
        new("initialization progress/unknown total stays finite below stage end",UnknownTotal),
        new("initialization progress/cache and success finish only after health check",Complete),
        new("initialization progress/insufficient observations have no ETA",Eta),
        new("initialization progress/captions never contain download filenames",Captions)
        ,new("initialization progress/cached stage alone cannot predict remaining time",NoTransferEta)
        ,new("initialization progress/disposal stops further notifications",Disposed)
        ,new("initialization progress/discovered file total does not double count bytes",DiscoveredTotal)
        ,new("initialization progress/retrying same wheel does not count work twice",Retry)
        ,new("initialization progress/resumed transfer excludes prior idle time",Resumed)
    ];

    private static Task DownloadTotal()
    {
        var output=new List<DependencyInstallProgress>();using var tracker=new InitializationProgressTracker(output.Add,new ManualTime());
        tracker.Begin(InitializationStage.Torch);tracker.Download(InitializationStage.Torch,new(1L<<30,2L<<30));tracker.Refresh();
        Test.True(output[^1].Percent is >20 and <80,"single-file ratio must map into total progress, not reset to 50%");
        return Task.CompletedTask;
    }
    private static Task NoRegression()
    {
        var output=new List<DependencyInstallProgress>();var time=new ManualTime();using var tracker=new InitializationProgressTracker(output.Add,time);
        tracker.Begin(InitializationStage.Torch);tracker.Download(InitializationStage.Torch,new(0,100));time.Advance(1);
        tracker.Download(InitializationStage.Torch,new(100,100));tracker.Download(InitializationStage.Torch,new(0,100));time.Advance(1);
        tracker.Download(InitializationStage.Torch,new(50,100));tracker.CompleteStage(InitializationStage.Torch);
        tracker.Begin(InitializationStage.Requirements);tracker.Download(InitializationStage.Torch,new(1,100));tracker.Refresh();
        Test.True(output[^1].Percent>=80);Test.True(output.Zip(output.Skip(1)).All(x=>x.First.Percent<=x.Second.Percent));
        return Task.CompletedTask;
    }
    private static Task Speed()
    {
        var output=new List<DependencyInstallProgress>();var time=new ManualTime();using var tracker=new InitializationProgressTracker(output.Add,time);
        tracker.Begin(InitializationStage.Torch);tracker.Download(InitializationStage.Torch,new(0,1000));time.Advance(1);
        tracker.Download(InitializationStage.Torch,new(1000,1000));tracker.Download(InitializationStage.Torch,new(0,1000));time.Advance(1);
        tracker.Download(InitializationStage.Torch,new(1000,1000));tracker.Refresh();
        Test.True(output[^1].BytesPerSecond is >900 and <1100,"file restart must not count old bytes twice or reset elapsed time");
        return Task.CompletedTask;
    }
    private static Task Idle()
    {
        var output=new List<DependencyInstallProgress>();var time=new ManualTime();using var tracker=new InitializationProgressTracker(output.Add,time);
        tracker.Begin(InitializationStage.Requirements);tracker.Download(InitializationStage.Requirements,new(0,1000));time.Advance(1);
        tracker.Download(InitializationStage.Requirements,new(100,1000));time.Advance(5);tracker.Refresh();
        Test.True(output[^1].BytesPerSecond is null);tracker.Installing(InitializationStage.Requirements);
        Test.True(output[^1].BytesPerSecond is null);Test.True(output[^1].Percent is <96);
        return Task.CompletedTask;
    }
    private static Task UnknownTotal()
    {
        var output=new List<DependencyInstallProgress>();var time=new ManualTime();using var tracker=new InitializationProgressTracker(output.Add,time);
        tracker.Begin(InitializationStage.PythonDownload);time.Advance(1);tracker.Download(InitializationStage.PythonDownload,new(100000,null));tracker.Refresh();
        Test.True(output[^1].Percent is >0 and <4);Test.True(double.IsFinite(output[^1].Percent!.Value));
        return Task.CompletedTask;
    }
    private static Task Complete()
    {
        var output=new List<DependencyInstallProgress>();using var tracker=new InitializationProgressTracker(output.Add,new ManualTime());
        foreach(var stage in Enum.GetValues<InitializationStage>())
        {
            tracker.Begin(stage);Test.True(output[^1].Percent<100);
            tracker.CompleteStage(stage);
            if(stage!=InitializationStage.Health)Test.True(output[^1].Percent<100);
        }
        Test.Equal(100d,output[^1].Percent);Test.Equal(0d,output[^1].RemainingSeconds);
        return Task.CompletedTask;
    }
    private static Task Eta()
    {
        var output=new List<DependencyInstallProgress>();var time=new ManualTime();using var tracker=new InitializationProgressTracker(output.Add,time);
        tracker.Begin(InitializationStage.PythonDownload);Test.True(output[^1].RemainingSeconds is null);
        time.Advance(10);tracker.Download(InitializationStage.PythonDownload,new(500,1000));tracker.Refresh();
        Test.True(output[^1].RemainingSeconds is >0);Test.True(double.IsFinite(output[^1].RemainingSeconds!.Value));
        return Task.CompletedTask;
    }
    private static Task Captions()
    {
        var output=new List<DependencyInstallProgress>();using var tracker=new InitializationProgressTracker(output.Add,new ManualTime());
        foreach(var stage in Enum.GetValues<InitializationStage>())tracker.Begin(stage);
        Test.True(output.All(x=>x.Dependency=="ComfyUI 首次初始化"&&x.Message==""&&x.Detail.Length<30));
        Test.True(output.Select(x=>x.Detail).Distinct().Count()>5);
        return Task.CompletedTask;
    }
    private static Task NoTransferEta()
    {
        var output=new List<DependencyInstallProgress>();var time=new ManualTime();using var tracker=new InitializationProgressTracker(output.Add,time);
        tracker.Begin(InitializationStage.Torch);time.Advance(10);tracker.Refresh();
        Test.True(output[^1].RemainingSeconds is null);Test.True(output[^1].BytesPerSecond is null);
        return Task.CompletedTask;
    }
    private static Task Disposed()
    {
        var output=new List<DependencyInstallProgress>();var tracker=new InitializationProgressTracker(output.Add,new ManualTime());
        tracker.Begin(InitializationStage.Torch);tracker.Dispose();var count=output.Count;
        tracker.Download(InitializationStage.Torch,new(1000,2000));tracker.Begin(InitializationStage.Requirements);tracker.Refresh();
        Test.Equal(count,output.Count);return Task.CompletedTask;
    }
    private static Task DiscoveredTotal()
    {
        var output=new List<DependencyInstallProgress>();var time=new ManualTime();using var tracker=new InitializationProgressTracker(output.Add,time);
        tracker.Begin(InitializationStage.Torch);tracker.Download(InitializationStage.Torch,new(0,null));time.Advance(1);
        tracker.Download(InitializationStage.Torch,new(1000,null));time.Advance(1);
        tracker.Download(InitializationStage.Torch,new(2000,10000));tracker.Refresh();
        Test.Equal(1000d,output[^1].BytesPerSecond);return Task.CompletedTask;
    }
    private static Task Retry()
    {
        var output=new List<DependencyInstallProgress>();var time=new ManualTime();using var tracker=new InitializationProgressTracker(output.Add,time);
        tracker.Begin(InitializationStage.Torch);tracker.Download(InitializationStage.Torch,new(0,1L<<30){ResourceId="torch.whl"});time.Advance(1);
        tracker.Download(InitializationStage.Torch,new(700L<<20,1L<<30){ResourceId="torch.whl"});tracker.Refresh();var before=output[^1].Percent;
        tracker.Download(InitializationStage.Torch,new(0,1L<<30){ResourceId="torch.whl"});time.Advance(1);
        tracker.Download(InitializationStage.Torch,new(700L<<20,1L<<30){ResourceId="torch.whl"});tracker.Refresh();
        Test.Equal(before,output[^1].Percent);return Task.CompletedTask;
    }
    private static Task Resumed()
    {
        var output=new List<DependencyInstallProgress>();var time=new ManualTime();using var tracker=new InitializationProgressTracker(output.Add,time);
        tracker.Begin(InitializationStage.Torch);tracker.Download(InitializationStage.Torch,new(0,1000));time.Advance(1);
        tracker.Download(InitializationStage.Torch,new(1000,1000));time.Advance(60);
        tracker.Download(InitializationStage.Torch,new(0,10L<<20));time.Advance(1);
        tracker.Download(InitializationStage.Torch,new(10L<<20,10L<<20));tracker.Refresh();
        Test.True(output[^1].BytesPerSecond is >10000000,"speed after a pause must use the resumed transfer window");
        Test.True(output[^1].RemainingSeconds is null,"one-second resumed sample is insufficient for ETA");return Task.CompletedTask;
    }
    private static Task SageStage()
    {
        Test.True(Enum.TryParse<InitializationStage>("Sage",out var sage),"Sage preparation stage must exist");
        Test.True(sage>InitializationStage.Verify&&sage<InitializationStage.Health);
        var output=new List<DependencyInstallProgress>();using var tracker=new InitializationProgressTracker(output.Add,new ManualTime());
        tracker.Begin(InitializationStage.Verify);tracker.CompleteStage(InitializationStage.Verify);
        var verified=output[^1].Percent;tracker.Begin(sage);
        Test.True(output[^1].Detail.Contains("Sage"));
        tracker.Download(sage,new(100,100));tracker.CompleteStage(sage);
        Test.True(output[^1].Percent>verified&&output[^1].Percent<100);
        var completed=output[^1].Percent;tracker.Download(sage,new(200,200));Test.Equal(completed,output[^1].Percent);
        tracker.Begin(InitializationStage.Health);tracker.CompleteStage(InitializationStage.Health);
        Test.Equal(100d,output[^1].Percent);return Task.CompletedTask;
    }
    private sealed class ManualTime:TimeProvider
    {
        private DateTimeOffset now=new(2026,12,6,0,0,0,TimeSpan.Zero);
        public override DateTimeOffset GetUtcNow()=>now;
        public void Advance(double seconds)=>now+=TimeSpan.FromSeconds(seconds);
        public override ITimer CreateTimer(TimerCallback callback,object? state,TimeSpan dueTime,TimeSpan period)=>new NoTimer();
        private sealed class NoTimer:ITimer
        {public bool Change(TimeSpan dueTime,TimeSpan period)=>true;public void Dispose(){}public ValueTask DisposeAsync()=>ValueTask.CompletedTask;}
    }
}
