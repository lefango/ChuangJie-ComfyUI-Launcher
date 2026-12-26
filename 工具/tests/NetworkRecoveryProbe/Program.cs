using System.Net;
using System.Text.Json;
using ChuangJie.Launcher.Core;

var root=Path.GetFullPath(args[0]);Directory.CreateDirectory(root);
using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(4));var ct=limit.Token;
using var handler=new BlockPrimary{InnerHandler=new HttpClientHandler()};using var http=new HttpClient(handler){Timeout=Timeout.InfiniteTimeSpan};
var download=new DownloadService(http,new(){AttemptsPerSource=1,RetryDelay=TimeSpan.Zero});
await download.DownloadAsync(new("https://www.python.org/ftp/python/3.13.11/python-3.13.11-amd64.exe"),Path.Combine(root,"python.exe"),expectedSha256:"30d4654b3eac7ddfdf2682db4c8dcb490f3055f4f33c6906d6b828f680152101",ct:ct);
await download.DownloadAsync(new("https://github.com/git-for-windows/git/releases/download/v2.39.2.windows.1/MinGit-2.39.2-64-bit.zip"),Path.Combine(root,"mingit.zip"),expectedSha256:"a53b90a42d9a5e3ac992f525b5805c4dbb8a013b09a32edfdcf9a551fd8cfe2d",ct:ct);
var runner=new FailFirstCommand();var network=new NetworkCommandRunner(runner,TimeSpan.Zero);var checkout=Path.Combine(root,"checkout");
(await network.RunAsync(new("git",["clone","--depth","1","--branch","v0.46.0","--","https://github.com/Comfy-Org/ComfyUI.git",checkout],root),ct:ct)).EnsureSuccess();
var actual=new ProcessRunner();
var head=await actual.RunAsync(new("git",["rev-parse","HEAD"],checkout),cancellationToken:ct);head.EnsureSuccess();
if(head.StandardOutput.Trim()!="a277b5bf213e8a44fa34817b7770b54f86ef4cea")throw new Exception("Commit does not match official reference");
var remote=await actual.RunAsync(new("git",["remote","get-url","origin"],checkout),cancellationToken:ct);remote.EnsureSuccess();
if(remote.StandardOutput.Trim()!="https://github.com/Comfy-Org/ComfyUI.git")throw new Exception("Origin was changed");
var target=Path.Combine(root,"python-packages");var logs=new List<string>();
(await network.RunAsync(new(@"C:\Python314\python.exe",["-m","pip","install","--no-deps","--no-compile","--target",target,"--index-url","https://pypi.org/simple","pip==25.3"],root),log:logs.Add,ct:ct)).EnsureSuccess();
if(!File.Exists(Path.Combine(target,"pip","__init__.py")))throw new Exception("pip wheel not installed in isolated target");
if(logs.Any(l=>l.Contains("mirrors.")||l.Contains("tuna.")||l.Contains("Looking in indexes")))throw new Exception("Mirror addresses reached UI output");
var result=new{PrimaryBlocked=handler.Blocked,RealMirrors=handler.Mirrors,PythonHashVerified=true,GitHashVerified=true,GitCommit=head.StandardOutput.Trim(),OfficialOriginPreserved=true,PipIsolatedInstall=true,MirrorSwitchVisible=false,GitAttempts=runner.GitAttempts,PipAttempts=runner.PipAttempts};
await File.WriteAllTextAsync(Path.Combine(root,"result.json"),JsonSerializer.Serialize(result,new JsonSerializerOptions{WriteIndented=true}),ct);
Console.WriteLine(JsonSerializer.Serialize(result));

sealed class BlockPrimary:DelegatingHandler
{
    public int Blocked;public List<string> Mirrors=[];
    protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken ct)
    {
        if(request.RequestUri!.Host is "www.python.org" or "github.com"){Blocked++;throw new HttpRequestException("Simulated primary connection reset");}
        Mirrors.Add(request.RequestUri.Host);return base.SendAsync(request,ct);
    }
}
sealed class FailFirstCommand:IProcessRunner
{
    public int GitAttempts,PipAttempts;private readonly ProcessRunner runner=new();
    public Task<CommandResult> RunAsync(CommandSpec c,Action<string>? output=null,CancellationToken cancellationToken=default)
    {
        if(c.Arguments.Contains("clone")&&++GitAttempts==1)
        {Directory.CreateDirectory(c.Arguments[^1]);File.WriteAllText(Path.Combine(c.Arguments[^1],"partial"),"owned interrupted data");return Task.FromResult(new CommandResult(128,"","Recv failure: Connection was reset"));}
        if(c.Arguments.Contains("pip")&&++PipAttempts==1)return Task.FromResult(new CommandResult(1,"","ReadTimeoutError: primary source unavailable"));
        return runner.RunAsync(c,output,cancellationToken);
    }
}
