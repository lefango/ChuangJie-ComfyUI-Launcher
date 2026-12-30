#include "repository_internal.hpp"

#include "network_transport.hpp"
#include "process_runner.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonValue>
#include <QRegularExpression>
#include <QUrl>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace cj::repositories {

RepositoryError::RepositoryError(QString code, QString message)
    : std::runtime_error(message.toUtf8().constData())
    , code_(std::move(code))
{
}

const QString& RepositoryError::code() const
{
    return code_;
}

} // namespace cj::repositories

namespace cj::repositories::detail {
namespace {

QJsonValue property(const QJsonObject& object, const QString& name)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
            return it.value();
        }
    }
    return QJsonValue(QJsonValue::Undefined);
}

QString sanitizedDiagnostic(QString text)
{
    static const QRegularExpression userInfo(
        QStringLiteral(R"((?i)\b((?:https?|ssh)://)[^/@\s]+@)"));
    static const QRegularExpression secretQuery(
        QStringLiteral(R"((?i)([?&](?:access_token|auth|key|password|signature|sig|token)=)[^&\s]+)"));
    text.replace(userInfo, QStringLiteral("\\1***@"));
    text.replace(secretQuery, QStringLiteral("\\1***"));
    return text.trimmed();
}

} // namespace

QJsonObject ok()
{
    return QJsonObject{{QStringLiteral("ok"), true}};
}

QJsonObject okWith(const QJsonObject& fields)
{
    QJsonObject result = fields;
    result.insert(QStringLiteral("ok"), true);
    return result;
}

QJsonObject failure(const QString& code, const QString& message)
{
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
    };
}

QString stringValue(const QJsonObject& object, const QString& name)
{
    const QJsonValue value = property(object, name);
    if (!value.isString()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("缺少字符串参数：%1").arg(name));
    }
    return value.toString();
}

QString optionalString(const QJsonObject& object, const QString& name, const QString& fallback)
{
    const QJsonValue value = property(object, name);
    if (value.isUndefined() || value.isNull()) {
        return fallback;
    }
    if (!value.isString()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("参数 %1 必须为字符串").arg(name));
    }
    return value.toString();
}

bool boolValue(const QJsonObject& object, const QString& name, bool fallback)
{
    const QJsonValue value = property(object, name);
    if (value.isUndefined() || value.isNull()) {
        return fallback;
    }
    if (!value.isBool()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("参数 %1 必须为布尔值").arg(name));
    }
    return value.toBool();
}

int intValue(const QJsonObject& object, const QString& name, int fallback, int minimum, int maximum)
{
    const QJsonValue value = property(object, name);
    if (value.isUndefined() || value.isNull()) {
        return fallback;
    }
    if (!value.isDouble()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("参数 %1 必须为整数").arg(name));
    }
    const qint64 number = value.toInteger(-1);
    if (number < minimum || number > maximum) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("参数 %1 超出允许范围").arg(name));
    }
    return static_cast<int>(number);
}

bool containsControl(const QString& value)
{
    return std::any_of(value.cbegin(), value.cend(), [](QChar character) {
        const QChar::Category category = character.category();
        return category == QChar::Other_Control || category == QChar::Other_Format;
    });
}

void requireSafeName(const QString& value, const QString& label, const QString& code)
{
    if (value.isEmpty() || value.startsWith(QLatin1Char('-')) || containsControl(value)) {
        throw RepositoryError(code, QStringLiteral("%1无效").arg(label));
    }
}

void validateRevision(const QString& revision)
{
    requireSafeName(revision, QStringLiteral("版本名称"), QStringLiteral("invalid_revision"));
}

