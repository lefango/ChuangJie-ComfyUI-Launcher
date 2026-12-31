#include "business_router_impl.hpp"

#include <QJsonArray>

namespace cj::business::route::detail {
namespace {

QJsonObject mediaFailure(const DispatchScope& scope, const QString& type,
    const QString& code, const QString& message)
{
    QJsonObject event = baseEvent(type, scope.requestId);
    event.insert(QStringLiteral("ok"), false);
    event.insert(QStringLiteral("error"), message);
    event.insert(QStringLiteral("code"), code);
    scope.publishEvent(event);
    return failure(code, message);
}

std::optional<qint64> revisionValue(const QJsonObject& payload)
{
    const QJsonValue value = valueInsensitive(payload, QStringLiteral("revision"));
    if (!value.isDouble())
        return std::nullopt;
    return static_cast<qint64>(value.toDouble());
}

bool materialWriteOperation(const QString& operation)
{
    return operation == QStringLiteral("category.save")
        || operation == QStringLiteral("category.delete")
        || operation == QStringLiteral("material.save")
        || operation == QStringLiteral("material.delete")
        || operation == QStringLiteral("import")
        || operation == QStringLiteral("favorite");
}

} // namespace

QJsonObject Impl::handleMaterials(const DispatchScope& scope, const cj::native::BusinessContext& context)
{
    const QJsonObject& payload = context.request.payload;
    const QString requestId = scope.requestId;
    if (requestId.isEmpty() || requestId.size() > 160)
        return mediaFailure(scope, QStringLiteral("materials.result"),
            QStringLiteral("invalid_request"), QStringLiteral("素材请求标识无效。"));
    const QString operation = stringValue(payload, QStringLiteral("operation"));
    static const QStringList operations{
        QStringLiteral("library"), QStringLiteral("search"), QStringLiteral("favorite"),
        QStringLiteral("category.save"), QStringLiteral("category.delete"),
        QStringLiteral("material.save"), QStringLiteral("material.delete"),
        QStringLiteral("import"),
    };
    if (!operations.contains(operation))
        return mediaFailure(scope, QStringLiteral("materials.result"),
            QStringLiteral("invalid_operation"), QStringLiteral("未知的素材库操作。"));

    const QJsonObject body = pathOrObject(payload, QStringLiteral("body"));
    const std::optional<qint64> revision = revisionValue(payload);

    WriteLease lease;
    if (materialWriteOperation(operation)) {
        lease = acquireWriteLease(context, false);
        if (!lease.held)
            return mediaFailure(scope, QStringLiteral("materials.result"),
                QStringLiteral("busy"), lease.error);
    }

    cj::media::MediaLibrary library = context.paths.imageLibraryRoot.trimmed().isEmpty()
        ? cj::media::MediaLibrary(context.paths.installationRoot)
        : cj::media::MediaLibrary(context.paths.installationRoot, context.paths.imageLibraryRoot);
    QJsonObject result;
    const cj::media::MediaError error = library.request(operation, body, revision, &result);

    QJsonObject event = baseEvent(QStringLiteral("materials.result"), requestId);
    if (!error.ok) {
        event.insert(QStringLiteral("ok"), false);
        event.insert(QStringLiteral("error"), error.message);
        event.insert(QStringLiteral("code"), error.code);
        scope.logLine(QStringLiteral("素材库同步失败：") + error.message);
        scope.publishEvent(event);
        QJsonObject response = failure(error.code, error.message);
        response.insert(QStringLiteral("event"), event);
        return response;
    }

    event.insert(QStringLiteral("ok"), true);
    event.insert(QStringLiteral("library"), result);
    event.insert(QStringLiteral("rootPath"), library.rootPath());
    scope.publishEvent(event);
    QJsonObject response{
        {QStringLiteral("ok"), true},
        {QStringLiteral("library"), result},
        {QStringLiteral("rootPath"), library.rootPath()},
        {QStringLiteral("event"), event},
    };
    return response;
}

QJsonObject Impl::handleOutput(const DispatchScope& scope, const cj::native::BusinessContext& context)
{
    const QJsonObject& payload = context.request.payload;
    const QString requestId = scope.requestId;
    if (requestId.isEmpty() || requestId.size() > 160)
        return mediaFailure(scope, QStringLiteral("output.result"),
            QStringLiteral("invalid_request"), QStringLiteral("输出图片请求标识无效。"));
    const QString operation = stringValue(payload, QStringLiteral("operation"));
    if (operation != QStringLiteral("list") && operation != QStringLiteral("library"))
        return mediaFailure(scope, QStringLiteral("output.result"),
            QStringLiteral("invalid_operation"), QStringLiteral("未知的输出图片操作。"));

    cj::media::OutputMedia output(context.paths.installationRoot);
    QVector<cj::media::OutputMediaItem> items;
    QJsonObject result;
    const cj::media::MediaError error = output.list(&items, &result);
    if (!error.ok) {
        scope.logLine(QStringLiteral("输出图片读取失败：") + error.message);
        return mediaFailure(scope, QStringLiteral("output.result"), error.code, error.message);
    }
    QJsonObject event = baseEvent(QStringLiteral("output.result"), requestId);
    event.insert(QStringLiteral("ok"), true);
    event.insert(QStringLiteral("rootPath"), output.rootPath());
    for (auto it = result.begin(); it != result.end(); ++it)
        event.insert(it.key(), it.value());
    scope.publishEvent(event);
    QJsonObject response = result;
    response.insert(QStringLiteral("ok"), true);
    response.insert(QStringLiteral("event"), event);
    return response;
}

} // namespace cj::business::route::detail
