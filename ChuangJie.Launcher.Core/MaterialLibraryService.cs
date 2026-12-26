using System.Text;
using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed record MaterialCategory(string Id,string Name,string Parent,string? Cover=null);
public sealed record MaterialItem(string Id,string Name,string CategoryId,string Note,string? Cover,string UpdatedAt);
public sealed record MaterialLibrary
{
    public int Version {get;init;}=1;
    public long Revision {get;init;}
    public bool LegacyImported {get;init;}
    public List<string> LegacyHandledIds {get;init;}=[];
    public string TransactionId {get;init;}="";
    public List<MaterialCategory> Categories {get;init;}=[];
    public List<MaterialItem> Materials {get;init;}=[];
}

public sealed class MaterialLibraryService
{
    public const int MaxImageBytes=64*1024*1024;
    public const string ImageHost="materials.launcher.local";
    private static readonly JsonSerializerOptions Json=new(JsonSerializerDefaults.Web){WriteIndented=true};
    private static readonly UTF8Encoding Utf8=new(false);
    private readonly string indexPath;
    public string RootPath {get;}

    public MaterialLibraryService(string installationRoot)
    {
        var root=Path.GetFullPath(installationRoot);
        // Older callers reconstructed the installation root with Directory.GetParent
        // of the old library path. Accept the new materials parent as well so those
        // callers continue to reopen the same library after the directory migration.
        if(Path.GetFileName(root).Equals("materials",StringComparison.OrdinalIgnoreCase)
            && Directory.Exists(Path.Combine(root,"image_library")))
            root=Directory.GetParent(root)?.FullName??throw new IOException("无法确定启动器安装根目录");
        RootPath=Path.GetFullPath(LauncherPaths.ImageLibraryRoot(root));
        CheckAncestors(RootPath);
        Directory.CreateDirectory(RootPath);
        indexPath=Path.Combine(RootPath,".library.json");
    }

    public MaterialLibrary Request(string operation,JsonElement body,long? expectedRevision=null)
    {
        CheckAncestors(RootPath);
        using var lease=new FileStream(Resolve(".library.lock"),FileMode.OpenOrCreate,FileAccess.ReadWrite,FileShare.None);
        Recover();
        var state=Read();
        if(operation is not ("library" or "import")&&expectedRevision.HasValue&&state.Revision!=expectedRevision)
            throw new InvalidDataException("素材库已更新，请刷新后重试；本次草稿已保留。");
        state=operation switch
        {
            "library"=>state,
            "category.save"=>SaveCategory(state,body),
            "category.delete"=>DeleteCategory(state,Text(body,"id")),
            "material.save"=>SaveMaterial(state,body),
            "material.delete"=>DeleteMaterial(state,Text(body,"id")),
            "import"=>ImportLegacy(state,body),
            _=>throw new InvalidDataException("未知的素材库操作。")
        };
        return state with{
            Categories=state.Categories.Select(WithCategoryCoverUrl).ToList(),
            Materials=state.Materials.Select(item=>item with{Cover=item.Cover==null?null:
                $"https://{ImageHost}/"+string.Join("/",item.Cover.Split('/').Select(Uri.EscapeDataString))+"?v="+Uri.EscapeDataString(item.UpdatedAt)}).ToList()};
    }

    public MaterialLibrary ReadRaw()
    {
        CheckAncestors(RootPath);
        using var lease=new FileStream(Resolve(".library.lock"),FileMode.OpenOrCreate,FileAccess.ReadWrite,FileShare.None);
        Recover();
        return Read();
    }

    public string ResolveLibraryPath(string relative)=>Resolve(relative);

    private MaterialCategory WithCategoryCoverUrl(MaterialCategory category)
    {
        if(category.Cover==null)return category;
        var full=Resolve(category.Cover);
        var version=File.Exists(full)?File.GetLastWriteTimeUtc(full).Ticks.ToString(): "0";
        return category with{Cover=$"https://{ImageHost}/"+string.Join("/",category.Cover.Split('/').Select(Uri.EscapeDataString))+"?v="+version};
    }

