using System.Collections.ObjectModel;
using System.Reflection;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.Json.Serialization;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.ExtensionHost;

internal sealed class ExtensionRequestException : Exception
{
    public ExtensionRequestException(string code, string message) : base(message)
    {
        Code = code;
    }

    public string Code { get; }
}

internal sealed class ExtensionSession
{
    private sealed record CommandRegistration(string Id, string PageId, string Title, string ExtensionId,
        Func<ModuleContext, CancellationToken, Task> Execute);

    private sealed record RegisteredPage(string Id, string Title, string Description, string ExtensionId);

    private sealed record HookRegistration(string Id, ExtensionHookName Event, string ExtensionId,
        Func<ModuleContext, CancellationToken, Task> Execute);

    private sealed record ArgumentProviderRegistration(string Id, string ExtensionId,
        Func<EnvironmentProfile, IReadOnlyList<string>> Arguments);

    private sealed record ExtensionMetadata(string Id, string Assembly, List<string> PageIds,
        List<string> CommandIds, List<string> HookIds, List<string> ArgumentProviderIds, List<string> ServiceIds);

    private enum ExtensionHookName
    {
        BeforeLaunch,
        AfterReady,
        BeforeStop,
    }

    private sealed record LoadedService(string Id, string ExtensionId, JsonNode? Value, bool Serialized, string? Error);

    private sealed record LoadFailure(string File, string? ExtensionId, string Code, string Error);

    private readonly ProtocolWriter writer;
    private readonly JsonSerializerOptions jsonOptions = new(JsonSerializerDefaults.Web)
    {
        PropertyNameCaseInsensitive = true,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
    };

    private readonly List<ExtensionMetadata> extensions = [];
    private readonly List<RegisteredPage> pages = [];
    private readonly List<CommandRegistration> commands = [];
    private readonly List<HookRegistration> hooks = [];
    private readonly List<ArgumentProviderRegistration> argumentProviders = [];
    private readonly Dictionary<string, object> liveServices = new(StringComparer.Ordinal);
    private readonly List<LoadedService> services = [];
    private readonly List<LoadFailure> failures = [];
    private IReadOnlyDictionary<string, object> servicesView = new ReadOnlyDictionary<string, object>(
        new Dictionary<string, object>(StringComparer.Ordinal));

    private string? extensionsRoot;
    private string? dataRoot;
    private int maxFrameBytes = ExtensionProtocol.DefaultMaxFrameBytes;
    private int maxAssemblies = 128;
    private bool started;
    private bool shutdownRequested;

    public ExtensionSession(ProtocolWriter writer)
    {
        this.writer = writer;
    }

    public int MaxFrameBytes => Volatile.Read(ref maxFrameBytes);
    public bool ShutdownRequested => shutdownRequested;

    public async Task<JsonObject> HandleAsync(JsonElement request, string requestId, CancellationToken cancellationToken)
    {
        try
        {
            EnsureObject(request);
            var protocol = RequiredString(request, "protocol", "protocol_error", "扩展宿主协议版本。");
            if (!string.Equals(protocol, ExtensionProtocol.Version, StringComparison.Ordinal))
                throw new ExtensionRequestException("protocol_error", "扩展宿主协议版本不受支持。");

            var operation = RequiredString(request, "op", "invalid_request", "请求缺少 op。");
            return operation switch
            {
                "host.start" => StartHost(request),
                "host.shutdown" => ShutdownHost(),
                "catalog.get" => CatalogGet(),
                "command.execute" => await ExecuteCommandAsync(request, requestId, cancellationToken).ConfigureAwait(false),
                "hook.invoke" => await InvokeHookAsync(request, requestId, cancellationToken).ConfigureAwait(false),
                "arguments.resolve" => ResolveArguments(request, requestId, cancellationToken),
                _ => throw new ExtensionRequestException("invalid_operation", $"未知扩展宿主操作：{operation}"),
            };
        }
        catch (ExtensionRequestException exception)
        {
            return Failure(cancellationToken.IsCancellationRequested ? "cancelled" : exception.Code,
                cancellationToken.IsCancellationRequested ? "扩展宿主请求已取消。" : exception.Message);
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            return Failure("cancelled", "扩展宿主请求已取消。");
        }
        catch (Exception exception)
        {
            return Failure("internal_error", $"扩展宿主内部错误：{exception.GetType().Name}: {exception.Message}");
        }
    }

