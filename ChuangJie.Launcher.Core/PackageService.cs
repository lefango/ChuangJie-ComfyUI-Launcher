using System.Text.Json;
using System.Text.RegularExpressions;

namespace ChuangJie.Launcher.Core;

public sealed class PackageService(IProcessRunner runner,string? managedRoot=null,
    Func<NetworkSettings,PipMirrorSelector>? mirrorSelectorFactory=null)
{
    public async Task<IReadOnlyList<PythonPackage>> ListAsync(EnvironmentProfile p,CancellationToken ct=default)
    {
        var r=await runner.RunAsync(new(p.PythonPath,["-m","pip","list","--format=json","--disable-pip-version-check"],p.ComfyPath),cancellationToken:ct);r.EnsureSuccess();
        using var json=JsonDocument.Parse(r.StandardOutput); return json.RootElement.EnumerateArray().Select(x=>new PythonPackage(x.GetProperty("name").GetString()!,x.GetProperty("version").GetString()!)).ToArray();
    }
    public async Task InstallAsync(EnvironmentProfile p,IReadOnlyList<string> packages,NetworkSettings network,Action<string>? log=null,CancellationToken ct=default)
    { ValidatePackages(packages); var args=new List<string>{"-m","pip","install","--disable-pip-version-check"}; AddIndex(args,network);args.AddRange(packages);await Run(p,args,network,log,ct); }
    public async Task UninstallAsync(EnvironmentProfile p,IReadOnlyList<string> packages,Action<string>? log=null,CancellationToken ct=default)
    { ValidatePackages(packages);if(packages.Any(x=>!Regex.IsMatch(x,@"^[a-zA-Z0-9][a-zA-Z0-9_.-]*$")))throw new ArgumentException("卸载时仅填写包名"); await Run(p,["-m","pip","uninstall","-y",..packages],new(),log,ct); }
    public async Task InstallRequirementsAsync(EnvironmentProfile p,string requirementsPath,NetworkSettings network,Action<string>? log=null,CancellationToken ct=default)
    {
        if(!File.Exists(requirementsPath))throw new FileNotFoundException("依赖清单不存在",requirementsPath);
        var args=new List<string>{"-m","pip","install","--disable-pip-version-check","-r",Path.GetFullPath(requirementsPath)};AddIndex(args,network);await Run(p,args,network,log,ct);
    }
    private static void ValidatePackages(IReadOnlyList<string> packages)
    { if(packages.Count==0||packages.Any(x=>string.IsNullOrWhiteSpace(x)||x.StartsWith('-')||x.Any(char.IsControl))) throw new ArgumentException("请输入包名、版本或 wheel 路径，不能输入 pip 命令选项"); }
    private static void AddIndex(List<string> args,NetworkSettings network)
    {
        var index=string.IsNullOrWhiteSpace(network.PipIndexUrl)?"https://pypi.org/simple":network.PipIndexUrl;
        if(!Uri.TryCreate(index,UriKind.Absolute,out var u)||u.Scheme!="https")throw new ArgumentException("pip 源必须为有效 HTTPS 地址");
        args.Add("--index-url");args.Add(index);
    }
    private async Task Run(EnvironmentProfile p,IReadOnlyList<string> args,NetworkSettings network,Action<string>? log,CancellationToken ct)
    {
        var arguments=args.ToList();
        var index=arguments.IndexOf("--index-url");
        if(index>=0&&index+1<arguments.Count&&arguments.Contains("install"))
        {
            using var mirrors=(mirrorSelectorFactory??PipMirrorSelector.Create)(network);
            if(PipMirrorSelector.IsPyTorchIndex(arguments[index+1]))
            {
                var pypi=await mirrors.SelectPyPiAsync(log:log,ct:ct);
                if(!arguments.Contains("--extra-index-url")){arguments.Add("--extra-index-url");arguments.Add(pypi.IndexUrl);}
            }
            else
            {
                var selected=await mirrors.SelectPyPiAsync(arguments[index+1],log,ct);
                arguments[index+1]=selected.IndexUrl;
            }
        }
        var env=NetworkEnvironment.Build(network);
        if(managedRoot!=null)foreach(var (key,value) in LauncherPaths.ManagedProcessEnvironment(managedRoot))env[key]=value;
        (await new NetworkCommandRunner(runner).RunAsync(new(p.PythonPath,arguments,p.ComfyPath,env),network,log,ct)).EnsureSuccess();
    }
}
