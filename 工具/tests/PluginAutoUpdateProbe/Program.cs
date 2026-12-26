using System.Security.Cryptography;
using System.Text.Json;
using ChuangJie.Launcher.Core;

Console.OutputEncoding=new System.Text.UTF8Encoding(false);

// Explicit isolated acceptance only; never accepts a normal installation path.
if(args.Length!=2)throw new ArgumentException("Expected owned ComfyUI root and exact published commit");
var root=Path.GetFullPath(args[0]);var expected=args[1];
if(!root.Contains(Path.DirectorySeparatorChar+".runtime"+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase)
   ||!File.Exists(Path.Combine(root,".cj-official-plugin-acceptance")))
    throw new InvalidOperationException("Only a marked isolated acceptance environment is allowed");
var runner=new ProcessRunner();var service=new PluginService(runner);
var profile=new EnvironmentProfile{ComfyPath=root};
var logs=new List<string>();var cases=new List<string>();
var installed=Path.Combine(root,"custom_nodes",PluginService.RequiredPluginName);
if(Directory.Exists(installed))throw new IOException("Fresh installation required; no existing data will be replaced");
async Task<string> Git(params string[] arguments)
{var result=await runner.RunAsync(new("git",arguments,installed));result.EnsureSuccess();return result.StandardOutput.Trim();}
await service.EnsureRequiredPluginAsync(profile,new NetworkSettings(),logs.Add);
if(await Git("rev-parse","HEAD")!=expected)throw new Exception("Official default branch does not match reviewed release");
cases.Add("production service first installation from official repository");
await Git("checkout","--detach","61403302914975bebd239476f7ec66bb4263d527");
await service.EnsureRequiredPluginAsync(profile,new NetworkSettings(),logs.Add);
if(await Git("rev-parse","HEAD")!=expected)throw new Exception("Old plugin failed to update");
cases.Add("production service updates real 0.5.47 installation to 0.5.48");
await service.EnsureRequiredPluginAsync(profile,new NetworkSettings(),logs.Add);
if(await Git("rev-parse","HEAD")!=expected||await Git("status","--porcelain")!="")throw new Exception("Repeated update changed repository");
cases.Add("repeated automatic update is idempotent");
var readme=Path.Combine(installed,"README.md");var original=File.ReadAllBytes(readme);
try
{
    await File.AppendAllTextAsync(readme,"\nacceptance-only user change\n");
    var changed=File.ReadAllBytes(readme);bool rejected=false;
    try{await service.EnsureRequiredPluginAsync(profile,new NetworkSettings(),logs.Add);}
    catch(InvalidOperationException ex)when(ex.Message.Contains("未提交")){rejected=true;}
    if(!rejected||!changed.SequenceEqual(File.ReadAllBytes(readme)))throw new Exception("Local change protection failed");
    cases.Add("local user edits rejected and preserved");
}
finally{File.WriteAllBytes(readme,original);}
using var manifest=JsonDocument.Parse(File.ReadAllText(Path.Combine(installed,"ASSEMBLY.json")));
if(manifest.RootElement.GetProperty("version").GetString()!="0.5.48")throw new Exception("Wrong plugin version");
var normalizedTextFiles=new List<string>();
foreach(var file in manifest.RootElement.GetProperty("files").EnumerateArray())
{
    var path=file.GetProperty("path").GetString()!;
    var bytes=File.ReadAllBytes(Path.Combine(installed,path));
    var sha=Convert.ToHexStringLower(SHA256.HashData(bytes));
    if(sha!=file.GetProperty("sha256").GetString())
    {
        // Git for Windows may apply autocrlf. Only accept exact UTF-8 text
        // content after CRLF normalization; binary assets must match bytewise.
        if(bytes.Contains((byte)0))throw new Exception("Published binary mismatch: "+path);
        var text=new System.Text.UTF8Encoding(false,true).GetString(bytes).Replace("\r\n","\n");
        sha=Convert.ToHexStringLower(SHA256.HashData(System.Text.Encoding.UTF8.GetBytes(text)));
        if(sha!=file.GetProperty("sha256").GetString())throw new Exception("Published file mismatch: "+path);
        normalizedTextFiles.Add(path);
    }
}
foreach(var name in new[]{"identity.py","process_lock.py"})
    if(!File.Exists(Path.Combine(installed,"modules","unified","lora",name)))throw new Exception("Shared offline capability missing");
cases.Add("published runtime assembly hashes and offline capability files verified");
var evidence=new{root,repository=PluginService.RequiredPluginRepository,commit=expected,version="0.5.48",cases,normalizedTextFiles,logs};
await File.WriteAllTextAsync(Path.Combine(root,"official-plugin-update.json"),JsonSerializer.Serialize(evidence,new JsonSerializerOptions{WriteIndented=true}));
Console.WriteLine(JsonSerializer.Serialize(evidence));
