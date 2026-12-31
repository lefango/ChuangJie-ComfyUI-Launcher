#include "business_router_impl.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>

namespace cj::business::route::detail {
namespace {

QString firstExistingPath(const QStringList& candidates)
{
    for (const QString& candidate : candidates) {
        if (!candidate.isEmpty() && QFileInfo::exists(candidate))
            return QDir::cleanPath(candidate);
    }
    return candidates.isEmpty() ? QString() : QDir::cleanPath(candidates.first());
}

QString existingDirectory(const QStringList& candidates)
{
    for (const QString& candidate : candidates) {
        if (!candidate.isEmpty() && QFileInfo(candidate).isDir())
            return QDir::cleanPath(candidate);
    }
    return candidates.isEmpty() ? QString() : QDir::cleanPath(candidates.first());
}

bool readDistribution(ShareRuntime& runtime)
{
    runtime.distributionError.clear();
    if (runtime.staticDirectory.isEmpty()) {
        runtime.distributionError = QStringLiteral("分享静态目录不存在，无法读取 cloudflared.json。");
        return false;
    }
    const QString path = QDir(runtime.staticDirectory).filePath(QStringLiteral("cloudflared.json"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        runtime.distributionError = QStringLiteral("缺少分享隧道的 cloudflared.json 发布清单。");
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        runtime.distributionError = QStringLiteral("分享隧道发布清单格式无效。");
        return false;
    }
    const QJsonObject object = document.object();
    const QString url = stringValue(object, QStringLiteral("url")).trimmed();
    const QString sha256 = stringValue(object, QStringLiteral("sha256")).trimmed();
    if (url.isEmpty() || sha256.size() != 64) {
        runtime.distributionError = QStringLiteral("分享隧道发布清单缺少有效下载地址或 SHA-256。");
        return false;
    }
    runtime.distribution = cj::sharing::TunnelDistribution{QUrl(url), sha256};
    return true;
}

QJsonObject shareFailure(const DispatchScope& scope, const QString& code, const QString& error)
{
    QJsonObject event = baseEvent(QStringLiteral("shares.result"), scope.requestId);
    event.insert(QStringLiteral("ok"), false);
    event.insert(QStringLiteral("error"), error);
    event.insert(QStringLiteral("code"), code);
    event.insert(QStringLiteral("shares"), QJsonArray{});
    event.insert(QStringLiteral("networkError"), error);
    scope.publishEvent(event);
    return event;
}

bool ensureService(ShareRuntime& runtime, const cj::native::BusinessContext& context)
{
    if (runtime.service)
        return true;

    const QString installationRoot = context.paths.installationRoot;
    QString dataRoot = context.paths.dataRoot;
    if (dataRoot.trimmed().isEmpty())
        dataRoot = QDir(installationRoot).filePath(QStringLiteral("data"));
    const QString logsRoot = context.paths.logsRoot.trimmed().isEmpty()
        ? QDir(dataRoot).filePath(QStringLiteral("logs")) : context.paths.logsRoot;

    runtime.appRoot = context.paths.appRoot;
    runtime.installationRoot = installationRoot;
    runtime.dataRoot = dataRoot;
    runtime.toolsRoot = context.paths.toolsRoot.trimmed().isEmpty()
        ? QDir(installationRoot).filePath(QStringLiteral("tools")) : context.paths.toolsRoot;
    runtime.logsRoot = logsRoot;
    runtime.libraryRoot = context.paths.imageLibraryRoot.trimmed().isEmpty()
        ? QDir(installationRoot).filePath(QStringLiteral("materials/image_library"))
        : context.paths.imageLibraryRoot;
    runtime.shareStaticRoot = existingDirectory(QStringList{
        context.paths.shareStaticRoot,
        QDir(context.paths.appRoot).filePath(QStringLiteral("share")),
        QDir(installationRoot).filePath(QStringLiteral("app/share")),
        QDir(installationRoot).filePath(QStringLiteral("share")),
    });
    runtime.staticDirectory = runtime.shareStaticRoot;
    runtime.cacheDirectory = QDir(runtime.toolsRoot).filePath(QStringLiteral("share"));

    QString helper = firstExistingPath(QStringList{
        QDir(context.paths.appRoot).filePath(
            QStringLiteral("share-protector/ChuangJie.Launcher.ShareProtector.exe")),
        QDir(installationRoot).filePath(
            QStringLiteral("app/share-protector/ChuangJie.Launcher.ShareProtector.exe")),
        QDir(installationRoot).filePath(
            QStringLiteral("share-protector/ChuangJie.Launcher.ShareProtector.exe")),
    });

    cj::sharing::ShareServiceOptions options;
    options.dataDirectory = QDir(dataRoot).filePath(QStringLiteral("shares"));
    options.libraryRoot = runtime.libraryRoot;
    options.logDirectory = QDir(logsRoot).filePath(QStringLiteral("shares"));
    options.staticDirectory = runtime.staticDirectory;
    options.startHttp = true;
    options.allowLocalUrls = true;
    options.passwordHelperPath = helper;
    options.library = cj::sharing::ShareLibraryPort::fromLibraryRoot(runtime.libraryRoot);
    ShareRuntime* runtimePointer = &runtime;
    options.routes = [runtimePointer] { return runtimePointer->routes(); };

    runtime.service = new cj::sharing::ShareService(std::move(options));
    const auto logger = context.log;
    QObject::connect(runtime.service, &cj::sharing::ShareService::errorReported,
        runtime.service, [logger](const QString& message) {
            if (!logger)
                return;
            try {
                logger(QStringLiteral("shares: ") + message);
            } catch (...) {
            }
        });
    runtime.started = true;
    return true;
}

bool ensureHttpStarted(ShareRuntime& runtime, const DispatchScope& scope)
{
    if (runtime.service->running())
        return true;
    const cj::sharing::ShareError error = runtime.service->start();
    if (!error.ok()) {
        runtime.networkError = QStringLiteral("分享服务启动失败：") + error.message;
        scope.logLine(runtime.networkError);
        return false;
    }
    runtime.networkError.clear();
    return true;
}

bool startPrimaryTunnel(ShareRuntime& runtime, const DispatchScope& scope)
{
    if (runtime.primaryTunnel.running()) {
        runtime.setPrimary(runtime.primaryTunnel.address());
        runtime.networkError.clear();
        return true;
    }
    runtime.setPrimary({});
    if (!ensureHttpStarted(runtime, scope))
        return false;
    if (!readDistribution(runtime)) {
        runtime.networkError = runtime.distributionError;
        scope.logLine(runtime.networkError);
        return false;
    }

    const QUrl origin = runtime.service->localOrigin();
    if (!origin.isValid()) {
        runtime.networkError = QStringLiteral("分享服务未提供有效的本地地址。");
        scope.logLine(runtime.networkError);
        return false;
    }

    QString error;
    const bool ok = runtime.primaryTunnel.start(origin, runtime.cacheDirectory, runtime.distribution,
        &error, std::chrono::minutes(2), std::chrono::milliseconds(50),
        [&scope] { return scope.cancelled(); });
    if (ok) {
        runtime.setPrimary(runtime.primaryTunnel.address());
        runtime.networkError.clear();
        return true;
    }
    runtime.setPrimary({});
    runtime.networkError = scope.cancelled()
        ? QStringLiteral("分享隧道连接已取消。")
        : (error.isEmpty() ? QStringLiteral("分享隧道连接失败。") : error);
    scope.logLine(runtime.networkError);
    return false;
}

} // namespace

QJsonObject Impl::handleShares(const DispatchScope& scope, const cj::native::BusinessContext& context)
{
    if (scope.requestId.isEmpty() || scope.requestId.size() > 160)
        return shareFailure(scope, QStringLiteral("invalid_request"),
            QStringLiteral("分享请求缺少有效编号。"));

    const QJsonObject& payload = context.request.payload;
    const QString action = stringValue(payload, QStringLiteral("action")).trimmed().toLower();
    if (action.isEmpty())
        return shareFailure(scope, QStringLiteral("invalid_operation"),
            QStringLiteral("分享操作缺少 action。"));

    static const QStringList readActions{QStringLiteral("list")};
    static const QStringList writeActions{
        QStringLiteral("retry"),
        QStringLiteral("create"),
        QStringLiteral("edit"),
        QStringLiteral("cancel"),
        QStringLiteral("delete"),
        QStringLiteral("restore"),
    };
    if (!readActions.contains(action) && !writeActions.contains(action))
        return shareFailure(scope, QStringLiteral("invalid_operation"),
            QStringLiteral("未知的分享操作。"));

    WriteLease lease;
    if (writeActions.contains(action)) {
        lease = acquireWriteLease(context, false);
        if (!lease.held)
            return shareFailure(scope, QStringLiteral("busy"), lease.error);
    }
    if (writeActions.contains(action) && scope.cancelled())
        return shareFailure(scope, QStringLiteral("cancelled"),
            QStringLiteral("分享操作已取消。"));

    const QJsonObject body = objectValue(payload, QStringLiteral("body"));
    return qt().invoke([this, &scope, &context, action, body]() -> QJsonObject {
        if (!shares)
            shares = std::make_unique<ShareRuntime>();
        ShareRuntime& runtime = *shares;
        if (!ensureService(runtime, context))
            return shareFailure(scope, QStringLiteral("internal_error"),
                QStringLiteral("分享服务初始化失败。"));

        // Detect a tunnel that exited between commands, so no stale public URL
        // is returned to the page.
        if (runtime.primaryAddress.isValid() && !runtime.primaryTunnel.running()) {
            runtime.setPrimary({});
            runtime.networkError = QStringLiteral("分享隧道未连接。");
        }

        const cj::sharing::ShareResultEvent serviceResult =
            runtime.service->dispatch(scope.requestId, action, body);
        QJsonObject event = serviceResult.payload;
        if (serviceResult.ok) {
            if (action == QStringLiteral("create") || action == QStringLiteral("retry")) {
                startPrimaryTunnel(runtime, scope);
                event = runtime.service->listState();
            } else if (!runtime.service->running()
                       && !event.value(QStringLiteral("networkError")).toString().isEmpty()) {
                // A persisted share needs the loopback server after a restart.
                ensureHttpStarted(runtime, scope);
                event = runtime.service->listState();
            }
        }
        if (!event.contains(QStringLiteral("type")))
            event.insert(QStringLiteral("type"), QStringLiteral("shares.result"));
        event.insert(QStringLiteral("requestId"), scope.requestId);
        if (!serviceResult.errorCode.isEmpty())
            event.insert(QStringLiteral("code"), serviceResult.errorCode);
        if (!serviceResult.error.isEmpty())
            event.insert(QStringLiteral("error"), serviceResult.error);

        if (!runtime.networkError.isEmpty() && !event.value(QStringLiteral("networkError")).toString().isEmpty())
            event.insert(QStringLiteral("networkError"), runtime.networkError);
        if (scope.cancelled())
            event.insert(QStringLiteral("cancelled"), true);
        scope.publishEvent(event);
        return event;
    });
}

} // namespace cj::business::route::detail
