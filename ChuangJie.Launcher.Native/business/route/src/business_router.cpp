#include "business_router_impl.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>

#include <algorithm>

namespace cj::business::route {

namespace detail {

QJsonObject failure(const QString& code, const QString& message)
{
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("error"), message},
        {QStringLiteral("message"), message},
    };
}

QJsonObject baseEvent(const QString& type, const QString& requestId);

QJsonObject profileForContext(const cj::native::BusinessContext& context)
{
    if (!context.profile.isEmpty())
        return context.profile;
    const QString activeId = stringValue(context.settings, QStringLiteral("ActiveProfileId"));
    if (activeId.isEmpty())
        return {};
    const QJsonArray profiles = valueInsensitive(context.settings, QStringLiteral("Profiles")).toArray();
    for (const QJsonValue& value : profiles) {
        const QJsonObject profile = value.toObject();
        if (stringValue(profile, QStringLiteral("Id")) == activeId)
            return profile;
    }
    return {};
}

QString profileId(const QJsonObject& profile)
{
    return stringValue(profile, QStringLiteral("Id"));
}

WriteLease acquireWriteLease(const cj::native::BusinessContext& context, bool requireStopped)
{
    WriteLease result;
    if (!context.session.writesAllowed) {
        result.error = QStringLiteral("当前启动器状态不允许写入，请稍后重试。");
        return result;
    }
    if (context.session.acquireWrite) {
        result.lease = context.session.acquireWrite(
            context.request.environmentId, requireStopped, &result.error);
        result.held = static_cast<bool>(result.lease);
        if (!result.held && result.error.isEmpty())
            result.error = QStringLiteral("当前环境正在启动、停止或运行，无法写入，请稍后重试。");
        return result;
    }
    const bool unsafe = context.session.launchPending || context.session.releasing
        || context.session.launchState == QStringLiteral("Starting")
        || context.session.launchState == QStringLiteral("Stopping")
        || (requireStopped && (context.session.running
            || context.session.launchState != QStringLiteral("Stopped")));
    if (unsafe) {
        result.error = QStringLiteral("当前环境正在启动、停止或运行，无法写入，请稍后重试。");
        return result;
    }
    result.held = true;
    return result;
}

QJsonObject pathOrObject(const QJsonObject& object, const QString& key, bool* present)
{
    const QJsonValue value = valueInsensitive(object, key);
    if (present != nullptr)
        *present = !value.isUndefined() && !value.isNull();
    if (value.isObject())
        return value.toObject();
    if (value.isString()) {
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(value.toString().toUtf8(), &error);
        if (error.error == QJsonParseError::NoError && document.isObject())
            return document.object();
    }
    return {};
}

QString resolveBridgePath(const cj::native::BusinessContext& context, bool lora)
{
    const QString file = lora ? QStringLiteral("lora_bridge.py") : QStringLiteral("model_bridge.py");
    const QStringList candidates{
        QDir(context.paths.appRoot).filePath(QStringLiteral("bridge/") + file),
        QDir(context.paths.installationRoot).filePath(QStringLiteral("app/bridge/") + file),
        QDir(context.paths.installationRoot).filePath(QStringLiteral("bridge/") + file),
    };
    for (const QString& candidate : candidates) {
        if (QFileInfo(candidate).isFile())
            return QDir::cleanPath(candidate);
    }
    return QDir::cleanPath(candidates.first());
}

QJsonObject modelEvent(const QString& type, const DispatchScope& scope, bool ok,
    const QJsonObject& extra)
{
    QJsonObject event = baseEvent(type, scope.requestId);
    event.insert(QStringLiteral("environmentId"), scope.environmentId);
    event.insert(QStringLiteral("scope"), stringValue(scope.context.request.payload, QStringLiteral("scope"),
        QStringLiteral("lora")));
    event.insert(QStringLiteral("ok"), ok);
    for (auto it = extra.begin(); it != extra.end(); ++it)
        event.insert(it.key(), it.value());
    return event;
}

