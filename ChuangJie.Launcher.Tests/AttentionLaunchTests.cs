using System.Net;
using System.Net.Sockets;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.Tests;
public static class AttentionLaunchTests
{
    public static IEnumerable<TestCase> Cases=>[
        new("sage launch detects selected and literal extra argument without enabling other backends",Selected),
        new("sage launch does not probe before starting and reports missing dependency only after child failure",MissingAfterFailure),
        new("sage launch missing dependency classifier ignores unrelated runtime errors",Classifier)];
    private static string Python=>@"C:\Python314\python.exe";
    private static Task Selected()
    {
        var profile=new EnvironmentProfile();Test.True(!LaunchService.RequiresSageAttention(profile));
        profile.Launch.Attention="sage";Test.True(LaunchService.RequiresSageAttention(profile));
        profile.Launch.Attention="pytorch";Test.True(!LaunchService.RequiresSageAttention(profile));
        profile.Launch.ExtraArguments=["--use-sage-attention"];Test.True(LaunchService.RequiresSageAttention(profile));
        profile.Launch.ExtraArguments=["--use-sage-attention3"];Test.True(!LaunchService.RequiresSageAttention(profile));
        return Task.CompletedTask;
    }
    private static async Task MissingAfterFailure()
    {
        var root=Test.Fixture("sage launch missing");var comfy=Path.Combine(root,"comfy");Directory.CreateDirectory(comfy);
        File.WriteAllText(Path.Combine(comfy,"main.py"),
            "import sys\nprint(\"ModuleNotFoundError: No module named 'sageattention'\", file=sys.stderr)\nsys.exit(7)\n");
        var listener=new TcpListener(IPAddress.Loopback,0);listener.Start();var port=((IPEndPoint)listener.LocalEndpoint).Port;listener.Stop();
        var profile=new EnvironmentProfile{ComfyPath=comfy,PythonPath=Python,Launch=new(){Attention="sage",Port=port}};
        var runner=new NoProbeRunner();
        await using var launcher=new LaunchService(runner);
        try{await launcher.StartAsync(profile,new(),root);throw new Exception("Missing Sage dependency was accepted");}
        catch(LaunchMissingDependencyException ex)
        {
            Test.True(ex.Message.Contains("缺少 SageAttention"),ex.Message);
            Test.True(ex.OutputTail.Contains("No module named 'sageattention'"),ex.OutputTail);
        }
        Test.Equal(0,runner.Calls);
        Test.True(launcher.Status.State!=LaunchState.Running);
    }
    private static Task Classifier()
    {
        Test.True(LaunchService.LooksLikeMissingSageAttention("ModuleNotFoundError: No module named 'sageattention'"));
        Test.True(LaunchService.LooksLikeMissingSageAttention("To use the `--use-sage-attention` feature, the `sageattention` package must be installed first."));
        Test.True(LaunchService.LooksLikeMissingSageAttention("Cannot import sageattention: driver mismatch"));
        Test.True(LaunchService.LooksLikeMissingSageAttention("triton is not installed"));
        Test.True(!LaunchService.LooksLikeMissingSageAttention("SageAttention loaded but CUDA out of memory"));
        Test.True(!LaunchService.LooksLikeMissingSageAttention("RuntimeError: mat1 and mat2 shapes cannot be multiplied"));
        return Task.CompletedTask;
    }
    private sealed class NoProbeRunner:IProcessRunner
    {
        public int Calls;
        public Task<CommandResult> RunAsync(CommandSpec command,Action<string>? onOutput=null,CancellationToken cancellationToken=default)
        {Calls++;throw new InvalidOperationException("SageAttention must not be probed before ComfyUI is started");}
    }
}