    private JsonObject StartHost(JsonElement request)
    {
        if (started)
            throw new ExtensionRequestException("invalid_operation", "扩展宿主已经启动。");

        var rootValue = RequiredString(request, "extensionsRoot", "invalid_path", "缺少扩展目录。");
        var dataValue = RequiredString(request, "dataRoot", "invalid_path", "缺少数据目录。");
        var root = CanonicalDirectory(rootValue, "扩展目录");
        var data = CanonicalDirectory(dataValue, "数据目录");
        RejectReparseDirectory(root, "扩展目录");

        var frameLimit = OptionalInt(request, "maxFrameBytes", ExtensionProtocol.DefaultMaxFrameBytes);
        if (frameLimit < ExtensionProtocol.MinMaxFrameBytes || frameLimit > ExtensionProtocol.MaxMaxFrameBytes)
            throw new ExtensionRequestException("invalid_arguments", "maxFrameBytes 超出允许范围。");
        var assemblyLimit = OptionalInt(request, "maxAssemblies", 128);
        if (assemblyLimit is < 1 or > 512)
            throw new ExtensionRequestException("invalid_arguments", "maxAssemblies 超出允许范围。");

        var assemblyValues = RequiredArray(request, "assemblies", "invalid_arguments", "缺少程序集列表。");
        if (assemblyValues.Count > assemblyLimit)
            throw new ExtensionRequestException("invalid_arguments", "程序集数量超过上限。");
        var assemblies = new List<string>();
        var seen = new HashSet<string>(OperatingSystem.IsWindows()
            ? StringComparer.OrdinalIgnoreCase
            : StringComparer.Ordinal);
        foreach (var value in assemblyValues)
        {
            if (value.ValueKind != JsonValueKind.String)
                throw new ExtensionRequestException("invalid_arguments", "程序集路径必须是字符串。");
            var assembly = DirectChildAssembly(root, value.GetString()!, seen);
            assemblies.Add(assembly);
        }

        maxFrameBytes = frameLimit;
        maxAssemblies = assemblyLimit;
        extensionsRoot = root;
        dataRoot = data;
        LoadAssemblies(assemblies);
        started = true;
        return Success(BuildCatalog());
    }

    private JsonObject ShutdownHost()
    {
        shutdownRequested = true;
        return Success(new JsonObject { ["shutdown"] = true });
    }

    private JsonObject CatalogGet()
    {
        EnsureStarted();
        return Success(BuildCatalog());
    }

    private async Task<JsonObject> ExecuteCommandAsync(JsonElement request, string requestId,
        CancellationToken cancellationToken)
    {
        EnsureStarted();
        var commandId = RequiredString(request, "commandId", "invalid_arguments", "缺少扩展命令 ID。");
        var command = commands.FirstOrDefault(item => item.Id == commandId)
            ?? throw new ExtensionRequestException("command_not_found", $"扩展命令不存在：{commandId}");
        var profile = ParseProfile(request, allowNull: true);
        var context = CreateContext(profile, requestId, command.ExtensionId, commandId, null);

        EmitEvent(new JsonObject
        {
            ["type"] = "extension.command.started",
            ["requestId"] = requestId,
            ["commandId"] = command.Id,
            ["pageId"] = command.PageId,
            ["extensionId"] = command.ExtensionId,
        });
        try
        {
            await command.Execute(context, cancellationToken).ConfigureAwait(false);
            cancellationToken.ThrowIfCancellationRequested();
            EmitEvent(new JsonObject
            {
                ["type"] = "extension.command.finished",
                ["requestId"] = requestId,
                ["commandId"] = command.Id,
                ["extensionId"] = command.ExtensionId,
                ["ok"] = true,
            });
            return Success(new JsonObject
            {
                ["commandId"] = command.Id,
                ["pageId"] = command.PageId,
            });
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            EmitEvent(new JsonObject
            {
                ["type"] = "extension.command.finished",
                ["requestId"] = requestId,
                ["commandId"] = command.Id,
                ["extensionId"] = command.ExtensionId,
                ["ok"] = false,
                ["code"] = "cancelled",
            });
            throw;
        }
        catch (Exception exception)
        {
            var message = $"扩展命令执行失败：{command.Id}: {exception.GetType().Name}: {exception.Message}";
            EmitEvent(new JsonObject
            {
                ["type"] = "extension.command.finished",
                ["requestId"] = requestId,
                ["commandId"] = command.Id,
                ["extensionId"] = command.ExtensionId,
                ["ok"] = false,
                ["code"] = "command_failed",
                ["error"] = message,
            });
            throw new ExtensionRequestException("command_failed", message);
        }
    }

