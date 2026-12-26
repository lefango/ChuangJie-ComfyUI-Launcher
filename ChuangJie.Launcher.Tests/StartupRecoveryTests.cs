using System.Net;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;

public static class StartupRecoveryTests
{
    public static IEnumerable<TestCase> Cases=>[
        new("startup/current launcher enables manual components after version confirmation",Current),
        new("startup/new launcher defers dependency checks to replacement",NewVersion),
        new("startup/cancelled update check cannot start dependency installation",Cancelled),
        new("resilience/metadata retries intermittent server failures",Metadata),
        new("resilience/metadata preserves authentication and rate limit responses",Auth),
        new("dependency audit honors installed versions includes and platform markers",Audit),
        new("dependency audit stamp changes when requirements change",AuditStamp)
    ];
    private static async Task Current()
    {var steps=new List<string>();await StartupSequence.RunAsync(()=>{steps.Add("update");return Task.FromResult(true);},()=>{steps.Add("dependencies");return Task.CompletedTask;});Test.Equal("update,dependencies",string.Join(',',steps));}
    private static async Task NewVersion()
    {var checkedDependencies=false;await StartupSequence.RunAsync(()=>Task.FromResult(false),()=>{checkedDependencies=true;return Task.CompletedTask;});Test.True(!checkedDependencies);}
    private static async Task Cancelled()
    {var checkedDependencies=false;await Test.ThrowsAsync<OperationCanceledException>(()=>StartupSequence.RunAsync(()=>throw new OperationCanceledException(),()=>{checkedDependencies=true;return Task.CompletedTask;}));Test.True(!checkedDependencies);}
    private static async Task Metadata()
    {var n=0;using var http=new HttpClient(new Handler(()=>++n<5?new(HttpStatusCode.BadGateway):new(HttpStatusCode.OK){Content=new StringContent("metadata")}));using var r=await HttpRecovery.SendAsync(http,()=>new(HttpMethod.Get,"https://a.test/metadata"),retryDelay:TimeSpan.Zero);Test.Equal("metadata",await r.Content.ReadAsStringAsync());Test.Equal(5,n);}
    private static async Task Auth()
    {var n=0;using var http=new HttpClient(new Handler(()=>{n++;return new(HttpStatusCode.Forbidden);}));using var r=await HttpRecovery.SendAsync(http,()=>new(HttpMethod.Get,"https://a.test/metadata"),retryDelay:TimeSpan.Zero);Test.Equal(HttpStatusCode.Forbidden,r.StatusCode);Test.Equal(1,n);}
    private static async Task Audit()
    {
        var root=Test.Fixture("dependency-audit");
        await File.WriteAllTextAsync(Path.Combine(root,"requirements.txt"),"pip>=1\n-r included.txt\nmissing-not-for-this-platform; sys_platform == 'not-real'\n");
        await File.WriteAllTextAsync(Path.Combine(root,"included.txt"),"chuangjie-deliberately-missing-package==9.8.7\n");
        var missing=await new DependencyAuditService(new ProcessRunner()).FindMissingAsync(new(){ComfyPath=root,PythonPath=@"C:\Python314\python.exe"});
        Test.Equal(1,missing.Count);Test.Equal("chuangjie-deliberately-missing-package==9.8.7",missing[0]);
    }
    private static async Task AuditStamp()
    {
        var root=Test.Fixture("dependency-audit-stamp");var requirements=Path.Combine(root,"requirements.txt");
        await File.WriteAllTextAsync(requirements,"pip>=1\n");
        var included=Path.Combine(root,"included.txt");
        await File.WriteAllTextAsync(included,"setuptools>=1\n");
        var profile=new EnvironmentProfile{ComfyPath=root,PythonPath="python"};
        await File.AppendAllTextAsync(requirements,"-r included.txt\n");
        var first=DependencyAuditService.CreateStamp(profile);
        Test.True(DependencyAuditService.IsCurrent(profile,first));
        await File.AppendAllTextAsync(included,"wheel>=1\n");
        Test.True(!DependencyAuditService.IsCurrent(profile,first));
    }
    private sealed class Handler(Func<HttpResponseMessage> result):HttpMessageHandler
    {protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage r,CancellationToken ct)=>Task.FromResult(result());}
}
