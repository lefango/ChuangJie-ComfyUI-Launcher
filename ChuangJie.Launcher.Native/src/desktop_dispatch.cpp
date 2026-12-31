#include "desktop_dispatch.hpp"

#include "attention_catalog.hpp"
#include "component_catalog.hpp"
#include "mirror_tests.hpp"
#include "network_transport.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStorageInfo>
#include <QUrl>

namespace cj::native {
namespace {

bool succeeded(const QJsonObject& result)
{
    return result.value("ok").toBool();
}

QJsonObject failure(const QString& code, const QString& message)
{
    return {{"ok", false}, {"code", code}, {"message", message}};
}

QString localPath(const QString& text)
{
    const QUrl url(text);
    return url.isLocalFile() ? url.toLocalFile() : QDir::fromNativeSeparators(text.trimmed());
}

// The settings file uses PascalCase. Package, repository and catalog requests
// use lower camel case. Preserve nested launch settings and unknown fields.
QJsonObject serviceKeys(const QJsonObject& source)
{
    QJsonObject result;
    for (auto it = source.constBegin(); it != source.constEnd(); ++it) {
        QString key = it.key();
        if (!key.isEmpty()) key[0] = key.at(0).toLower();
        result.insert(key, it.value());
    }
    return result;
}

class DesktopRequest final {
public:
    explicit DesktopRequest(const BusinessContext& context)
        : host(context), command(context.request.command), body(context.request.payload),
          profile(serviceKeys(context.profile)), network(serviceKeys(context.network)),
          id(profile.value("id").toString()), python(profile.value("pythonPath").toString()),
          comfy(profile.value("comfyPath").toString()),
          candidateRoot(QDir(host.paths.toolsRoot).filePath("envs")),
          cancelled([token = context.cancelled] { return token && token->load(); })
    {
    }

    QJsonObject run();

private:
    const BusinessContext& host;
    const QString command;
    const QJsonObject body;
    const QJsonObject profile;
    const QJsonObject network;
    const QString id;
    const QString python;
    const QString comfy;
    const QString candidateRoot;
    const std::function<bool()> cancelled;

    QJsonObject packageRequest() const
    {
        return {{"pythonPath", python}, {"workingDirectory", comfy}, {"comfyPath", comfy},
                {"gitPath", profile.value("gitPath")}, {"network", network}};
    }

    QJsonObject settingsRequest() const
    {
        return {{"SettingsPath", host.paths.settingsPath}, {"ProfileId", id}};
    }