    private async Task<JsonObject> InvokeHookAsync(JsonElement request, string requestId,
        CancellationToken cancellationToken)
    {
        EnsureStarted();
        var eventName = RequiredString(request, "event", "invalid_arguments", "缺少扩展钩子事件。");
        var hookEvent = ParseHookName(eventName);
        var profile = ParseProfile(request, allowNull: true);
        var selected = hooks.Where(item => item.Event == hookEvent).ToList();
        var hookIds = new JsonArray();

        foreach (var hook in selected)
        {
            cancellationToken.ThrowIfCancellationRequested();
            var context = CreateContext(profile, requestId, hook.ExtensionId, null, hook.Id);
            EmitEvent(new JsonObject
            {
                ["type"] = "extension.hook.started",
                ["requestId"] = requestId,
                ["event"] = HookName(hook.Event),
                ["hookId"] = hook.Id,
                ["extensionId"] = hook.ExtensionId,
            });
            try
            {
                await hook.Execute(context, cancellationToken).ConfigureAwait(false);
                cancellationToken.ThrowIfCancellationRequested();
                hookIds.Add(hook.Id);
                EmitEvent(new JsonObject
                {
                    ["type"] = "extension.hook.finished",
                    ["requestId"] = requestId,
                    ["event"] = HookName(hook.Event),
                    ["hookId"] = hook.Id,
                    ["extensionId"] = hook.ExtensionId,
                    ["ok"] = true,
                });
            }
            catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
            {
                EmitEvent(new JsonObject
                {
                    ["type"] = "extension.hook.finished",
                    ["requestId"] = requestId,
                    ["event"] = HookName(hook.Event),
                    ["hookId"] = hook.Id,
                    ["extensionId"] = hook.ExtensionId,
                    ["ok"] = false,
                    ["code"] = "cancelled",
                });
                throw;
            }
            catch (Exception exception)
            {
                var message = $"扩展钩子执行失败：{hook.Id}: {exception.GetType().Name}: {exception.Message}";
                EmitEvent(new JsonObject
                {
                    ["type"] = "extension.hook.finished",
                    ["requestId"] = requestId,
                    ["event"] = HookName(hook.Event),
                    ["hookId"] = hook.Id,
                    ["extensionId"] = hook.ExtensionId,
                    ["ok"] = false,
                    ["code"] = "hook_failed",
                    ["error"] = message,
                });
                throw new ExtensionRequestException("hook_failed", message);
            }
        }

        return Success(new JsonObject
        {
            ["event"] = HookName(hookEvent),
            ["count"] = hookIds.Count,
            ["hookIds"] = hookIds,
        });
    }

    private JsonObject ResolveArguments(JsonElement request, string requestId, CancellationToken cancellationToken)
    {
        EnsureStarted();
        var profile = ParseProfile(request, allowNull: false)
            ?? throw new ExtensionRequestException("invalid_profile", "扩展参数提供器需要环境配置。");
        var providerIds = new JsonArray();
        var arguments = new JsonArray();
        foreach (var provider in argumentProviders)
        {
            cancellationToken.ThrowIfCancellationRequested();
            IReadOnlyList<string> values;
            try
            {
                values = provider.Arguments(profile)
                    ?? throw new InvalidOperationException("参数提供器返回了 null。");
            }
            catch (Exception exception) when (exception is not OperationCanceledException)
            {
                throw new ExtensionRequestException("argument_provider_failed",
                    $"扩展参数提供器失败：{provider.Id}: {exception.GetType().Name}: {exception.Message}");
            }
            foreach (var value in values)
            {
                if (value is null)
                    throw new ExtensionRequestException("argument_provider_failed",
                        $"扩展参数提供器返回了 null 参数：{provider.Id}");
                arguments.Add(value);
            }
            providerIds.Add(provider.Id);
        }

        EmitEvent(new JsonObject
        {
            ["type"] = "extension.arguments.resolved",
            ["requestId"] = requestId,
            ["providerIds"] = providerIds.DeepClone(),
            ["count"] = arguments.Count,
        });
        return Success(new JsonObject
        {
            ["providerIds"] = providerIds,
            ["arguments"] = arguments,
        });
    }

