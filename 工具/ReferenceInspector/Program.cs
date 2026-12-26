using System.Reflection.Metadata;
using System.Reflection.Metadata.Ecma335;
using System.Reflection.PortableExecutable;
using System.Resources;
using System.Text;

if (args.Length != 2) throw new ArgumentException("assembly output-directory");
Directory.CreateDirectory(args[1]);
using var file = File.OpenRead(args[0]);
using var pe = new PEReader(file);
var md = pe.GetMetadataReader();
var names = new List<string>();
foreach (var handle in md.TypeDefinitions)
{
    var type = md.GetTypeDefinition(handle);
    names.Add(md.GetString(type.Namespace) + "." + md.GetString(type.Name));
}
File.WriteAllLines(Path.Combine(args[1], "types.txt"), names);
var strings = new List<string>();
for (var h = MetadataTokens.UserStringHandle(1); !h.IsNil; h = md.GetNextHandle(h))
{
    try { strings.Add(md.GetUserString(h)); } catch (BadImageFormatException) { break; }
}
File.WriteAllLines(Path.Combine(args[1], "strings.txt"), strings.Select(s => s.Replace("\r", "\\r").Replace("\n", "\\n")));
var section = pe.GetSectionData(pe.PEHeaders.CorHeader!.ResourcesDirectory.RelativeVirtualAddress);
var resources = new List<string>();
foreach (var h in md.ManifestResources)
{
    var resource = md.GetManifestResource(h);
    var name = md.GetString(resource.Name);
    resources.Add(name);
    if (!resource.Implementation.IsNil) continue;
    var reader = section.GetReader((int)resource.Offset, section.Length - (int)resource.Offset);
    var bytes = reader.ReadBytes(reader.ReadInt32());
    if (!name.EndsWith(".resources", StringComparison.OrdinalIgnoreCase)) continue;
    using var stream = new MemoryStream(bytes);
    using var rr = new ResourceReader(stream);
    var entries = rr.GetEnumerator();
    while (entries.MoveNext())
    {
        var key = (string)entries.Key;
        rr.GetResourceData(key, out var resourceType, out var data);
        resources.Add($"  {key} [{resourceType}] {data.Length}");
        if (resourceType.EndsWith("Stream") || resourceType.EndsWith("ByteArray"))
        {
            var target = Path.Combine(args[1], "resources", key.Replace('/', Path.DirectorySeparatorChar));
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            File.WriteAllBytes(target, data.Length > 4 ? data[4..] : data);
        }
        else if (resourceType.EndsWith("String"))
        {
            using var br = new BinaryReader(new MemoryStream(data), Encoding.UTF8);
            resources.Add("    " + br.ReadString().Replace("\n", "\\n"));
        }
    }
}
File.WriteAllLines(Path.Combine(args[1], "resources.txt"), resources);
Console.WriteLine($"Types={names.Count}; Strings={strings.Count}; Resources={resources.Count}");