    private MaterialLibrary Read()
    {
        if(!File.Exists(indexPath))return new();
        try
        {
            CheckAncestors(indexPath);
            var state=JsonSerializer.Deserialize<MaterialLibrary>(File.ReadAllText(indexPath),Json)
                ??throw new InvalidDataException("素材库索引为空。");
            if(state.Version!=1||state.Categories==null||state.Materials==null||state.LegacyHandledIds==null)throw new InvalidDataException("素材库索引格式无效。");
            var identifiers=new HashSet<string>(StringComparer.Ordinal);
            var paths=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach(var category in state.Categories)
            {
                if(string.IsNullOrWhiteSpace(category.Id)||!identifiers.Add(category.Id))throw new InvalidDataException("素材分类标识无效。");
                ValidateName(category.Name,80);
                var directory=CategoryPath(state,category.Id);
                if(!paths.Add(directory))throw new InvalidDataException("素材分类目录重复。");
                if(category.Cover!=null)
                {
                    var coverDirectory=Path.GetDirectoryName(category.Cover.Replace('/',Path.DirectorySeparatorChar));
                    var coverName=Path.GetFileName(category.Cover);
                    if(coverDirectory!=directory.Replace('/',Path.DirectorySeparatorChar)
                        ||!coverName.StartsWith(".category-cover.",StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("分类封面路径与分类目录不一致。");
                    Resolve(category.Cover);
                }
            }
            identifiers.Clear();
            foreach(var material in state.Materials)
            {
                if(string.IsNullOrWhiteSpace(material.Id)||!identifiers.Add(material.Id))throw new InvalidDataException("素材标识无效。");
                ValidateName(material.Name,120);
                var directory=MaterialPath(state,material);
                if(!paths.Add(directory))throw new InvalidDataException("素材目录重复。");
                if(material.Cover!=null&&(Path.GetDirectoryName(material.Cover.Replace('/',Path.DirectorySeparatorChar))!=directory.Replace('/',Path.DirectorySeparatorChar)
                    ||Path.GetFileNameWithoutExtension(material.Cover)!=material.Name))
                    throw new InvalidDataException("素材图片路径与名称不一致。");
                if(material.Cover!=null)Resolve(material.Cover);
            }
            return state;
        }
        catch(JsonException ex){throw new InvalidDataException("素材库索引读取失败，原文件已保留，请恢复索引后重试。",ex);}
    }

    private MaterialLibrary SaveCategory(MaterialLibrary state,JsonElement body,string? legacyKey=null)
    {
        var identifier=Text(body,"id");
        RequireId(identifier);
        var name=Text(body,"name");
        ValidateName(name,80);
        var previous=state.Categories.SingleOrDefault(item=>item.Id==identifier);
        var parent=previous?.Parent??Text(body,"parent");
        if(parent!=""&&!state.Categories.Any(item=>item.Id==parent))throw new InvalidDataException("所属分类不存在。");
        if(state.Categories.Any(item=>item.Id!=identifier&&item.Parent==parent&&item.Name.Equals(name,StringComparison.OrdinalIgnoreCase)))
            throw new InvalidDataException("当前目录已存在同名分类。");
        var cover=Text(body,"cover");
        byte[]? bytes=null;
        string? extension=null;
        var removeCover=body.TryGetProperty("cover",out _)&&cover==""&&previous?.Cover!=null;
        if(cover.StartsWith("data:",StringComparison.Ordinal))
            (bytes,extension)=DecodeImage(cover);
        else if(cover!=""&&previous?.Cover!=null)
        {
            extension=Path.GetExtension(previous.Cover);
            if(!File.Exists(Resolve(previous.Cover)))throw new IOException("分类封面已缺失，请重新选择图片后保存。");
        }
        var category=new MaterialCategory(identifier,name,parent,previous?.Cover);
        var next=state with{Categories=state.Categories.Where(item=>item.Id!=identifier).Append(category).ToList(),
            LegacyHandledIds=LegacyIds(state,legacyKey)};
        var target=CategoryPath(next,identifier);
        var original=previous==null?null:CategoryPath(state,identifier);
        if(original!=target)
        {
            next=next with{
                Categories=next.Categories.Select(item=>item.Cover==null?item:item with{Cover=CategoryPath(next,item.Id)+"/"+Path.GetFileName(item.Cover)}).ToList(),
                Materials=next.Materials.Select(item=>item.Cover==null?item:item with{Cover=MaterialPath(next,item)+"/"+Path.GetFileName(item.Cover)}).ToList()};
        }
        var coverPath=bytes!=null?target+"/.category-cover"+extension:
            removeCover?null:
            next.Categories.Single(item=>item.Id==identifier).Cover;
        next=next with{Categories=next.Categories.Select(item=>item.Id==identifier?item with{Cover=coverPath}:item).ToList()};
        if(original==target&&bytes==null&&!removeCover)return legacyKey==null?state:MarkLegacyEntry(state,legacyKey);
        EnsureVacant(target,original);
        return Transact(state,next,transaction=>{
            if(original==null)
            {
                Directory.CreateDirectory(transaction.Stage);
                if(bytes!=null)File.WriteAllBytes(Path.Combine(transaction.Stage,".category-cover"+extension),bytes);
                transaction.Move(transaction.Stage,Resolve(target));
            }
            else
            {
                CheckTree(Resolve(original));
                if(bytes==null&&!removeCover)
                {
                    transaction.Move(Resolve(original),transaction.Stage);
                    transaction.Move(transaction.Stage,Resolve(target));
                    return;
                }
                CopyTree(Resolve(original),transaction.Stage);
                var previousCover=previous?.Cover==null?null:Path.GetFileName(previous.Cover);
                if(bytes!=null)
                {
                    File.WriteAllBytes(Path.Combine(transaction.Stage,".category-cover"+extension),bytes);
                    if(previousCover!=null&&!previousCover.Equals(".category-cover"+extension,StringComparison.OrdinalIgnoreCase))
                        File.Delete(Path.Combine(transaction.Stage,previousCover));
                }
                else if(removeCover&&previousCover!=null)
                    File.Delete(Path.Combine(transaction.Stage,previousCover));
                transaction.Move(Resolve(original),transaction.Original);
                transaction.Move(transaction.Stage,Resolve(target));
            }
        });
    }

    private MaterialLibrary SaveMaterial(MaterialLibrary state,JsonElement body,string? legacyKey=null)
    {
        var identifier=Text(body,"id");
        RequireId(identifier);
        var name=Text(body,"name");
        ValidateName(name,120);
        var category=Text(body,"categoryId");
        var note=Text(body,"note");
        if(note.Length>100_000)throw new InvalidDataException("提示词超过 100,000 字符，请缩短后重试。");
        var previous=state.Materials.SingleOrDefault(item=>item.Id==identifier);
        var cover=Text(body,"cover");
        byte[]? bytes=null;
        string? extension=null;
        if(cover.StartsWith("data:",StringComparison.Ordinal))
            (bytes,extension)=DecodeImage(cover);
        else if(previous?.Cover!=null)
        {
            extension=Path.GetExtension(previous.Cover);
            if(!File.Exists(Resolve(previous.Cover)))throw new IOException("素材原图已缺失，请重新选择图片后保存。");
        }
        else if(!string.IsNullOrEmpty(cover))
            throw new InvalidDataException("请重新选择要保存的图片。");
        if(state.Materials.Any(item=>item.Id!=identifier&&item.CategoryId==category&&item.Name.Equals(name,StringComparison.OrdinalIgnoreCase)))
            throw new InvalidDataException("当前分类已存在同名图片，请更换名称。");
        var material=new MaterialItem(identifier,name,category,note,null,DateTimeOffset.UtcNow.ToString("O"));
        var target=MaterialPath(state,material);
        var original=previous==null?null:MaterialPath(state,previous);
        EnsureVacant(target,original);
        material=material with{Cover=extension==null?null:target+"/"+name+extension};
        var next=state with{Materials=state.Materials.Where(item=>item.Id!=identifier).Append(material).ToList(),
            LegacyHandledIds=LegacyIds(state,legacyKey)};
        return Transact(state,next,transaction=>{
            if(original!=null)CopyTree(Resolve(original),transaction.Stage);
            else Directory.CreateDirectory(transaction.Stage);
            var imageTarget=extension==null?null:Path.Combine(transaction.Stage,name+extension);
            if(imageTarget!=null)
            {
                var oldName=previous?.Cover==null?null:Path.GetFileName(previous.Cover);
                if(File.Exists(imageTarget)&&!Path.GetFileName(imageTarget).Equals(oldName,StringComparison.OrdinalIgnoreCase))
                    throw new IOException("素材目录内已有同名文件，已保留原文件，请更换名称。");
                if(oldName!=null&&!oldName.Equals(name+extension,StringComparison.Ordinal)&&File.Exists(Path.Combine(transaction.Stage,oldName)))
                {
                    var oldFile=Path.Combine(transaction.Stage,oldName);
                    var temporary=Path.Combine(transaction.Stage,".rename-"+Guid.NewGuid().ToString("N"));
                    File.Move(oldFile,temporary);
                    File.Move(temporary,imageTarget);
                }
                if(bytes!=null)File.WriteAllBytes(imageTarget,bytes);
            }
            File.WriteAllText(Path.Combine(transaction.Stage,"名称.txt"),name,Utf8);
            File.WriteAllText(Path.Combine(transaction.Stage,"提示词.txt"),note,Utf8);
            if(original!=null)transaction.Move(Resolve(original),transaction.Original);
            transaction.Move(transaction.Stage,Resolve(target));
        });
    }

    private MaterialLibrary DeleteCategory(MaterialLibrary state,string identifier)
    {
        var category=state.Categories.SingleOrDefault(item=>item.Id==identifier)??throw new InvalidDataException("分类不存在，请刷新后重试。");
        var scope=new HashSet<string>(StringComparer.Ordinal){identifier};
        while(true)
        {
            var children=state.Categories.Where(item=>scope.Contains(item.Parent)&&!scope.Contains(item.Id)).Select(item=>item.Id).ToList();
            if(children.Count==0)break;
            scope.UnionWith(children);
        }
        var path=Resolve(CategoryPath(state,category.Id));
        CheckTree(path);
        var handled=state.LegacyImported?state.LegacyHandledIds:state.LegacyHandledIds
            .Concat(scope.Select(id=>"category:"+id))
            .Concat(state.Materials.Where(item=>scope.Contains(item.CategoryId)).Select(item=>"material:"+item.Id))
            .Distinct(StringComparer.Ordinal).ToList();
        return Transact(state,state with{Categories=state.Categories.Where(item=>!scope.Contains(item.Id)).ToList(),
            Materials=state.Materials.Where(item=>!scope.Contains(item.CategoryId)).ToList(),LegacyHandledIds=handled},
            transaction=>transaction.Move(path,transaction.Original));
    }

    private MaterialLibrary DeleteMaterial(MaterialLibrary state,string identifier)
    {
        var material=state.Materials.SingleOrDefault(item=>item.Id==identifier)??throw new InvalidDataException("素材不存在，请刷新后重试。");
        var path=Resolve(MaterialPath(state,material));
        CheckTree(path);
        return Transact(state,state with{Materials=state.Materials.Where(item=>item.Id!=identifier).ToList(),
            LegacyHandledIds=LegacyIds(state,state.LegacyImported?null:"material:"+identifier)},
            transaction=>transaction.Move(path,transaction.Original));
    }

    private MaterialLibrary ImportLegacy(MaterialLibrary state,JsonElement body)
    {
        if(state.LegacyImported)return state;
        if(body.ValueKind!=JsonValueKind.Object||!body.TryGetProperty("version",out var version)||version.GetInt32()!=1)
            throw new InvalidDataException("旧版素材库格式无效，浏览器中的资料已保留。");
        var pending=body.GetProperty("categories").EnumerateArray().ToList();
        while(pending.Count>0)
        {
            var ready=pending.Where(item=>Text(item,"parent")==""||state.Categories.Any(category=>category.Id==Text(item,"parent"))
                ||state.LegacyHandledIds.Contains("category:"+Text(item,"parent"))).ToList();
            if(ready.Count==0)throw new InvalidDataException("旧版分类层级无效，原资料已保留。");
            foreach(var category in ready)
            {
                var key="category:"+Text(category,"id");
                var parent=Text(category,"parent");
                if(!state.LegacyHandledIds.Contains(key)&&!state.Categories.Any(item=>item.Id==Text(category,"id"))
                    &&(parent==""||state.Categories.Any(item=>item.Id==parent)))
                    state=SaveCategory(state,category,key);
                state=MarkLegacyEntry(state,key);
                pending.Remove(category);
            }
        }
        foreach(var material in body.GetProperty("materials").EnumerateArray())
        {
            var key="material:"+Text(material,"id");
            var category=Text(material,"categoryId");
            var deletedCategory=category!=""&&!state.Categories.Any(item=>item.Id==category)&&state.LegacyHandledIds.Contains("category:"+category);
            if(!state.LegacyHandledIds.Contains(key)&&!state.Materials.Any(item=>item.Id==Text(material,"id"))&&!deletedCategory)
                state=SaveMaterial(state,material,key);
            state=MarkLegacyEntry(state,key);
        }
        return Transact(state,state with{LegacyImported=true},_=>{});
    }

    private MaterialLibrary MarkLegacyEntry(MaterialLibrary state,string key)
        =>state.LegacyHandledIds.Contains(key)?state:
            Transact(state,state with{LegacyHandledIds=LegacyIds(state,key)},_=>{});

    private static List<string> LegacyIds(MaterialLibrary state,string? key)
        =>key==null||state.LegacyHandledIds.Contains(key)?state.LegacyHandledIds:state.LegacyHandledIds.Append(key).ToList();

    private MaterialLibrary Transact(MaterialLibrary state,MaterialLibrary next,Action<Transaction> apply)
    {
        var identifier=Guid.NewGuid().ToString("N");
        var transaction=new Transaction(this,identifier,state.Revision+1);
        next=next with{Revision=state.Revision+1,TransactionId=identifier};
        try
        {
            apply(transaction);
            var temporary=Path.Combine(transaction.DirectoryPath,"index.json");
            File.WriteAllText(temporary,JsonSerializer.Serialize(next,Json),Utf8);
            File.Move(temporary,indexPath,true);
        }
        catch
        {
            transaction.Rollback();
            throw;
        }
        transaction.Cleanup();
        return next;
    }

    private void Recover()
    {
        var directory=Resolve(".transactions");
        if(!Directory.Exists(directory))return;
        var committedRevision=Read().Revision;
        foreach(var path in Directory.EnumerateDirectories(directory))
        {
            CheckAncestors(path);
            var journal=Path.Combine(path,"journal.json");
            if(!File.Exists(journal))continue;
            var transaction=Transaction.Load(this,path);
            if(transaction.Revision>committedRevision)transaction.Rollback();
            else transaction.Cleanup();
        }
    }

    private string CategoryPath(MaterialLibrary state,string identifier)
    {
        var parts=new List<string>();
        var visited=new HashSet<string>(StringComparer.Ordinal);
        while(identifier!="")
        {
            if(!visited.Add(identifier))throw new InvalidDataException("分类层级存在循环。");
            var category=state.Categories.SingleOrDefault(item=>item.Id==identifier)??throw new InvalidDataException("所属分类不存在。");
            ValidateName(category.Name,80);
            parts.Insert(0,category.Name);
            identifier=category.Parent;
        }
        return string.Join("/",parts);
    }

    private string MaterialPath(MaterialLibrary state,MaterialItem material)
    {
        ValidateName(material.Name,120);
        var parent=CategoryPath(state,material.CategoryId);
        return parent==""?material.Name:parent+"/"+material.Name;
    }

    private void EnsureVacant(string target,string? original)
    {
        var path=Resolve(target);
        if((Directory.Exists(path)||File.Exists(path))&&!target.Equals(original,StringComparison.OrdinalIgnoreCase))
            throw new IOException("素材库中已存在同名文件或文件夹，原内容已保留，请更换名称。");
    }

    private string Resolve(string relative)
    {
        if(string.IsNullOrWhiteSpace(relative)||Path.IsPathRooted(relative)||relative.Split('/','\\').Any(part=>part is ".." or "." or ""))
            throw new InvalidDataException("素材路径无效。");
        var full=Path.GetFullPath(Path.Combine(RootPath,relative.Replace('/',Path.DirectorySeparatorChar)));
        if(!full.StartsWith(RootPath+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase))throw new InvalidDataException("素材路径超出素材库。");
        CheckAncestors(full);
        return full;
    }

    private static void CheckAncestors(string path)
    {
        for(var current=path;!string.IsNullOrEmpty(current);current=Path.GetDirectoryName(current))
            if((File.Exists(current)||Directory.Exists(current))&&(File.GetAttributes(current)&FileAttributes.ReparsePoint)!=0)
                throw new IOException("素材路径包含链接或重解析点，请使用普通文件夹。");
    }

    private static void CheckTree(string path)
    {
        CheckAncestors(path);
        foreach(var entry in Directory.EnumerateFileSystemEntries(path))
        {
            CheckAncestors(entry);
            if(Directory.Exists(entry))CheckTree(entry);
        }
    }

    private static void CopyTree(string source,string destination)
    {
        CheckAncestors(source);
        Directory.CreateDirectory(destination);
        foreach(var entry in Directory.EnumerateFileSystemEntries(source))
        {
            CheckAncestors(entry);
            var target=Path.Combine(destination,Path.GetFileName(entry));
            if(Directory.Exists(entry))CopyTree(entry,target);
            else File.Copy(entry,target);
        }
    }

    private static void ValidateName(string name,int limit)
    {
        var stem=name.Split('.')[0].ToUpperInvariant();
        if(string.IsNullOrWhiteSpace(name)||name!=name.Trim()||name.EndsWith('.')||name.Length>limit
            ||name.Any(character=>character<32||"<>:\"/\\|?*".Contains(character))
            ||name.StartsWith('.')||stem is "CON" or "PRN" or "AUX" or "NUL"
            ||(stem.Length==4&&(stem.StartsWith("COM")||stem.StartsWith("LPT"))&&"123456789¹²³".Contains(stem[3])))
            throw new InvalidDataException("名称不能包含 Windows 非法字符、保留名称、首尾空格或结尾句点，请修改后保存。");
    }

    private static void RequireId(string identifier)
    {
        if(string.IsNullOrWhiteSpace(identifier)||identifier.Length>160)throw new InvalidDataException("素材标识无效。");
    }

    private static string Text(JsonElement body,string name)
        =>body.TryGetProperty(name,out var value)&&value.ValueKind==JsonValueKind.String?value.GetString()??"":"";

    private static (byte[] Bytes,string Extension) DecodeImage(string data)
    {
        var comma=data.IndexOf(',');
        if(comma<0||!data[..comma].EndsWith(";base64",StringComparison.Ordinal))throw new InvalidDataException("图片内容格式无效。");
        if(data.Length-comma-1>((long)MaxImageBytes+2)/3*4)throw new InvalidDataException("单张图片不能超过 64 MB。");
        byte[] bytes;
        try{bytes=Convert.FromBase64String(data[(comma+1)..]);}
        catch(FormatException ex){throw new InvalidDataException("图片内容读取失败，请重新导入。",ex);}
        if(bytes.Length is <12 or >MaxImageBytes)throw new InvalidDataException("图片为空、损坏或超过 64 MB。");
        var header=data[..comma].ToLowerInvariant();
        var extension=header switch
        {
            "data:image/png;base64" when bytes.AsSpan().StartsWith(Convert.FromHexString("89504E470D0A1A0A"))=>".png",
            "data:image/jpeg;base64" when bytes[0]==255&&bytes[1]==216&&bytes[2]==255=>".jpg",
            "data:image/webp;base64" when Encoding.ASCII.GetString(bytes,0,4)=="RIFF"&&Encoding.ASCII.GetString(bytes,8,4)=="WEBP"=>".webp",
            "data:image/gif;base64" when Encoding.ASCII.GetString(bytes,0,3)=="GIF"=>".gif",
            "data:image/bmp;base64" when bytes[0]==66&&bytes[1]==77=>".bmp",
            "data:image/avif;base64" when Encoding.ASCII.GetString(bytes,4,4)=="ftyp"&&Encoding.ASCII.GetString(bytes,8,4) is "avif" or "avis"=>".avif",
            _=>throw new InvalidDataException("图片格式不支持或内容损坏，请导入 PNG、JPEG、WebP、GIF、BMP 或 AVIF 图片。")
        };
        return(bytes,extension);
    }

    private sealed record MoveEntry(string Source,string Destination)
    {
        public bool Undone {get;set;}
    }
    private sealed record TransactionJournal(long Revision,List<MoveEntry> Moves,string Phase="applying");
    private sealed class Transaction
    {
        private readonly MaterialLibraryService owner;
        private readonly List<MoveEntry> moves;
        private string phase="applying";
        public long Revision {get;}
        public string DirectoryPath {get;}
        public string Stage=>Path.Combine(DirectoryPath,"stage");
        public string Original=>Path.Combine(DirectoryPath,"original");
        public Transaction(MaterialLibraryService owner,string identifier,long revision)
        {
            this.owner=owner;moves=[];Revision=revision;
            DirectoryPath=owner.Resolve(".transactions/"+identifier);
            Directory.CreateDirectory(DirectoryPath);
            WriteJournal();
        }
        private Transaction(MaterialLibraryService owner,string path,TransactionJournal journal)
        {this.owner=owner;DirectoryPath=path;moves=journal.Moves;Revision=journal.Revision;phase=journal.Phase;}
        public static Transaction Load(MaterialLibraryService owner,string path)
            =>new(owner,path,JsonSerializer.Deserialize<TransactionJournal>(File.ReadAllText(Path.Combine(path,"journal.json")),Json)
                ??throw new InvalidDataException("素材同步恢复记录损坏，原文件已保留。"));
        private void WriteJournal()
        {
            var temporary=Path.Combine(DirectoryPath,"journal.pending");
            File.WriteAllText(temporary,JsonSerializer.Serialize(new TransactionJournal(Revision,moves,phase),Json),Utf8);
            File.Move(temporary,Path.Combine(DirectoryPath,"journal.json"),true);
        }
        public void Move(string source,string destination)
        {
            moves.Add(new(Path.GetRelativePath(owner.RootPath,source).Replace('\\','/'),Path.GetRelativePath(owner.RootPath,destination).Replace('\\','/')));
            WriteJournal();
            Directory.Move(source,destination);
        }
        public void Rollback()
        {
            if(phase=="rolledBack"){Cleanup();return;}
            phase="rollingBack";
            WriteJournal();
            foreach(var move in Enumerable.Reverse(moves))
            {
                if(move.Undone)continue;
                var source=owner.Resolve(move.Source);var destination=owner.Resolve(move.Destination);
                var sourceExists=Directory.Exists(source)||File.Exists(source);
                var destinationExists=Directory.Exists(destination)||File.Exists(destination);
                if(sourceExists&&destinationExists)
                    throw new IOException("素材库恢复遇到同名目录冲突，原资料及恢复副本均已保留："+DirectoryPath);
                if(!sourceExists&&!destinationExists)
                    throw new IOException("素材库恢复所需目录缺失，恢复记录已保留："+DirectoryPath);
                if(!sourceExists)Directory.Move(destination,source);
                move.Undone=true;
                WriteJournal();
            }
            phase="rolledBack";
            WriteJournal();
            Cleanup();
        }
        public void Cleanup()
        {
            try{Directory.Delete(DirectoryPath,true);}
            catch(IOException){}catch(UnauthorizedAccessException){}
        }
    }
}