    QJsonObject createEnvironment() const;
    QJsonObject diagnostics() const;
    QJsonObject packages() const;
    QJsonObject catalog(const QString& component) const;
    QJsonObject changeComponent() const;
    QJsonObject attention() const;
    QJsonObject repositories() const;
};

QJsonObject DesktopRequest::createEnvironment() const
{
    const bool first = command == "kernel.installFirst";
    const QString root = host.paths.installationRoot;
    if (first && !id.isEmpty())
        return failure("profile_exists", "已有活动环境，请通过环境管理创建其他环境。");
    if (first && QStorageInfo(root).bytesAvailable() < 15LL * 1024 * 1024 * 1024)
        return failure("insufficient_space", "安装盘需要至少 15 GB 可用空间。");
    const QString target = first ? QDir(root).filePath("environments/ComfyUI")
                                 : localPath(body.value("path").toString());
    QJsonObject request{{"SettingsPath", host.paths.settingsPath}, {"TargetRoot", target},
                        {"LauncherRoot", root}, {"InstanceRoot", target}, {"network", network},
                        {"Name", body.value("name").toString("ComfyUI")},
                        {"enforceFirstInstall", first}};
    if (!first) {
        request.insert("Repository", body.value("repository").toString().trimmed());
        request.insert("SeedPython", localPath(body.value("python").toString()));
        const QString git = localPath(body.value("git").toString());
        if (!git.isEmpty()) request.insert("GitPath", git);
    }
    const auto created = host.invoke("bootstrap.environment.create", request);
    if (!succeeded(created)) return created;
    const auto newProfile = serviceKeys(created.value("profile").toObject());
    return {{"ok", true}, {"type", "environmentCreated"}, {"profileId", newProfile.value("id")},
            {"profile", newProfile}, {"message", "环境已创建并切换。"}};
}

QJsonObject DesktopRequest::diagnostics() const
{
    auto request = packageRequest();
    request.insert("probeSystemTools", true);
    const auto probe = host.invoke("packages.probe", request);
    if (cancelled()) return failure("cancelled", "已取消环境检查。");
    const auto check = host.invoke("packages.check", request);
    if (cancelled()) return failure("cancelled", "已取消环境检查。");
    const auto identity = probe.value("python").toObject();
    QJsonArray items;
    auto add = [&](const QString& name, bool passed, const QString& detail) {
        items.append(QJsonObject{{"name", name}, {"passed", passed}, {"detail", detail}});
    };
    add("ComfyUI", QFileInfo(QDir(comfy).filePath("main.py")).isFile(), comfy);
    add("Python", succeeded(probe), succeeded(probe) ? identity.value("version").toString(python)
                                                     : probe.value("message").toString());
    add("Git", !probe.value("gitVersion").toString().isEmpty(),
        probe.value("gitVersion").toString(profile.value("gitPath").toString()));
    add("PyTorch", !identity.value("torchVersion").toString().isEmpty(),
        identity.value("torchVersion").toString("未检测到 PyTorch"));
    add("CUDA", identity.value("cudaAvailable").toBool(), identity.value("cudaRuntime").toString("不可用"));
    add("pip check", succeeded(check), check.value("message").toString(check.value("stdout").toString()));
    const auto audit = host.invoke("packages.dependencies.audit", request);
    if (cancelled()) return failure("cancelled", "已取消环境检查。");
    const auto missing = audit.value("missing").toArray().toVariantList();
    QStringList problems;
    for (const auto& item : missing) problems.append(item.toString());
    add("ComfyUI 依赖", succeeded(audit) && problems.isEmpty(),
        succeeded(audit) ? problems.join("、") : audit.value("message").toString());
    return {{"ok", true}, {"type", "diagnostics"}, {"items", items}};
}

QJsonObject DesktopRequest::packages() const
{
    const bool refresh = command == "packages.refresh";
    auto request = packageRequest();
    if (!refresh) {
        QString operation = command;
        if (command == "packages.install" || command == "packages.uninstall") {
            const auto spec = body.value("package").toString().trimmed();
            static const QRegularExpression pattern(R"(^[A-Za-z0-9][A-Za-z0-9._-]*(?:==[A-Za-z0-9][A-Za-z0-9.!+_-]*)?$)");
            if (!pattern.match(spec).hasMatch()) return failure("invalid_package", "请输入有效的包名或精确版本。");
            request.insert("packages", QJsonArray{spec});
        } else if (command == "packages.installWheel") {
            const QString path = localPath(body.value("wheelPath").toString(body.value("path").toString()));
            if (!QDir::isAbsolutePath(path) || !path.endsWith(".whl", Qt::CaseInsensitive) || !QFileInfo(path).isFile())
                return failure("invalid_wheel", "请选择本地 wheel 文件。");
            request.insert("packages", QJsonArray{path});
        } else {
            operation = "packages.installRequirements";
            request.insert("requirementsPath", QDir(comfy).filePath("requirements.txt"));
        }
        const auto changed = host.invoke(operation, request);
        if (!succeeded(changed)) return changed;
    }
    auto result = host.invoke("packages.list", packageRequest());
    result.insert("type", refresh ? "packages" : "packageResult");
    if (!refresh && !succeeded(result))
        result.insert("message", "依赖操作已执行，刷新包列表失败。" + result.value("message").toString());
    return result;
}

QJsonObject DesktopRequest::catalog(const QString& component) const
{
    const auto detected = component_catalog::detect(packageRequest(), host.progress, cancelled, host.log);
    if (!succeeded(detected)) return detected;
    QJsonObject request{{"network", network}, {"catalog", host.invoke("bootstrap.catalog", {})}};
    auto result = component_catalog::options(component, detected, request, host.progress, cancelled, host.log);
    result.insert("type", "components");
    result.insert("component", component);
    result.insert("detection", detected);
    result.insert("detectedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    return result;
}

QJsonObject DesktopRequest::changeComponent() const
{
    const bool packageChange = command == "components.package";
    const bool torch = command == "packages.installTorch";
    const QString component = packageChange ? "packages" : torch ? "torch" : body.value("component").toString();
    QJsonObject selection{{"component", component}, {"network", network}, {"profile", host.profile},
                          {"toolRoot", host.paths.toolsRoot}, {"root", host.paths.installationRoot},
                          {"seedPython", python}, {"candidateRoot", candidateRoot}};
    if (packageChange) {
        selection.insert("action", body.value("action"));
        selection.insert("package", body.value("package"));
    } else {
        const auto list = catalog(component);
        if (!succeeded(list)) return list;
        const auto options = list.value("options").toArray();
        QString optionId = body.value("id").toString();
        if (torch) {
            const auto index = body.value("indexUrl").toString();
            const auto version = body.value("version").toString().trimmed();
            optionId.clear();
            for (const auto& value : options) {
                const auto option = value.toObject();
                if (option.value("indexUrl").toString() == index
                    && (version.isEmpty() || option.value("version").toString() == version)) {
                    optionId = option.value("id").toString();
                    break;
                }
            }
        }
        if (optionId.isEmpty()) return failure("option_not_found", "当前解释器没有匹配的可安装版本。");
        selection.insert("id", optionId);
        selection.insert("options", options);
    }
    const auto plan = component_catalog::installRequest(selection, host.progress, cancelled, host.log);
    if (!succeeded(plan)) return plan;
    if (!QDir().mkpath(candidateRoot)) return failure("io_error", "无法创建组件候选目录。");
    auto change = plan.value("candidateChange").toObject();
    QJsonObject candidate{{"profile", host.profile}, {"network", network}, {"candidateRoot", candidateRoot}};
    if (plan.contains("stageRequest")) {
        auto staged = host.invoke(plan.value("stageOperation").toString(), plan.value("stageRequest").toObject());
        if (!succeeded(staged)) return staged;
        const QString path = staged.value("path").toString(staged.value("python").toObject().value("path").toString());
        if (!QFileInfo(path).isFile()) return failure("invalid_tool", "准备的工具无法使用。");
        if (component == "git") change.insert("gitPath", path);
        else candidate.insert("seedPython", path);
    }
    candidate.insert("change", change);
    const auto ready = host.invoke("packages.candidate.prepare", candidate);
    if (!succeeded(ready)) return ready;
    auto commit = settingsRequest();
    commit.insert("candidateToken", ready.value("candidateToken"));
    const auto cleanup = qScopeGuard([&] { host.invoke("packages.candidate.release", commit); });
    if (cancelled()) return failure("cancelled", "已取消组件切换。");
    auto result = host.invoke("environment.component.commit", commit);
    if (!succeeded(result)) return result;
    return {{"ok", true}, {"type", torch ? "packageResult" : "toast"}, {"severity", "info"},
            {"message", "组件已验证并切换，可通过组件管理恢复上一版本。"}};
}

QJsonObject DesktopRequest::attention() const
{
    auto request = packageRequest();
    if (command == "attention.check") {
        const auto saved = profile.value("sageAttention").toObject();
        const QString path = saved.value("OverlayPath").toString();
        if (saved.value("PythonPath").toString() == python && QFileInfo(path).isDir())
            request.insert("overlayPath", path);
        auto result = host.invoke("packages.attention.detect", request);
        result.insert("type", "attention");
        result.insert("checked", succeeded(result));
        return result;
    }
    const auto probe = host.invoke("packages.probe", request);
    if (!succeeded(probe)) return probe;
    const auto identity = probe.value("python").toObject();
    if (!identity.value("cudaAvailable").toBool()) return failure("unsupported", "SageAttention 需要可用的 CUDA 显卡。");
    AttentionCatalogRequest selection;
    selection.pythonTag = identity.value("pythonTag").toString();
    selection.torchVersion = identity.value("torchVersion").toString();
    selection.cudaRuntime = identity.value("cudaRuntime").toString();
    for (const auto& cap : identity.value("caps").toArray()) selection.caps.append(cap.toString());
    QString error;
    if (!network::MirrorRouter::parseProxy(network.value("proxyAddress").toString(), &selection.proxy, &error))
        return failure("invalid_proxy", error);
    const auto selected = selectAttentionWheels(selection, cancelled, host.progress);
    if (!selected.ok) return attentionWheelsToJson(selected);
    const auto root = QDir(host.paths.toolsRoot).filePath("attention");
    if (!QDir().mkpath(root)) return failure("io_error", "无法创建注意力组件目录。");
    request.insert("overlayRoot", root);
    request.insert("compatibility", identity);
    request.insert("wheels", attentionWheelsToJson(selected).value("wheels"));
    auto installed = host.invoke("packages.attention.install", request);
    if (!succeeded(installed)) return installed;
    auto edit = settingsRequest();
    const QJsonObject sage{{"PythonPath", python}, {"OverlayPath", installed.value("overlayPath")},
                           {"Available", installed.value("available")}};
    edit.insert("Profile", QJsonObject{{"SageAttention", sage}});
    const auto saved = host.invoke("environment.edit", edit);
    if (!succeeded(saved)) return saved;
    installed.insert("type", "attention");
    installed.insert("checked", true);
    return installed;
}

QJsonObject DesktopRequest::repositories() const
{
    QJsonObject request{{"profile", profile}, {"network", network}, {"cacheDirectory", host.paths.cacheRoot}};
    for (const auto& field : {"repository", "plugin", "revision"}) {
        if (body.contains(field)) request.insert(field, body.value(field));
    }
    if (command.startsWith("kernel.")) {
        if (command == "kernel.switch") {
            if (!QDir().mkpath(candidateRoot)) return failure("io_error", "无法创建内核依赖候选目录。");
            request.insert("dependencyRepair", QJsonObject{{"settingsPath", host.paths.settingsPath},
                                                            {"candidateRoot", candidateRoot}});
            const auto switched = host.invoke(command, request);
            if (!succeeded(switched)) return switched;
            if (!switched.value("recoveryStash").toString().isEmpty())
                host.log("已保存本地内核修改：" + switched.value("recoveryStash").toString());
        }
        auto versions = host.invoke(command == "kernel.switch" ? "kernel.refreshCheckout" : command, request);
        if (!succeeded(versions) && !cancelled() && command == "kernel.refresh") {
            const QString reason = versions.value("message").toString();
            versions = host.invoke("kernel.refreshCheckout", request);
            if (succeeded(versions)) versions.insert("message", "在线刷新失败，显示本地版本。" + reason);
        }
        versions.insert("type", "versions");
        versions.insert("items", versions.take("references"));
        return versions;
    }
    if (command == "plugins.switch") {
        auto versions = host.invoke("plugins.versions", request);
        versions.insert("type", "pluginVersions");
        versions.insert("versions", versions.take("references"));
        versions.insert("plugin", body.value("plugin"));
        return versions;
    }
    if (command != "plugins.refresh") {
        const auto changed = host.invoke(command == "plugins.confirmSwitch" ? "plugins.switch" : command, request);
        if (!succeeded(changed)) return changed;
        const auto requirements = changed.value("requirementsPath").toString();
        if (!requirements.isEmpty()) {
            auto install = packageRequest();
            install.insert("requirementsPath", requirements);
            auto dependencies = host.invoke("packages.installRequirements", install);
            if (!succeeded(dependencies)) {
                dependencies.insert("message", "插件已下载，安装依赖失败。" + dependencies.value("message").toString());
                return dependencies;
            }
        }
    }
    auto list = host.invoke("plugins.refresh", request);
    list.insert("type", "plugins");
    return list;
}

QJsonObject DesktopRequest::run()
{
    if (cancelled()) return failure("cancelled", "操作已取消。");
    if (command == "environment.testMirror" || command == "mirrors.test")
        return testMirrors(body, network, host.cancelled);
    const bool creating = command == "environment.create" || command == "kernel.installFirst";
    if (!creating && id.isEmpty()) return failure("missing_profile", "请先选择或创建 ComfyUI 环境。");
    if (command == "environment.check" || command == "patches.refresh") return diagnostics();
    if (command == "environment.exportSnapshot") {
        const auto path = localPath(body.value("snapshotPath").toString(body.value("destination").toString()));
        if (!QDir::isAbsolutePath(path)) return failure("invalid_path", "请选择本地快照文件。");
        auto request = settingsRequest();
        request.insert("SnapshotPath", path);
        auto saved = host.invoke("environment.snapshot", request);
        if (!succeeded(saved)) return saved;
        return {{"type", "environmentSnapshot"}, {"ok", true}, {"snapshotPath", path}};
    }
    if (command == "components.refresh") return catalog(body.value("component").toString());
    if (command == "attention.check") return attention();
    if (command == "packages.refresh") return packages();
    if (command == "plugins.refresh" || command == "plugins.switch" || command == "kernel.refresh")
        return repositories();

    QString error;
    auto lease = host.session.acquireWrite(id, true, &error);
    if (!lease) return failure("busy", error);
    if (creating) return createEnvironment();
    if (command == "components.rollback") {
        auto result = host.invoke("environment.component.rollback", settingsRequest());
        if (!succeeded(result)) return result;
        return {{"ok", true}, {"type", "toast"}, {"severity", "info"}, {"message", "已恢复上一套组件。"}};
    }
    if (command == "components.install" || command == "components.package" || command == "packages.installTorch")
        return changeComponent();
    if (command == "attention.install") return attention();
    if (command.startsWith("packages.") || command == "patches.update") return packages();
    if (command.startsWith("plugins.") || command == "kernel.switch") return repositories();
    return failure("unsupported_operation", "未知桌面命令。" + command);
}

} // namespace

QJsonObject dispatchDesktop(const BusinessContext& context)
{
    auto event = DesktopRequest(context).run();
    if (!event.contains("profileId")) event.insert("profileId", context.request.environmentId);
    event.insert("command", context.request.command);
    event.insert("requestId", context.request.requestId);
    return event;
}

} // namespace cj::native