    private ModuleContext CreateContext(EnvironmentProfile? profile, string requestId, string extensionId,
        string? commandId, string? hookId)
    {
        return new ModuleContext(profile, dataRoot!, message =>
        {
            var text = message ?? string.Empty;
            if (text.Length > ExtensionProtocol.MaxLogCharacters)
                text = text[..ExtensionProtocol.MaxLogCharacters] + "…";
            var logEvent = new JsonObject
            {
                ["type"] = "extension.log",
                ["requestId"] = requestId,
                ["extensionId"] = extensionId,
                ["operation"] = commandId is null ? "hook" : "command",
                ["message"] = text,
            };
            if (commandId is not null)
                logEvent["commandId"] = commandId;
            if (hookId is not null)
                logEvent["hookId"] = hookId;
            EmitEvent(logEvent);
        })
        {
            Services = servicesView,
        };
    }

    private EnvironmentProfile? ParseProfile(JsonElement request, bool allowNull)
    {
        if (!request.TryGetProperty("profile", out var value) || value.ValueKind == JsonValueKind.Null)
        {
            if (allowNull)
                return null;
            throw new ExtensionRequestException("invalid_profile", "缺少环境配置。");
        }
        if (value.ValueKind != JsonValueKind.Object)
            throw new ExtensionRequestException("invalid_profile", "环境配置必须是 JSON 对象。");
        try
        {
            return JsonSerializer.Deserialize<EnvironmentProfile>(value.GetRawText(), jsonOptions)
                ?? throw new ExtensionRequestException("invalid_profile", "环境配置不能为空。");
        }
        catch (ExtensionRequestException)
        {
            throw;
        }
        catch (JsonException exception)
        {
            throw new ExtensionRequestException("invalid_profile", $"环境配置格式无效：{exception.Message}");
        }
    }

    private void LoadAssemblies(IEnumerable<string> assemblies)
    {
        foreach (var assemblyPath in assemblies)
        {
            Assembly assembly;
            Type[] types;
            try
            {
                assembly = Assembly.LoadFrom(assemblyPath);
                types = assembly.GetTypes();
            }
            catch (Exception exception)
            {
                AddFailure(assemblyPath, null, "extension_load_failed", Describe(exception));
                continue;
            }

            var moduleTypes = types
                .Where(type => !type.IsAbstract && !type.IsInterface
                    && typeof(ILauncherModule).IsAssignableFrom(type))
                .OrderBy(type => type.FullName, StringComparer.Ordinal)
                .ToList();
            if (moduleTypes.Count == 0)
            {
                EmitEvent(new JsonObject
                {
                    ["type"] = "extension.ignored",
                    ["assembly"] = assemblyPath,
                    ["reason"] = "no_launcher_module",
                });
                continue;
            }

            foreach (var type in moduleTypes)
                LoadModule(type, assemblyPath);
        }
    }