DispatchScope::DispatchScope(Impl& implValue, const cj::native::BusinessContext& contextValue)
    : impl(implValue),
      context(contextValue),
      requestId(contextValue.request.requestId.isEmpty()
          ? stringValue(contextValue.request.payload, QStringLiteral("requestId"))
          : contextValue.request.requestId),
      command(contextValue.request.command),
      environmentId(contextValue.request.environmentId.isEmpty()
          ? stringValue(contextValue.request.payload, QStringLiteral("environmentId"))
          : contextValue.request.environmentId),
      flag(contextValue.cancelled ? contextValue.cancelled : std::make_shared<std::atomic_bool>(false))
{
    std::lock_guard lock(impl.activeMutex);
    impl.activeFlags.push_back(flag);
}

DispatchScope::~DispatchScope()
{
    std::lock_guard lock(impl.activeMutex);
    impl.activeFlags.erase(
        std::remove(impl.activeFlags.begin(), impl.activeFlags.end(), flag),
        impl.activeFlags.end());
}

void DispatchScope::publishEvent(QJsonObject event) const
{
    if (!event.contains(QStringLiteral("requestId")))
        event.insert(QStringLiteral("requestId"), requestId);
    if (!context.eventSink) {
        logLine(QStringLiteral("business event (no sink): ")
            + QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact)));
        return;
    }
    try {
        context.eventSink(event);
    } catch (...) {
        logLine(QStringLiteral("business event sink failed for type ")
            + stringValue(event, QStringLiteral("type")));
    }
}

void DispatchScope::logLine(const QString& message) const
{
    if (context.log) {
        try {
            context.log(message);
        } catch (...) {
        }
    }
}

} // namespace detail

struct BusinessRouter::Impl final : detail::Impl {};

