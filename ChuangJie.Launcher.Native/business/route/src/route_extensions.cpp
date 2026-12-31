#include "business_router_impl.hpp"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QMutexLocker>

namespace cj::business::route::detail {
namespace {

QString extensionsRootPath(const cj::native::BusinessContext& context)
{
    QString root = context.paths.extensionsRoot;
    if (root.trimmed().isEmpty())
        root = QDir(context.paths.installationRoot).filePath(QStringLiteral("extensions"));
    return QDir::cleanPath(QFileInfo(root).absoluteFilePath());
}

QString extensionHostPath(const cj::native::BusinessContext& context)
{
    const QString name = QStringLiteral("ChuangJie.Launcher.ExtensionHost.exe");
    const QStringList candidates{
        QDir(context.paths.appRoot).filePath(QStringLiteral("extension-host/") + name),
        QDir(context.paths.installationRoot).filePath(QStringLiteral("app/extension-host/") + name),
        QDir(context.paths.installationRoot).filePath(QStringLiteral("extension-host/") + name),
    };
    for (const QString& candidate : candidates) {
        if (QFileInfo(candidate).isFile())
            return QDir::cleanPath(QFileInfo(candidate).absoluteFilePath());
    }
    return {};
}

void setEventContext(ExtensionRuntime& runtime, const QString& requestId,
    const cj::native::EventSink& sink)
{
    QMutexLocker lock(&runtime.eventMutex);
    runtime.eventRequestId = requestId;
    runtime.eventSink = sink;
}

void clearEventContext(ExtensionRuntime& runtime)
{
    QMutexLocker lock(&runtime.eventMutex);
    runtime.eventRequestId.clear();
    runtime.eventSink = {};
}

QJsonObject extensionFailure(const DispatchScope& scope, const QString& type,
    const QString& code, const QString& error, const QString& commandId = {})
{
    QJsonObject event = baseEvent(type, scope.requestId);
    event.insert(QStringLiteral("ok"), false);
    event.insert(QStringLiteral("code"), code);
    event.insert(QStringLiteral("error"), error);
    if (type == QStringLiteral("extensions")) {
        event.insert(QStringLiteral("pages"), QJsonArray{});
        event.insert(QStringLiteral("commands"), QJsonArray{});
        event.insert(QStringLiteral("extensions"), QJsonArray{});
        event.insert(QStringLiteral("failures"), QJsonArray{});
    } else if (type == QStringLiteral("extensions.result")) {
        event.insert(QStringLiteral("commandId"), commandId);
        event.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
        event.insert(QStringLiteral("logs"), QJsonArray{});
    }
    scope.publishEvent(event);
    return event;
}

bool ensureExtensionRuntime(Impl& impl, const cj::native::BusinessContext& context,
    const QString& requestId, const cj::native::EventSink& sink, QString* error)
{
    if (impl.extensions && impl.extensions->manager)
        return true;

    const QString root = extensionsRootPath(context);
    QString dataRoot = context.paths.dataRoot.trimmed().isEmpty()
        ? QDir(context.paths.installationRoot).filePath(QStringLiteral("data"))
        : context.paths.dataRoot;
    const QString temporaryRoot = context.paths.tempRoot.trimmed().isEmpty()
        ? QDir(context.paths.installationRoot).filePath(QStringLiteral("tools/temp"))
        : context.paths.tempRoot;
    const QString dataExtensions = QDir(dataRoot).filePath(QStringLiteral("extensions"));
    const QString tempExtensions = QDir(temporaryRoot).filePath(QStringLiteral("extensions"));
    if (!QDir().mkpath(root) || !QDir().mkpath(dataExtensions) || !QDir().mkpath(tempExtensions)) {
        *error = QStringLiteral("无法创建扩展目录或扩展数据目录。");
        return false;
    }

    const QString host = extensionHostPath(context);
    if (host.isEmpty()) {
        *error = QStringLiteral("未找到扩展宿主 ChuangJie.Launcher.ExtensionHost.exe。");
        return false;
    }

    auto runtime = std::make_unique<ExtensionRuntime>();
    ExtensionRuntime* runtimePointer = runtime.get();
    cj::business::extensions::ExtensionHostOptions options;
    options.executablePath = host;
    options.extensionsRoot = root;
    options.dataRoot = dataExtensions;
    options.temporaryRoot = tempExtensions;
    options.eventSink = [runtimePointer](const QJsonObject& event) {
        cj::native::EventSink sinkCopy;
        QString requestId;
        {
            QMutexLocker lock(&runtimePointer->eventMutex);
            sinkCopy = runtimePointer->eventSink;
            requestId = runtimePointer->eventRequestId;
        }
        if (!sinkCopy)
            return;
        QJsonObject forwarded = event;
        const QString internalRequestId = stringValue(event, QStringLiteral("requestId"));
        if (!internalRequestId.isEmpty())
            forwarded.insert(QStringLiteral("extensionRequestId"), internalRequestId);
        if (!requestId.isEmpty())
            forwarded.insert(QStringLiteral("requestId"), requestId);
        else if (event.contains(QStringLiteral("requestId")))
            forwarded.remove(QStringLiteral("requestId"));
        try {
            sinkCopy(forwarded);
        } catch (...) {
        }
    };
    runtime->options = options;
    runtime->manager = new cj::business::extensions::ExtensionManager(std::move(options));
    runtime->started = false;
    setEventContext(*runtime, requestId, sink);
    impl.extensions = std::move(runtime);
    return true;
}

QJsonObject refreshedCatalogEvent(const DispatchScope& scope, ExtensionRuntime& runtime)
{
    QJsonObject catalog = runtime.manager->catalogJson();
    QHash<QString, QJsonArray> commandsByPage;
    for (const QJsonValue& value : catalog.value(QStringLiteral("commands")).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject command = value.toObject();
        const QString pageId = stringValue(command, QStringLiteral("pageId"));
        commandsByPage[pageId].append(command);
    }

    QJsonArray pages;
    for (const QJsonValue& value : catalog.value(QStringLiteral("pages")).toArray()) {
        if (!value.isObject())
            continue;
        QJsonObject page = value.toObject();
        const QString pageId = stringValue(page, QStringLiteral("id"));
        page.insert(QStringLiteral("commands"), commandsByPage.value(pageId));
        pages.append(page);
    }
    catalog.insert(QStringLiteral("type"), QStringLiteral("extensions"));
    catalog.insert(QStringLiteral("requestId"), scope.requestId);
    catalog.insert(QStringLiteral("ok"), true);
    catalog.insert(QStringLiteral("pages"), pages);
    if (!catalog.contains(QStringLiteral("protocol")))
        catalog.insert(QStringLiteral("protocol"),
            QString::fromLatin1(cj::business::extensions::kExtensionProtocol));
    if (!catalog.contains(QStringLiteral("failures")))
        catalog.insert(QStringLiteral("failures"), QJsonArray{});
    return catalog;
}

} // namespace

QJsonObject Impl::handleExtensions(
    const DispatchScope& scope, const cj::native::BusinessContext& context)
{
    const QString& command = scope.command;
    const QJsonObject& payload = context.request.payload;

    if (command == QStringLiteral("extensions.open")) {
        const QString root = extensionsRootPath(context);
        if (!QDir().mkpath(root))
            return extensionFailure(scope, QStringLiteral("extensions.open"),
                QStringLiteral("io_error"), QStringLiteral("无法创建扩展目录。"));
        QJsonObject event = baseEvent(QStringLiteral("extensions.open"), scope.requestId);
        event.insert(QStringLiteral("ok"), true);
        event.insert(QStringLiteral("openDirectory"), root);
        event.insert(QStringLiteral("path"), root);
        scope.publishEvent(event);
        return event;
    }

    if (scope.requestId.isEmpty() || scope.requestId.size() > 160) {
        return extensionFailure(scope,
            command == QStringLiteral("extensions.execute")
                ? QStringLiteral("extensions.result") : QStringLiteral("extensions"),
            QStringLiteral("invalid_request"), QStringLiteral("扩展请求缺少有效编号。"));
    }

    if (command == QStringLiteral("extensions.refresh")) {
        return ext().invoke([this, &scope, &context]() -> QJsonObject {
            QString error;
            if (!ensureExtensionRuntime(*this, context, scope.requestId,
                    context.eventSink, &error)) {
                return extensionFailure(scope, QStringLiteral("extensions"),
                    QStringLiteral("host_start_failed"), error);
            }
            ExtensionRuntime& runtime = *extensions;
            setEventContext(runtime, scope.requestId, context.eventSink);
            bool ok = false;
            if (runtime.started)
                ok = runtime.manager->restart(&error);
            else
                ok = runtime.manager->start(&error);
            runtime.started = true;
            if (!ok) {
                if (error.isEmpty())
                    error = runtime.manager->lastError();
                clearEventContext(runtime);
                return extensionFailure(scope, QStringLiteral("extensions"),
                    QStringLiteral("host_start_failed"),
                    error.isEmpty() ? QStringLiteral("扩展宿主启动失败。") : error);
            }
            QJsonObject event = refreshedCatalogEvent(scope, runtime);
            clearEventContext(runtime);
            scope.publishEvent(event);
            return event;
        });
    }

    if (command == QStringLiteral("extensions.cancel")) {
        // The extension worker can be blocked inside executeCommand's nested
        // event loop, so setting the flag must not be queued behind it.
        const QString requestedCommandId = stringValue(payload, QStringLiteral("commandId")).trimmed();
        QString commandId = requestedCommandId;
        bool cancelled = false;
        {
            std::lock_guard workerLock(workerMutex);
            if (extensions) {
                QMutexLocker lock(&extensions->eventMutex);
                const bool matches = requestedCommandId.isEmpty()
                    || extensions->activeCommandId == requestedCommandId;
                if (matches && extensions->activeCancel) {
                    extensions->activeCancel->store(true, std::memory_order_relaxed);
                    cancelled = true;
                }
                if (commandId.isEmpty())
                    commandId = extensions->activeCommandId;
            }
        }
        QJsonObject event = baseEvent(QStringLiteral("extensions.result"), scope.requestId);
        event.insert(QStringLiteral("ok"), true);
        event.insert(QStringLiteral("cancelled"), cancelled);
        event.insert(QStringLiteral("commandId"), commandId);
        event.insert(QStringLiteral("result"), QJsonValue(QJsonValue::Null));
        event.insert(QStringLiteral("logs"), QJsonArray{});
        scope.publishEvent(event);
        return event;
    }

    if (command != QStringLiteral("extensions.execute"))
        return extensionFailure(scope, QStringLiteral("extensions.result"),
            QStringLiteral("unsupported_command"), QStringLiteral("未知的扩展命令。"));

    QString commandId = stringValue(payload, QStringLiteral("commandId")).trimmed();
    if (commandId.isEmpty())
        commandId = stringValue(payload, QStringLiteral("command")).trimmed();
    if (commandId.isEmpty())
        commandId = stringValue(payload, QStringLiteral("id")).trimmed();
    if (commandId.isEmpty() || commandId.size() > 256)
        return extensionFailure(scope, QStringLiteral("extensions.result"),
            QStringLiteral("invalid_content"), QStringLiteral("扩展命令标识无效。"));

    WriteLease lease = acquireWriteLease(context, false);
    if (!lease.held)
        return extensionFailure(scope, QStringLiteral("extensions.result"),
            QStringLiteral("busy"), lease.error, commandId);
    if (scope.cancelled())
        return extensionFailure(scope, QStringLiteral("extensions.result"),
            QStringLiteral("cancelled"), QStringLiteral("扩展命令已取消。"), commandId);

    QJsonObject profile = profileForContext(context);
    const QJsonValue profileValue = profile.isEmpty()
        ? QJsonValue(QJsonValue::Null) : QJsonValue(profile);
    const std::shared_ptr<std::atomic_bool> cancel = scope.flag;
    return ext().invoke([this, &scope, &context, commandId, profileValue, cancel]() -> QJsonObject {
        QString error;
        if (!ensureExtensionRuntime(*this, context, scope.requestId,
                context.eventSink, &error)) {
            return extensionFailure(scope, QStringLiteral("extensions.result"),
                QStringLiteral("host_start_failed"), error, commandId);
        }
        ExtensionRuntime& runtime = *extensions;
        setEventContext(runtime, scope.requestId, context.eventSink);
        if (!runtime.manager->isRunning()) {
            const bool started = runtime.started
                ? runtime.manager->restart(&error) : runtime.manager->start(&error);
            runtime.started = true;
            if (!started) {
                if (error.isEmpty())
                    error = runtime.manager->lastError();
                clearEventContext(runtime);
                return extensionFailure(scope, QStringLiteral("extensions.result"),
                    QStringLiteral("host_start_failed"),
                    error.isEmpty() ? QStringLiteral("扩展宿主启动失败。") : error, commandId);
            }
        }
        {
            QMutexLocker lock(&runtime.eventMutex);
            runtime.activeCancel = cancel;
            runtime.activeCommandId = commandId;
        }
        const cj::business::extensions::ExtensionCallResult result =
            runtime.manager->executeCommand(commandId, profileValue, cancel.get());
        {
            QMutexLocker lock(&runtime.eventMutex);
            if (runtime.activeCancel == cancel) {
                runtime.activeCancel.reset();
                runtime.activeCommandId.clear();
            }
        }

        QJsonObject event = baseEvent(QStringLiteral("extensions.result"), scope.requestId);
        event.insert(QStringLiteral("ok"), result.ok);
        event.insert(QStringLiteral("commandId"), commandId);
        event.insert(QStringLiteral("result"), result.result);
        event.insert(QStringLiteral("logs"), QJsonArray::fromStringList(result.logs));
        if (!result.ok) {
            event.insert(QStringLiteral("code"),
                result.code.isEmpty() ? QStringLiteral("extension_failed") : result.code);
            event.insert(QStringLiteral("error"),
                result.error.isEmpty() ? QStringLiteral("扩展命令执行失败。") : result.error);
            event.insert(QStringLiteral("cancelled"), result.cancelled || scope.cancelled());
            event.insert(QStringLiteral("timedOut"), result.timedOut);
        }
        clearEventContext(runtime);
        scope.publishEvent(event);
        return event;
    });
}

} // namespace cj::business::route::detail