    private void LoadModule(Type type, string assemblyPath)
    {
        string? extensionId = null;
        try
        {
            if (Activator.CreateInstance(type) is not ILauncherModule module)
                throw new InvalidOperationException("扩展模块没有可用的无参构造函数。");
            extensionId = module.Id?.Trim();
            if (string.IsNullOrWhiteSpace(extensionId))
                throw new InvalidOperationException("扩展模块 ID 为空。");
            if (extensions.Any(item => item.Id == extensionId))
                throw new InvalidOperationException($"扩展模块 ID 重复：{extensionId}");

            var staging = BuildSnapshotRegistry();
            module.Register(staging);

            var knownPages = pages.Select(item => item.Id).ToHashSet(StringComparer.Ordinal);
            var knownCommands = commands.Select(item => item.Id).ToHashSet(StringComparer.Ordinal);
            var knownHooks = hooks.Select(item => item.Id).ToHashSet(StringComparer.Ordinal);
            var knownProviders = argumentProviders.Select(item => item.Id).ToHashSet(StringComparer.Ordinal);
            var knownServices = liveServices.Keys.ToHashSet(StringComparer.Ordinal);

            var newPages = staging.Pages.Where(item => !knownPages.Contains(item.Id)).ToList();
            var newCommands = staging.Commands.Where(item => !knownCommands.Contains(item.Id)).ToList();
            var newHooks = staging.Hooks.Where(item => !knownHooks.Contains(item.Id)).ToList();
            var newProviders = staging.ArgumentProviders.Where(item => !knownProviders.Contains(item.Id)).ToList();
            var newServices = staging.Services.Where(item => !knownServices.Contains(item.Key)).ToList();

            var metadata = new ExtensionMetadata(extensionId, assemblyPath,
                newPages.Select(item => item.Id).ToList(),
                newCommands.Select(item => item.Id).ToList(),
                newHooks.Select(item => item.Id).ToList(),
                newProviders.Select(item => item.Id).ToList(),
                newServices.Select(item => item.Key).ToList());

            foreach (var page in newPages)
                pages.Add(new RegisteredPage(page.Id, page.Title, page.Description, extensionId));
            foreach (var command in newCommands)
                commands.Add(new CommandRegistration(command.Id, command.PageId, command.Title, extensionId, command.Execute));
            foreach (var hook in newHooks)
                hooks.Add(new HookRegistration(hook.Id, ToHookName(hook.Event), extensionId, hook.Execute));
            foreach (var provider in newProviders)
                argumentProviders.Add(new ArgumentProviderRegistration(provider.Id, extensionId, provider.Arguments));
            foreach (var service in newServices)
            {
                liveServices[service.Key] = service.Value;
                services.Add(SerializeService(service.Key, extensionId, service.Value));
            }
            servicesView = new ReadOnlyDictionary<string, object>(
                new Dictionary<string, object>(liveServices, StringComparer.Ordinal));
            extensions.Add(metadata);

            EmitEvent(new JsonObject
            {
                ["type"] = "extension.loaded",
                ["extensionId"] = extensionId,
                ["assembly"] = assemblyPath,
                ["pages"] = metadata.PageIds.Count,
                ["commands"] = metadata.CommandIds.Count,
                ["hooks"] = metadata.HookIds.Count,
                ["argumentProviders"] = metadata.ArgumentProviderIds.Count,
                ["services"] = metadata.ServiceIds.Count,
            });
        }
        catch (Exception exception)
        {
            AddFailure(assemblyPath, extensionId, "extension_load_failed", Describe(exception));
        }
    }

    private ModuleRegistry BuildSnapshotRegistry()
    {
        var registry = new ModuleRegistry();
        foreach (var page in pages)
            registry.AddPage(new ModulePage(page.Id, page.Title, page.Description));
        foreach (var command in commands)
            registry.AddCommand(new ModuleCommand(command.Id, command.PageId, command.Title, command.Execute));
        foreach (var hook in hooks)
            registry.AddHook(new ModuleHook(hook.Id, ToModuleEvent(hook.Event), hook.Execute));
        foreach (var provider in argumentProviders)
            registry.AddArgumentProvider(new ModuleArgumentProvider(provider.Id, provider.Arguments));
        foreach (var (id, value) in liveServices)
            registry.AddService(id, value);
        return registry;
    }

    private LoadedService SerializeService(string id, string extensionId, object value)
    {
        try
        {
            var node = JsonSerializer.SerializeToNode(value, value.GetType(), jsonOptions);
            return new LoadedService(id, extensionId, node, true, null);
        }
        catch (Exception exception)
        {
            return new LoadedService(id, extensionId, null, false, Describe(exception));
        }
    }

    private void AddFailure(string file, string? extensionId, string code, string error)
    {
        var failure = new LoadFailure(file, extensionId, code, error);
        failures.Add(failure);
        var value = new JsonObject
        {
            ["type"] = "extension.failed",
            ["file"] = file,
            ["code"] = code,
            ["error"] = error,
        };
        if (!string.IsNullOrWhiteSpace(extensionId))
            value["extensionId"] = extensionId;
        EmitEvent(value);
    }

