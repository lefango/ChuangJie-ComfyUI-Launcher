namespace ChuangJie.Launcher.Core;

public sealed class EnvironmentService(IProcessRunner runner,NetworkSettings? network=null)
{
    public EnvironmentProfile Detect(string root)
    {
        root = Path.GetFullPath(root);
        var comfy = File.Exists(Path.Combine(root, "main.py")) ? root : Path.Combine(root, "ComfyUI");
        if (!File.Exists(Path.Combine(comfy, "main.py"))) throw new DirectoryNotFoundException("未找到 ComfyUI/main.py，请选择整合包根目录或 ComfyUI 目录。");
        var parent = Directory.GetParent(comfy)?.FullName ?? root;
        var python = new[] { Path.Combine(root,"python","python.exe"), Path.Combine(root,"python_embeded","python.exe"), Path.Combine(root,"python_embedded","python.exe"), Path.Combine(comfy,"venv","Scripts","python.exe"), Path.Combine(root,".venv","Scripts","python.exe"), Path.Combine(parent,"python","python.exe"), Path.Combine(parent,"python_embeded","python.exe"), Path.Combine(parent,".venv","Scripts","python.exe") }.FirstOrDefault(File.Exists) ?? FindOnPath("python.exe") ?? "";
        var git = new[] { Path.Combine(root,"git","cmd","git.exe"), Path.Combine(root,"git","bin","git.exe"), Path.Combine(parent,"git","cmd","git.exe"), Path.Combine(parent,"git","bin","git.exe") }.FirstOrDefault(File.Exists) ?? FindOnPath("git.exe") ?? "git";
        return new() { Name = new DirectoryInfo(root).Name, RootPath = root, ComfyPath = comfy, PythonPath = python, GitPath = git };
    }
    public static string? FindOnPath(string file) => (Environment.GetEnvironmentVariable("PATH") ?? "").Split(Path.PathSeparator).Select(p => Path.Combine(p.Trim('"'), file)).FirstOrDefault(File.Exists);
    public async Task<EnvironmentProfile> CreateAsync(string target, string name, string seedPython, string gitPath, string repository, Action<string>? log = null, CancellationToken ct = default)
    {
        target = Path.GetFullPath(target);
        if (Directory.Exists(target) && Directory.EnumerateFileSystemEntries(target).Any()) throw new IOException("目标目录不是空目录，请选择新的环境目录。");
        if (!File.Exists(seedPython)) throw new FileNotFoundException("请选择可创建 venv 的 Python 解释器", seedPython);
        GitService.ValidateRepository(repository);
        Directory.CreateDirectory(target);
        var comfy = Path.Combine(target, "ComfyUI");
        (await new NetworkCommandRunner(runner).RunAsync(new(gitPath, ["clone", "--", repository, comfy], target,network==null?null:NetworkEnvironment.Build(network)),network,log,ct)).EnsureSuccess();
        (await runner.RunAsync(new(seedPython, ["-m", "venv", Path.Combine(target, ".venv")], target), log, ct)).EnsureSuccess();
        var profile = Detect(target); profile.Name = name;
        log?.Invoke("环境已创建。请安装 PyTorch 与 ComfyUI requirements 后启动。");
        return profile;
    }
}
