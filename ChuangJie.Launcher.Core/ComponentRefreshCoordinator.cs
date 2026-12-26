namespace ChuangJie.Launcher.Core;

/// <summary>Separates last observed installation state from a successful online catalog.</summary>
public sealed class ComponentRefreshCoordinator(ComponentCache cache,
    Func<EnvironmentProfile,CancellationToken,Task<ComponentDetection>> detect,
    Func<string,ComponentDetection,CancellationToken,Task<IReadOnlyList<ComponentOption>>> options):IDisposable
{
    public static readonly string[] Components=["python","torch","packages","git"];
    private readonly object gate=new();
    private Dictionary<string,ComponentPageState> pages=[];
    private readonly Dictionary<string,long> requests=[];
    private CancellationTokenSource lifetime=new();
    private EnvironmentProfile? profile;
    private string? identity;
    private long generation,sequence;
    public event Action? Changed;
    public IReadOnlyDictionary<string,ComponentPageState> Pages {get {lock(gate)return pages.ToDictionary(x=>x.Key,x=>x.Value with{});}}
    public bool Activate(EnvironmentProfile? selected,NetworkSettings network)
    {
        var key=selected==null?null:ComponentCache.Identity(selected,network);
        lock(gate)
        {
            if(key==identity)return false;
            CancelCore();identity=key;profile=selected==null?null:selected with{};
            pages=selected==null?[]:Components.ToDictionary(c=>c,c=>cache.Load(c,key!)??new ComponentPageState(c,key!));
        }
        Changed?.Invoke();return true;
    }
    public void Invalidate(){lock(gate)CancelCore();}
    private void CancelCore(){lifetime.Cancel();lifetime.Dispose();lifetime=new();generation++;requests.Clear();foreach(var page in pages.Values)page.Loading=false;}
    public async Task RefreshAsync(string? component=null,CancellationToken ct=default)
    {
        EnvironmentProfile source;long epoch,ticket;string[] targets;CancellationToken token;
        lock(gate)
        {
            if(profile==null)return;
            if(component!=null&&!Components.Contains(component))throw new ArgumentException("组件页面无效");
            targets=(component==null?Components:[component]).Where(c=>!pages[c].Loading).ToArray();
            if(targets.Length==0)return;
            source=profile with{};epoch=generation;ticket=++sequence;token=lifetime.Token;
            foreach(var c in targets){requests[c]=ticket;pages[c]=pages[c] with{Loading=true,Error=null};}
        }
        Changed?.Invoke();
        using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct,token);timeout.CancelAfter(TimeSpan.FromMinutes(3));
        bool Current(string c)=>generation==epoch&&requests.GetValueOrDefault(c)==ticket&&!token.IsCancellationRequested;
        void Store(string c,Func<ComponentPageState,ComponentPageState> update,bool persist)
        {
            lock(gate)
            {
                if(!Current(c))return;
                var page=update(pages[c]);pages[c]=page;
                if(persist)try{cache.Save(page);}catch(Exception ex)when(ex is IOException or UnauthorizedAccessException){pages[c]=page with{Error="缓存写入失败："+ex.Message};}
            }
            Changed?.Invoke();
        }
        try
        {
            var actual=await detect(source,timeout.Token);timeout.Token.ThrowIfCancellationRequested();
            var compatibility=string.Join("|",actual.PythonTag,actual.Platform,actual.DriverCuda,string.Join(",",actual.GpuComputeCapabilities));
            foreach(var c in targets)Store(c,p=>p with{Detection=actual,DetectedAt=DateTimeOffset.UtcNow,
                HasCatalog=p.HasCatalog&&(c is "git" or "python"||p.CatalogCompatibility==compatibility)},true);
            await Task.WhenAll(targets.Select(async c=>
            {
                try
                {
                    var list=c=="packages"?Array.Empty<ComponentOption>():await options(c,actual,timeout.Token);
                    timeout.Token.ThrowIfCancellationRequested();
                    Store(c,p=>p with{Options=list,HasCatalog=true,CatalogAt=DateTimeOffset.UtcNow,CatalogCompatibility=compatibility,Loading=false,Error=null},true);
                }
                catch(Exception ex)
                {
                    var message=ex is OperationCanceledException?(ct.IsCancellationRequested?"刷新已取消，保留缓存":"请求超时，保留缓存"):ex.Message;
                    Store(c,p=>p with{Loading=false,Error=message},false);
                }
            }));
        }
        catch(Exception ex)
        {
            foreach(var c in targets)Store(c,p=>p with{Loading=false,Error=ex is OperationCanceledException?"检测已取消或超时，保留缓存":ex.Message},false);
        }
    }
    public void Dispose(){lock(gate){lifetime.Cancel();lifetime.Dispose();generation++;}}
}