    private JsonObject BuildCatalog()
    {
        return new JsonObject
        {
            ["protocol"] = ExtensionProtocol.Version,
            ["hostPid"] = Environment.ProcessId,
            ["extensions"] = new JsonArray(extensions.Select(ToJson).ToArray()),
            ["pages"] = new JsonArray(pages.Select(item => (JsonNode?)new JsonObject
            {
                ["id"] = item.Id,
                ["title"] = item.Title,
                ["description"] = item.Description,
                ["extensionId"] = item.ExtensionId,
            }).ToArray()),
            ["commands"] = new JsonArray(commands.Select(item => (JsonNode?)new JsonObject
            {
                ["id"] = item.Id,
                ["pageId"] = item.PageId,
                ["title"] = item.Title,
                ["extensionId"] = item.ExtensionId,
            }).ToArray()),
            ["hooks"] = new JsonArray(hooks.Select(item => (JsonNode?)new JsonObject
            {
                ["id"] = item.Id,
                ["event"] = HookName(item.Event),
                ["extensionId"] = item.ExtensionId,
            }).ToArray()),
            ["argumentProviders"] = new JsonArray(argumentProviders.Select(item => (JsonNode?)new JsonObject
            {
                ["id"] = item.Id,
                ["extensionId"] = item.ExtensionId,
            }).ToArray()),
            ["services"] = new JsonArray(services.Select(item => (JsonNode?)new JsonObject
            {
                ["id"] = item.Id,
                ["extensionId"] = item.ExtensionId,
                ["serialized"] = item.Serialized,
                ["value"] = item.Value?.DeepClone(),
                ["error"] = item.Error,
            }).ToArray()),
            ["serviceErrors"] = new JsonArray(services.Where(item => !item.Serialized)
                .Select(item => (JsonNode?)new JsonObject
                {
                    ["serviceId"] = item.Id,
                    ["extensionId"] = item.ExtensionId,
                    ["error"] = item.Error,
                }).ToArray()),
            ["failures"] = new JsonArray(failures.Select(item => (JsonNode?)new JsonObject
            {
                ["file"] = item.File,
                ["extensionId"] = item.ExtensionId,
                ["code"] = item.Code,
                ["error"] = item.Error,
            }).ToArray()),
        };
    }

    private static JsonObject ToJson(ExtensionMetadata item)
    {
        return new JsonObject
        {
            ["id"] = item.Id,
            ["assembly"] = item.Assembly,
            ["pageIds"] = StringArray(item.PageIds),
            ["commandIds"] = StringArray(item.CommandIds),
            ["hookIds"] = StringArray(item.HookIds),
            ["argumentProviderIds"] = StringArray(item.ArgumentProviderIds),
            ["serviceIds"] = StringArray(item.ServiceIds),
        };
    }

    private static JsonArray StringArray(IEnumerable<string> values)
    {
        return new JsonArray(values.Select(value => (JsonNode?)JsonValue.Create(value)).ToArray());
    }

    private void EmitEvent(JsonObject value)
    {
        var frame = new JsonObject
        {
            ["protocol"] = ExtensionProtocol.Version,
            ["type"] = "event",
            ["event"] = value,
        };
        writer.WriteEvent(frame, MaxFrameBytes);
    }

    private static JsonObject Success(JsonObject result)
    {
        return new JsonObject
        {
            ["protocol"] = ExtensionProtocol.Version,
            ["id"] = string.Empty,
            ["ok"] = true,
            ["result"] = result,
        };
    }

    private static JsonObject Failure(string code, string error)
    {
        return new JsonObject
        {
            ["protocol"] = ExtensionProtocol.Version,
            ["id"] = string.Empty,
            ["ok"] = false,
            ["code"] = code,
            ["error"] = error,
        };
    }

    private void EnsureStarted()
    {
        if (!started)
            throw new ExtensionRequestException("host_not_initialized", "扩展宿主尚未初始化。");
    }

    private static void EnsureObject(JsonElement value)
    {
        if (value.ValueKind != JsonValueKind.Object)
            throw new ExtensionRequestException("invalid_request", "扩展宿主请求必须是 JSON 对象。");
    }

    private static string RequiredString(JsonElement request, string property, string code, string message)
    {
        if (!request.TryGetProperty(property, out var value) || value.ValueKind != JsonValueKind.String)
            throw new ExtensionRequestException(code, message);
        var text = value.GetString();
        if (string.IsNullOrWhiteSpace(text))
            throw new ExtensionRequestException(code, message);
        return text;
    }

    private static int OptionalInt(JsonElement request, string property, int fallback)
    {
        if (!request.TryGetProperty(property, out var value) || value.ValueKind == JsonValueKind.Null)
            return fallback;
        if (value.ValueKind != JsonValueKind.Number || !value.TryGetInt32(out var number))
            throw new ExtensionRequestException("invalid_arguments", $"{property} 必须是整数。");
        return number;
    }

    private static List<JsonElement> RequiredArray(JsonElement request, string property, string code, string message)
    {
        if (!request.TryGetProperty(property, out var value) || value.ValueKind != JsonValueKind.Array)
            throw new ExtensionRequestException(code, message);
        return value.EnumerateArray().Select(item => item.Clone()).ToList();
    }