namespace detail {

Impl::Impl() = default;

Impl::~Impl()
{
    shutdown();
}

QtWorker& Impl::qt()
{
    std::lock_guard lock(workerMutex);
    if (!qtWorker)
        qtWorker = std::make_unique<QtWorker>(QStringLiteral("CJ-Business-Qt"));
    return *qtWorker;
}

QtWorker& Impl::ext()
{
    std::lock_guard lock(workerMutex);
    if (!extensionWorker)
        extensionWorker = std::make_unique<QtWorker>(QStringLiteral("CJ-Business-Extensions"));
    return *extensionWorker;
}

void Impl::ensureRuntimes(const cj::native::BusinessContext& context)
{
    const QString key = QStringList{
        context.paths.appRoot,
        context.paths.installationRoot,
        context.paths.dataRoot,
        context.paths.modelsRoot,
        context.paths.imageLibraryRoot,
        context.paths.extensionsRoot,
        context.paths.toolsRoot,
        context.paths.shareStaticRoot,
        context.paths.logsRoot,
        context.paths.tempRoot,
        context.paths.settingsPath,
    }.join(QLatin1Char('\n'));

    bool changed = false;
    {
        std::lock_guard lock(workerMutex);
        if (runtimePathsKey.isEmpty()) {
            runtimePathsKey = key;
        } else if (runtimePathsKey != key) {
            changed = true;
        }
    }
    if (!changed)
        return;

    // A different installation layout is only expected between isolated test
    // roots. Release the previously constructed services before rebinding.
    shutdown();
    shutdownRequested.store(false, std::memory_order_relaxed);
    telaRenderInFlight.store(false, std::memory_order_relaxed);
    std::lock_guard lock(workerMutex);
    runtimePathsKey = key;
}

QJsonObject Impl::dispatch(const cj::native::BusinessContext& context)
{
    if (shutdownRequested.load(std::memory_order_relaxed))
        return failure(QStringLiteral("shutting_down"), QStringLiteral("启动器正在关闭。"));

    DispatchScope scope(*this, context);
    try {
        ensureRuntimes(context);
        const QString& command = scope.command;
        QJsonObject result;
        if (command == QStringLiteral("lora.request"))
            result = handleLora(scope, context);
        else if (command == QStringLiteral("models.move"))
            result = handleModelsMove(scope, context);
        else if (command == QStringLiteral("materials.request"))
            result = handleMaterials(scope, context);
        else if (command == QStringLiteral("output.request"))
            result = handleOutput(scope, context);
        else if (command == QStringLiteral("ai.configs.get")
            || command == QStringLiteral("ai.configs.save")
            || command == QStringLiteral("ai.models.list")
            || command == QStringLiteral("ai.config.test")
            || command == QStringLiteral("ai.chat"))
            result = handleAi(scope, context);
        else if (command.startsWith(QStringLiteral("ai.agents."))
            || command.startsWith(QStringLiteral("ai.templates.")))
            result = handleAiAgents(scope, context);
        else if (command.startsWith(QStringLiteral("tela.")))
            result = handleTela(scope, context);
        else if (command == QStringLiteral("shares.request"))
            result = handleShares(scope, context);
        else if (command.startsWith(QStringLiteral("extensions.")))
            result = handleExtensions(scope, context);
        else
            result = failure(QStringLiteral("unsupported_command"),
                QStringLiteral("业务路由不支持命令：") + command);

        if (!result.contains(QStringLiteral("requestId")))
            result.insert(QStringLiteral("requestId"), scope.requestId);
        if (!result.contains(QStringLiteral("command")))
            result.insert(QStringLiteral("command"), command);
        return result;
    } catch (const std::exception& error) {
        scope.logLine(scope.command + QStringLiteral(" failed: ") + QString::fromUtf8(error.what()));
        return failure(QStringLiteral("internal_error"), QString::fromUtf8(error.what()));
    } catch (...) {
        scope.logLine(scope.command + QStringLiteral(" failed with unknown error"));
        return failure(QStringLiteral("internal_error"), QStringLiteral("业务服务发生未知错误。"));
    }
}

void Impl::cancelAll()
{
    std::vector<std::shared_ptr<std::atomic_bool>> flags;
    {
        std::lock_guard lock(activeMutex);
        flags = activeFlags;
    }
    for (const auto& flag : flags) {
        if (flag)
            flag->store(true, std::memory_order_relaxed);
    }
}

void Impl::shutdown()
{
    if (shutdownRequested.exchange(true, std::memory_order_acq_rel))
        return;
    cancelAll();

    std::unique_ptr<QtWorker> qt;
    std::unique_ptr<QtWorker> extWorker;
    {
        std::lock_guard lock(workerMutex);
        qt = std::move(qtWorker);
        extWorker = std::move(extensionWorker);
    }

    if (qt) {
        try {
            qt->invoke([this] {
                if (tela) {
                    tela->server.stop();
                    tela.reset();
                }
                if (shares) {
                    if (shares->primaryTunnel.running())
                        shares->primaryTunnel.stop();
                    if (shares->service) {
                        shares->service->stop();
                        delete shares->service;
                        shares->service = nullptr;
                    }
                    shares.reset();
                }
            });
        } catch (...) {
        }
        qt.reset();
    }

    if (extWorker) {
        try {
            extWorker->invoke([this] {
                if (extensions && extensions->manager) {
                    {
                        std::lock_guard eventLock(extensions->eventMutex);
                        extensions->eventRequestId.clear();
                        extensions->eventSink = {};
                    }
                    extensions->manager->stop();
                    delete extensions->manager;
                    extensions->manager = nullptr;
                }
                extensions.reset();
            });
        } catch (...) {
        }
        extWorker.reset();
    }
}

} // namespace detail

BusinessRouter::BusinessRouter()
    : impl_(std::make_unique<Impl>())
{
}

BusinessRouter::~BusinessRouter() = default;

QJsonObject BusinessRouter::dispatch(const cj::native::BusinessContext& context)
{
    return impl_->dispatch(context);
}

void BusinessRouter::cancelAll()
{
    impl_->cancelAll();
}

void BusinessRouter::shutdown()
{
    impl_->shutdown();
}

} // namespace cj::business::route