void validateRepository(const QString& repository)
{
    if (repository.isEmpty() || repository.startsWith(QLatin1Char('-')) || containsControl(repository)) {
        throw RepositoryError(QStringLiteral("invalid_repository"), QStringLiteral("仓库地址无效"));
    }
    const QFileInfo local(repository);
    if (local.isAbsolute() && local.exists() && local.isDir()) {
        return;
    }
    const QUrl url(repository, QUrl::StrictMode);
    if (!url.isValid() || url.isRelative() || url.host().isEmpty()
        || (url.scheme() != QStringLiteral("https") && url.scheme() != QStringLiteral("ssh"))) {
        throw RepositoryError(QStringLiteral("invalid_repository"),
            QStringLiteral("请填写 HTTPS / SSH 仓库地址或现有本地仓库路径"));
    }
}

QString normalizeAbsolutePath(const QString& value, const QString& label)
{
    if (value.isEmpty() || value.startsWith(QLatin1Char('-')) || containsControl(value)) {
        throw RepositoryError(QStringLiteral("invalid_path"), QStringLiteral("%1无效").arg(label));
    }
    const QFileInfo info(value);
    if (!info.isAbsolute()) {
        throw RepositoryError(QStringLiteral("invalid_path"),
            QStringLiteral("%1必须为绝对路径").arg(label));
    }
    return QDir::cleanPath(info.absoluteFilePath());
}

QString normalizeGitMirrorPrefix(const QString& value)
{
    if (value.trimmed().isEmpty()) {
        return {};
    }
    const QUrl url(value, QUrl::StrictMode);
    if (!cj::network::MirrorRouter::isValidCustomMirror(url)) {
        throw RepositoryError(QStringLiteral("invalid_network"),
            QStringLiteral("Git 镜像地址必须为不含凭据的 HTTPS 地址"));
    }
    QString prefix = url.toString(QUrl::FullyEncoded);
    while (prefix.endsWith(QLatin1Char('/'))) {
        prefix.chop(1);
    }
    return prefix;
}

QString joinFailure(const ProcessResult& result)
{
    QString message = QStringLiteral("命令失败 (%1)：%2\n%3")
                          .arg(result.exitCode)
                          .arg(sanitizedDiagnostic(result.standardError),
                               sanitizedDiagnostic(result.standardOutput));
    return message.trimmed();
}

GitProfile parseProfile(const QJsonObject& request)
{
    QJsonObject source = request;
    for (const QString& key : {QStringLiteral("profile"), QStringLiteral("environment")}) {
        const QJsonValue candidate = property(request, key);
        if (candidate.isObject()) {
            source = candidate.toObject();
            break;
        }
    }

    GitProfile profile;
    profile.id = optionalString(source, QStringLiteral("id"));
    profile.comfyPath = normalizeAbsolutePath(
        stringValue(source, QStringLiteral("comfyPath")), QStringLiteral("ComfyUI 路径"));
    profile.pythonPath = optionalString(source, QStringLiteral("pythonPath"));
    profile.gitPath = optionalString(source, QStringLiteral("gitPath"), QStringLiteral("git"));
    if (profile.gitPath.isEmpty() || containsControl(profile.gitPath)) {
        throw RepositoryError(QStringLiteral("invalid_path"), QStringLiteral("Git 可执行文件路径无效"));
    }
    return profile;
}

QJsonObject parseNetwork(const QJsonObject& request)
{
    QJsonObject source;
    const QJsonValue direct = property(request, QStringLiteral("network"));
    if (direct.isObject()) {
        source = direct.toObject();
    } else if (!direct.isUndefined() && !direct.isNull()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("network 必须为对象"));
    } else {
        const QJsonValue settings = property(request, QStringLiteral("settings"));
        if (settings.isObject()) {
            const QJsonValue nested = property(settings.toObject(), QStringLiteral("network"));
            if (nested.isObject()) {
                source = nested.toObject();
            }
        }
    }

    const QJsonValue mirrors = property(source, QStringLiteral("mirrors"));
    if (!mirrors.isUndefined() && !mirrors.isNull() && !mirrors.isObject()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("network.mirrors 必须为对象"));
    }
    const QJsonValue proxy = property(source, QStringLiteral("proxyAddress"));
    if (!proxy.isUndefined() && !proxy.isNull() && !proxy.isString()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("network.proxyAddress 必须为字符串"));
    }
    return source;
}