    private static string CanonicalDirectory(string value, string label)
    {
        string path;
        try
        {
            path = Path.GetFullPath(value);
        }
        catch (Exception exception)
        {
            throw new ExtensionRequestException("invalid_path", $"{label}不是有效路径：{exception.Message}");
        }
        if (!Directory.Exists(path))
            throw new ExtensionRequestException("invalid_path", $"{label}不存在。");
        return Path.TrimEndingDirectorySeparator(path);
    }

    private static void RejectReparseDirectory(string root, string label)
    {
        var attributes = File.GetAttributes(root);
        if ((attributes & FileAttributes.ReparsePoint) != 0)
            throw new ExtensionRequestException("invalid_path", $"{label}不能是符号链接或重解析点。");
    }

    private static string DirectChildAssembly(string root, string value, HashSet<string> seen)
    {
        string path;
        try
        {
            path = Path.GetFullPath(value);
        }
        catch (Exception exception)
        {
            throw new ExtensionRequestException("invalid_path", $"扩展程序集路径无效：{exception.Message}");
        }
        var parent = Path.GetDirectoryName(path);
        var comparison = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
        if (!string.Equals(Path.TrimEndingDirectorySeparator(parent ?? string.Empty), root, comparison))
            throw new ExtensionRequestException("unsafe_assembly", "扩展程序集必须直接位于认可的扩展目录。");
        if (!string.Equals(Path.GetExtension(path), ".dll", StringComparison.OrdinalIgnoreCase))
            throw new ExtensionRequestException("unsafe_assembly", "扩展程序集必须是 .dll 文件。");
        if (!File.Exists(path))
            throw new ExtensionRequestException("invalid_path", "扩展程序集不存在。");
        if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
            throw new ExtensionRequestException("unsafe_assembly", "扩展程序集不能是符号链接或重解析点。");
        if (!seen.Add(path))
            throw new ExtensionRequestException("invalid_arguments", "扩展程序集列表包含重复项。");
        return path;
    }

    private static ExtensionHookName ParseHookName(string value)
    {
        return value switch
        {
            "beforeLaunch" => ExtensionHookName.BeforeLaunch,
            "afterReady" => ExtensionHookName.AfterReady,
            "beforeStop" => ExtensionHookName.BeforeStop,
            _ => throw new ExtensionRequestException("invalid_arguments", $"未知扩展钩子事件：{value}"),
        };
    }

    private static ExtensionHookName ToHookName(ModuleEvent value)
    {
        return value switch
        {
            ModuleEvent.BeforeLaunch => ExtensionHookName.BeforeLaunch,
            ModuleEvent.AfterReady => ExtensionHookName.AfterReady,
            ModuleEvent.BeforeStop => ExtensionHookName.BeforeStop,
            _ => throw new InvalidOperationException($"未知托管扩展钩子事件：{value}"),
        };
    }

    private static ModuleEvent ToModuleEvent(ExtensionHookName value)
    {
        return value switch
        {
            ExtensionHookName.BeforeLaunch => ModuleEvent.BeforeLaunch,
            ExtensionHookName.AfterReady => ModuleEvent.AfterReady,
            ExtensionHookName.BeforeStop => ModuleEvent.BeforeStop,
            _ => throw new InvalidOperationException($"未知扩展钩子事件：{value}"),
        };
    }

    private static string HookName(ExtensionHookName value)
    {
        return value switch
        {
            ExtensionHookName.BeforeLaunch => "beforeLaunch",
            ExtensionHookName.AfterReady => "afterReady",
            ExtensionHookName.BeforeStop => "beforeStop",
            _ => "beforeLaunch",
        };
    }

    private static string Describe(Exception exception)
    {
        if (exception is TargetInvocationException { InnerException: not null } invocation)
        {
            var inner = invocation.InnerException;
            if (inner is not null)
                exception = inner;
        }
        if (exception is ReflectionTypeLoadException typeLoad)
        {
            var details = string.Join("; ", typeLoad.LoaderExceptions
                .Where(item => item is not null)
                .Select(item => item!.Message));
            return $"{typeLoad.GetType().Name}: {typeLoad.Message}: {details}";
        }
        return $"{exception.GetType().Name}: {exception.Message}";
    }
}
