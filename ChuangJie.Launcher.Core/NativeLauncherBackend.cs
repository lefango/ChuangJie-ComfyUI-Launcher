using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;

namespace ChuangJie.Launcher.Core;

internal static class NativeLauncherBackend
{
    private const uint ExpectedAbiVersion = 1;
    private const string LibraryFileName = "ChuangJie.Launcher.Native.dll";
    private static readonly object Sync = new();
    private static NativeBinding? binding;

    internal static string LibraryPath => Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, LibraryFileName));

    internal static bool NativeAvailable
    {
        get
        {
            if (!File.Exists(LibraryPath)) return false;
            try { EnsureAvailable(); return true; }
            catch { return false; }
        }
    }

    internal static void EnsureAvailable() => _ = GetBinding();

    internal static NativeProcessPreparation PrepareProcess(IReadOnlyList<string> arguments, IReadOnlyDictionary<string, string?>? environment)
    {
        ArgumentNullException.ThrowIfNull(arguments);
        var requestEnvironment = environment ?? new Dictionary<string, string?>();
        using var response = Invoke(JsonSerializer.Serialize(new { op = "process.prepare", arguments, environment = requestEnvironment }));
        var root = response.RootElement;
        var preparedArguments = ReadStringArray(root, "arguments");
        var preparedEnvironment = ReadEnvironment(root, environment);
        var pipInstall = root.TryGetProperty("pipInstall", out var pipValue) && pipValue.ValueKind == JsonValueKind.True;
        return new NativeProcessPreparation(preparedArguments, preparedEnvironment, pipInstall);
    }

    internal static NativeConfigRead ConfigRead(string path)
    {
        ArgumentNullException.ThrowIfNull(path);
        using var response = Invoke(JsonSerializer.Serialize(new { op = "config.read", path }));
        var root = response.RootElement;
        var exists = root.TryGetProperty("exists", out var existsValue) && existsValue.ValueKind == JsonValueKind.True;
        if (!exists) return new NativeConfigRead(false, null);
        if (!root.TryGetProperty("content", out var contentValue) || contentValue.ValueKind != JsonValueKind.String)
            throw new InvalidOperationException("Native config.read 响应缺少 content 字段。");
        return new NativeConfigRead(true, contentValue.GetString());
    }

    internal static void ConfigSave(string path, string content)
    {
        ArgumentNullException.ThrowIfNull(path);
        ArgumentNullException.ThrowIfNull(content);
        using var response = Invoke(JsonSerializer.Serialize(new { op = "config.save", path, content }));
    }

    private static JsonDocument Invoke(string request)
    {
        var native = GetBinding();
        var requestBytes = Encoding.UTF8.GetBytes(request + "\0");
        var requestPointer = Marshal.AllocHGlobal(requestBytes.Length);
        try
        {
            Marshal.Copy(requestBytes, 0, requestPointer, requestBytes.Length);
            var responsePointer = native.Invoke(requestPointer, out var responseSize);
            if (responsePointer == IntPtr.Zero) throw new InvalidOperationException("Native 后端没有返回响应。");
            try
            {
                var size = responseSize.ToUInt64();
                if (size > int.MaxValue) throw new InvalidOperationException("Native 后端响应过大。");
                var responseBytes = new byte[(int)size];
                if (responseBytes.Length > 0) Marshal.Copy(responsePointer, responseBytes, 0, responseBytes.Length);
                var response = JsonDocument.Parse(responseBytes);
                ValidateResponse(response.RootElement);
                return response;
            }
            finally { native.Free(responsePointer); }
        }
        finally { Marshal.FreeHGlobal(requestPointer); }
    }

    private static void ValidateResponse(JsonElement root)
    {
        if (!root.TryGetProperty("ok", out var ok) || ok.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
            throw new InvalidOperationException("Native 后端响应缺少 ok 字段。");
        if (ok.GetBoolean()) return;
        var code = root.TryGetProperty("code", out var codeValue) && codeValue.ValueKind == JsonValueKind.String ? codeValue.GetString() : "native_error";
        var message = root.TryGetProperty("message", out var messageValue) && messageValue.ValueKind == JsonValueKind.String ? messageValue.GetString() : "Native 后端请求失败。";
        if (code == "io_error") throw new IOException(message ?? "Native 后端请求失败。");
        throw new NativeLauncherException(code ?? "native_error", message ?? "Native 后端请求失败。");
    }

    private static IReadOnlyList<string> ReadStringArray(JsonElement root, string propertyName)
    {
        if (!root.TryGetProperty(propertyName, out var property) || property.ValueKind != JsonValueKind.Array)
            throw new InvalidOperationException($"Native process.prepare 响应缺少 {propertyName} 字段。");
        var result = new List<string>(property.GetArrayLength());
        foreach (var item in property.EnumerateArray())
        {
            if (item.ValueKind != JsonValueKind.String) throw new InvalidOperationException($"Native process.prepare 的 {propertyName} 含有非字符串值。");
            result.Add(item.GetString() ?? string.Empty);
        }
        return result;
    }

    private static IReadOnlyDictionary<string, string?> ReadEnvironment(JsonElement root, IReadOnlyDictionary<string, string?>? inputEnvironment)
    {
        if (!root.TryGetProperty("environment", out var property) || property.ValueKind != JsonValueKind.Object)
            throw new InvalidOperationException("Native process.prepare 响应缺少 environment 字段。");
        var result = new Dictionary<string, string?>(StringComparer.OrdinalIgnoreCase);
        if (inputEnvironment is not null)
            foreach (var (key, value) in inputEnvironment)
                if (value is null) result[key] = null;
        foreach (var item in property.EnumerateObject())
        {
            if (item.Value.ValueKind == JsonValueKind.Null) { result[item.Name] = null; continue; }
            if (item.Value.ValueKind != JsonValueKind.String) throw new InvalidOperationException("Native process.prepare 的 environment 含有非字符串值。");
            result[item.Name] = item.Value.GetString();
        }
        return result;
    }

    private static NativeBinding GetBinding()
    {
        lock (Sync)
        {
            if (binding is not null) return binding;
            var path = LibraryPath;
            if (!File.Exists(path)) throw new DllNotFoundException($"找不到 Native 后端：{path}");
            var handle = NativeLibrary.Load(path);
            try
            {
                var version = Marshal.GetDelegateForFunctionPointer<AbiVersionDelegate>(NativeLibrary.GetExport(handle, "cj_launcher_abi_version"));
                var invoke = Marshal.GetDelegateForFunctionPointer<InvokeDelegate>(NativeLibrary.GetExport(handle, "cj_launcher_invoke"));
                var free = Marshal.GetDelegateForFunctionPointer<FreeDelegate>(NativeLibrary.GetExport(handle, "cj_launcher_free"));
                var actualVersion = version();
                if (actualVersion != ExpectedAbiVersion) throw new InvalidOperationException($"Native ABI 版本不匹配，期望 {ExpectedAbiVersion}，实际 {actualVersion}。");
                binding = new NativeBinding(handle, invoke, free);
                return binding;
            }
            catch { NativeLibrary.Free(handle); throw; }
        }
    }

    private sealed record NativeBinding(IntPtr Handle, InvokeDelegate Invoke, FreeDelegate Free);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate uint AbiVersionDelegate();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate IntPtr InvokeDelegate(IntPtr request, out UIntPtr responseSize);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate void FreeDelegate(IntPtr pointer);
}

internal sealed record NativeProcessPreparation(IReadOnlyList<string> Arguments, IReadOnlyDictionary<string, string?> Environment, bool PipInstall);
internal sealed record NativeConfigRead(bool Exists, string? Content);
internal sealed class NativeLauncherException(string code, string message) : InvalidOperationException($"Native 后端错误 [{code}]：{message}")
{
    internal string Code { get; } = code;
    internal string NativeMessage { get; } = message;
}
