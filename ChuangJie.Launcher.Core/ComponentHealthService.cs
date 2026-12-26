namespace ChuangJie.Launcher.Core;

public sealed class ComponentHealthService(IProcessRunner runner)
{
    private const string Script="""
        import importlib.metadata as m, sys
        names = set()
        for name in ('torch', 'torchvision', 'torchaudio'):
            try:
                m.version(name)
                names.add(name)
            except m.PackageNotFoundError:
                pass
        if names:
            assert len(names) == 3, 'Incomplete PyTorch combination'
            import torch, torchvision, torchaudio
            assert torch.zeros(1).sum().item() == 0
            if torch.version.cuda is not None and sys.argv[1] not in ('cpu', 'directml'):
                assert torch.cuda.is_available(), 'CUDA runtime cannot use the current GPU'
                for device in range(torch.cuda.device_count()):
                    with torch.cuda.device(device):
                        x = torch.ones((16, 16), device='cuda')
                        assert (x @ x).sum().item() == 4096
                        torch.cuda.synchronize(device)
        print('component-health-ok')
        """;
    public async Task ValidateAsync(EnvironmentProfile profile,CancellationToken ct=default)
    {
        if(!Directory.Exists(profile.ComfyPath))throw new DirectoryNotFoundException("恢复目标的 ComfyUI 目录不可用。");
        using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(TimeSpan.FromMinutes(2));
        var environment=new Dictionary<string,string?>();
        foreach(System.Collections.DictionaryEntry entry in Environment.GetEnvironmentVariables())
            if(((string)entry.Key).StartsWith("PIP_",StringComparison.OrdinalIgnoreCase))environment[(string)entry.Key]=null;
        environment["PIP_CONFIG_FILE"]=OperatingSystem.IsWindows()?"NUL":"/dev/null";
        foreach(var command in new CommandSpec[]{new(profile.PythonPath,["-I","-m","pip","check","--disable-pip-version-check"],profile.ComfyPath,environment),
            new(profile.PythonPath,["-I","-c",Script,profile.Launch.Device],profile.ComfyPath,environment),new(profile.GitPath,["--version"],profile.ComfyPath)})
            (await runner.RunAsync(command,cancellationToken:timeout.Token)).EnsureSuccess();
    }
}
