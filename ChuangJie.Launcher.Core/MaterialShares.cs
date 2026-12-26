using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace ChuangJie.Launcher.Core;

public sealed record ShareSelection(bool All, Dictionary<string,bool> Categories, Dictionary<string,bool> Materials)
{
    public static ShareSelection Empty => new(false, [], []);

    public MaterialLibrary Apply(MaterialLibrary library)
    {
        var categories = library.Categories.ToDictionary(category => category.Id);
        var selection = new Dictionary<string,bool>(StringComparer.Ordinal);
        bool IncludesCategory(string id)
        {
            if (id.Length == 0) return All;
            if (selection.TryGetValue(id, out var cached)) return cached;
            var chain = new Stack<string>();
            while (id.Length != 0 && !selection.TryGetValue(id, out _) && !Categories.ContainsKey(id))
            {
                chain.Push(id);
                id = categories[id].Parent;
            }
            var included = id.Length == 0 ? All : selection.TryGetValue(id,out var inherited) ? inherited : Categories[id];
            foreach (var ancestor in chain) selection[ancestor] = included;
            return included;
        }

        var materials = library.Materials.Where(material =>
            Materials.TryGetValue(material.Id,out var included) ? included : IncludesCategory(material.CategoryId)).ToList();
        var visible = new HashSet<string>(StringComparer.Ordinal);
        void IncludeAncestors(string id)
        {
            while (id.Length != 0 && visible.Add(id)) id = categories[id].Parent;
        }
        foreach (var category in library.Categories)
            if (IncludesCategory(category.Id)) IncludeAncestors(category.Id);
        foreach (var item in materials) IncludeAncestors(item.CategoryId);
        return library with { Categories = library.Categories.Where(category => visible.Contains(category.Id)).ToList(), Materials = materials };
    }
}

public sealed record ShareDefaults(ShareSelection Selection, int Duration, string Unit, string Note, string? ProtectedPassword)
{
    public static ShareDefaults Empty => new(ShareSelection.Empty, 1, "hours", "", null);
}

public sealed record MaterialShare(string Token, ShareSelection Selection, DateTimeOffset ExpiresAt, string Note,
    string? Salt, string? PasswordHash, bool Cancelled = false)
{
    public bool HasPassword => PasswordHash != null;

    public bool VerifyPassword(string password) => Salt != null && PasswordHash != null && password.Length <= 256 &&
        CryptographicOperations.FixedTimeEquals(Convert.FromBase64String(PasswordHash), HashPassword(password, Convert.FromBase64String(Salt)));

    internal static byte[] HashPassword(string password, byte[] salt) =>
        Rfc2898DeriveBytes.Pbkdf2(password, salt, 600_000, HashAlgorithmName.SHA256, 32);
}

public sealed class MaterialShareStore(string directory, Func<string,string> protect, Func<string,string> unprotect)
{
    private sealed record State(int Version, List<MaterialShare> Shares, ShareDefaults Defaults);
    private static readonly JsonSerializerOptions Json = new(JsonSerializerDefaults.Web);
    private readonly object gate = new();
    private readonly string path = Path.Combine(directory,"shares.json");

    public (List<MaterialShare> Shares, ShareDefaults Defaults) List() =>
        Access(state => (state.Shares,state.Defaults));

    public MaterialShare? Find(string token) =>
        Access(state => state.Shares.Find(share => share.Token == token && !share.Cancelled));

    public MaterialShare Create(ShareSelection selection, int duration, string unit, string note, string? password, bool reusePassword)
    {
        if (duration <= 0 || unit is not ("minutes" or "hours") || note.Length > 4000 || password?.Length > 256)
            throw new InvalidDataException("请检查分享时长、密码和备注。");
        return Access(state =>
        {
            var now = DateTimeOffset.UtcNow;
            var lifetime = unit == "hours" ? TimeSpan.FromHours(duration) : TimeSpan.FromMinutes(duration);
            if (lifetime > DateTimeOffset.MaxValue - now) throw new InvalidDataException("分享时长过长。");
            var protectedPassword = state.Defaults.ProtectedPassword;
            if (reusePassword && protectedPassword == null) throw new InvalidDataException("上次分享没有可沿用的密码。");
            var secret = reusePassword ? unprotect(protectedPassword!) : password;
            var salt = string.IsNullOrEmpty(secret) ? null : RandomNumberGenerator.GetBytes(16);
            var share = new MaterialShare(Convert.ToHexStringLower(RandomNumberGenerator.GetBytes(24)),selection,now.Add(lifetime),note,
                salt == null ? null : Convert.ToBase64String(salt),
                salt == null ? null : Convert.ToBase64String(MaterialShare.HashPassword(secret!,salt)));
            Save(state with { Shares = [..state.Shares, share], Defaults = new(selection,duration,unit,note,
                salt == null ? null : reusePassword ? protectedPassword : protect(secret!)) });
            return share;
        });
    }

    public void Change(string token, string action, ShareSelection? selection = null)
    {
        Access(state =>
        {
            var index = state.Shares.FindIndex(share => share.Token == token);
            if (index < 0) throw new InvalidDataException("分享已过期或已删除。");
            var share = state.Shares[index];
            switch (action)
            {
                case "cancel": state.Shares[index] = share with { Cancelled = true }; break;
                case "delete": state.Shares.RemoveAt(index); break;
                case "edit" when !share.Cancelled && selection != null:
                    state.Shares[index] = share with { Selection = selection };
                    if (index == state.Shares.Count - 1) state = state with { Defaults = state.Defaults with { Selection = selection } };
                    break;
                default: throw new InvalidDataException("该分享无法执行此操作。");
            }
            Save(state);
            return true;
        });
    }

    private T Access<T>(Func<State,T> action)
    {
        lock (gate)
        {
            var state = File.Exists(path)
                ? JsonSerializer.Deserialize<State>(File.ReadAllText(path),Json) ?? throw new InvalidDataException("分享记录损坏。")
                : new State(1, [], ShareDefaults.Empty);
            if (state.Version != 1) throw new InvalidDataException("分享记录版本不受支持。");
            if (state.Shares.RemoveAll(share => share.ExpiresAt <= DateTimeOffset.UtcNow) > 0) Save(state);
            return action(state);
        }
    }

    private void Save(State state)
    {
        Directory.CreateDirectory(directory);
        var pending = Path.Combine(directory,$"{Guid.NewGuid():N}.pending");
        try
        {
            File.WriteAllText(pending,JsonSerializer.Serialize(state,Json),Encoding.UTF8);
            File.Move(pending,path,true);
        }
        finally { File.Delete(pending); }
    }
}