QString requestGitMirrorPrefix(const QJsonObject& request)
{
    const QJsonValue direct = property(request, QStringLiteral("gitMirrorPrefix"));
    if (!direct.isUndefined() && !direct.isNull()) {
        if (!direct.isString()) {
            throw RepositoryError(QStringLiteral("invalid_arguments"),
                QStringLiteral("gitMirrorPrefix 必须为字符串"));
        }
        return normalizeGitMirrorPrefix(direct.toString());
    }
    const QJsonValue nested = property(parseNetwork(request), QStringLiteral("gitMirrorPrefix"));
    if (nested.isUndefined() || nested.isNull()) {
        return {};
    }
    if (!nested.isString()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("network.gitMirrorPrefix 必须为字符串"));
    }
    return normalizeGitMirrorPrefix(nested.toString());
}

GitContext makeGitContext(const GitProfile& profile, const QJsonObject& request,
    const QString& channel, const QString& repositoryPath)
{
    GitContext context;
    context.repositoryPath = repositoryPath.isEmpty()
        ? profile.comfyPath
        : normalizeAbsolutePath(repositoryPath, QStringLiteral("仓库路径"));
    context.gitPath = profile.gitPath;
    context.channel = channel.isEmpty() ? QStringLiteral("git") : channel;
    context.gitMirrorPrefix = requestGitMirrorPrefix(request);

    const QJsonObject network = parseNetwork(request);
    context.proxyAddress = optionalString(network, QStringLiteral("proxyAddress"));
    if (!context.proxyAddress.trimmed().isEmpty()) {
        QNetworkProxy proxy;
        QString safeError;
        if (!cj::network::MirrorRouter::parseProxy(context.proxyAddress, &proxy, &safeError)) {
            throw RepositoryError(QStringLiteral("invalid_network"),
                safeError.isEmpty() ? QStringLiteral("代理地址格式无效") : safeError);
        }
    }
    const QJsonValue mirrors = property(network, QStringLiteral("mirrors"));
    if (mirrors.isObject()) {
        context.mirrorsEnabled = true;
        context.mirrors = mirrors.toObject();
    }
    return context;
}

ProcessRunner defaultProcessRunner()
{
    return [](const ProcessCommand& command) {
        QJsonArray arguments;
        for (const QString& argument : command.arguments) {
            arguments.append(argument);
        }
        QJsonObject environment;
        for (auto it = command.environment.constBegin(); it != command.environment.constEnd(); ++it) {
            environment.insert(it.key(), it.value());
        }
        const QJsonObject response = cj::process::run(QJsonObject{
            {QStringLiteral("operationId"),
             command.operationId.isEmpty()
                 ? QStringLiteral("repositories-%1").arg(
                       QUuid::createUuid().toString(QUuid::WithoutBraces))
                 : command.operationId},
            {QStringLiteral("executable"), command.executable},
            {QStringLiteral("arguments"), arguments},
            {QStringLiteral("workingDirectory"), command.workingDirectory},
            {QStringLiteral("environment"), environment},
        });
        if (!response.value(QStringLiteral("ok")).toBool()) {
            throw RepositoryError(
                response.value(QStringLiteral("code")).toString(QStringLiteral("command_failed")),
                response.value(QStringLiteral("message")).toString(QStringLiteral("命令启动失败")));
        }
        return ProcessResult{
            static_cast<int>(response.value(QStringLiteral("exitCode")).toInteger(-1)),
            response.value(QStringLiteral("standardOutput")).toString(),
            response.value(QStringLiteral("standardError")).toString(),
            response.value(QStringLiteral("timedOut")).toBool(),
            response.value(QStringLiteral("cancelled")).toBool(),
        };
    };
}

} // namespace cj::repositories::detail
