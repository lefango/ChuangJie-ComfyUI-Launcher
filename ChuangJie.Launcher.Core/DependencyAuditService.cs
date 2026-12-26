using System.Text.Json;
using System.Security.Cryptography;
using System.Text;

namespace ChuangJie.Launcher.Core;

public sealed class DependencyAuditService(IProcessRunner runner)
{
    public static string CreateStamp(EnvironmentProfile profile)
    {
        var requirements=Path.Combine(profile.ComfyPath,"requirements.txt");
        if(!File.Exists(requirements))return "";
        using var sha=SHA256.Create();
        var identity=Encoding.UTF8.GetBytes("v1\n"+Path.GetFullPath(profile.PythonPath)+"\n"+Path.GetFullPath(profile.ComfyPath)+"\n");
        using var input=new MemoryStream();
        input.Write(identity);
        var visited=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        AppendRequirements(input,requirements,visited);
        return Convert.ToHexString(sha.ComputeHash(input.ToArray())).ToLowerInvariant();
    }

    private static void AppendRequirements(Stream output,string path,HashSet<string> visited)
    {
        path=Path.GetFullPath(path);
        if(!visited.Add(path))return;
        var bytes=File.ReadAllBytes(path);
        var name=Encoding.UTF8.GetBytes("\nFILE\n"+path+"\n");
        output.Write(name);output.Write(bytes);
        foreach(var raw in File.ReadLines(path,Encoding.UTF8))
        {
            var line=raw.Trim();
            if(line.StartsWith("#",StringComparison.Ordinal))continue;
            var include=line.StartsWith("-r ",StringComparison.OrdinalIgnoreCase)?line[3..].Trim():
                line.StartsWith("--requirement ",StringComparison.OrdinalIgnoreCase)?line[15..].Trim():null;
            if(string.IsNullOrWhiteSpace(include))continue;
            include=include.Split('#',2)[0].Trim().Trim('"','\'');
            var included=Path.GetFullPath(Path.Combine(Path.GetDirectoryName(path)!,include));
            if(File.Exists(included))AppendRequirements(output,included,visited);
        }
    }
    public static bool IsCurrent(EnvironmentProfile profile,string? stamp)
        =>!string.IsNullOrWhiteSpace(stamp)&&stamp==CreateStamp(profile);

    // Inspect installed metadata only. Version constraints and platform markers use pip's own parser.
    private const string Script="""
        import importlib.metadata as metadata, json, pathlib, sys
        from pip._vendor.packaging.requirements import Requirement
        root = pathlib.Path(sys.argv[1]).resolve()
        missing, visited = [], set()
        def inspect(path):
            path = path.resolve()
            if path in visited: return
            if not path.is_relative_to(root.parent): raise ValueError('Requirements include escapes ComfyUI directory')
            visited.add(path)
            text = path.read_text(encoding='utf-8-sig').replace('\\\n', '')
            for line in text.splitlines():
                line = line.strip()
                if not line or line.startswith('#'): continue
                if line.startswith(('-r ', '--requirement ')):
                    inspect(path.parent / line.split(maxsplit=1)[1]); continue
                if line.startswith('-'): continue
                line = line.split(' #', 1)[0].strip()
                try: requirement = Requirement(line)
                except Exception: continue
                if requirement.marker and not requirement.marker.evaluate(): continue
                try: version = metadata.version(requirement.name)
                except metadata.PackageNotFoundError:
                    missing.append(str(requirement)); continue
                if requirement.specifier and not requirement.specifier.contains(version, prereleases=True): missing.append(str(requirement))
        inspect(root)
        print(json.dumps(missing))
        """;

    public async Task<IReadOnlyList<string>> FindMissingAsync(EnvironmentProfile profile,CancellationToken ct=default)
    {
        var requirements=Path.Combine(profile.ComfyPath,"requirements.txt");
        if(!File.Exists(requirements))throw new FileNotFoundException("当前环境缺少 requirements.txt，已保留原环境。",requirements);
        using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(TimeSpan.FromMinutes(2));
        var result=await runner.RunAsync(new(profile.PythonPath,["-I","-B","-c",Script,requirements],profile.ComfyPath),cancellationToken:timeout.Token);
        result.EnsureSuccess();return JsonSerializer.Deserialize<string[]>(result.StandardOutput.Trim())??throw new InvalidDataException("依赖检查结果为空。");
    }
}
