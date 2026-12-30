#include "cj/core/packages.hpp"

#include "network_transport.hpp"
#include "process_runner.h"
#include "tool_archive.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QRegularExpression>
#include <QMutex>
#include <QMutexLocker>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>

#include <array>
#include <atomic>
#include <chrono>
#include <optional>
#include <QSet>
#include <algorithm>
#include <thread>

namespace cj::packages {
namespace {

struct Context {
    QString operationId;
    ProgressCallback progress;
    CancelledCallback cancelled;
    LogCallback log;
};

struct ProcessOutcome {
    bool ok = false;
    bool retryable = false;
    bool cancelled = false;
    QString code;
    QString message;
    QString standardOutput;
    QString standardError;
    int exitCode = -1;
    QString operationId;
};

QJsonObject errorObject(const QString& code, const QString& message, bool retryable = false)
{
    return {
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
        {QStringLiteral("retryable"), retryable},
    };
}

QString generateOperationId(const QJsonObject& request)
{
    const QString requested = request.value(QStringLiteral("operationId")).toString().trimmed();
    return requested.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : requested;
}

bool isCancelled(const Context& context)
{
    return context.cancelled && context.cancelled();
}

void reportProgress(const Context& context, const QString& stage, const QString& message,
    std::optional<qint64> current = std::nullopt, std::optional<qint64> total = std::nullopt)
{
    if (!context.progress)
        return;
    QJsonObject event{
        {QStringLiteral("operationId"), context.operationId},
        {QStringLiteral("stage"), stage},
        {QStringLiteral("message"), message},
    };
    if (current)
        event.insert(QStringLiteral("current"), *current);
    if (total)
        event.insert(QStringLiteral("total"), *total);
    if (current && total && *total > 0)
        event.insert(QStringLiteral("percent"), qBound(0.0, 100.0 * *current / *total, 100.0));
    context.progress(event);
}

QString resolvePath(const QJsonValue& value, const QString& workingDirectory, QString* error)
{
    if (!value.isString() || value.toString().trimmed().isEmpty()) {
        if (error) *error = QStringLiteral("path must be a non-empty string");
        return {};
    }
    QString path = value.toString().trimmed();
    if (path.contains(QChar::Null)) {
        if (error) *error = QStringLiteral("path contains a NUL character");
        return {};
    }
    if (!QDir::isAbsolutePath(path) && !workingDirectory.isEmpty())
        path = QDir(workingDirectory).filePath(path);
    if (!QDir::isAbsolutePath(path)) {
        if (error) *error = QStringLiteral("path must be absolute");
        return {};
    }
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

QString workingDirectory(const QJsonObject& request, QString* error)
{
    const QJsonValue value = request.value(QStringLiteral("workingDirectory"));
    if (value.isUndefined() || value.isNull())
        return {};
    if (!value.isString()) {
        if (error) *error = QStringLiteral("workingDirectory must be a string");
        return {};
    }
    QString path = value.toString().trimmed();
    if (path.isEmpty())
        return {};
    if (!QDir::isAbsolutePath(path)) {
        if (error) *error = QStringLiteral("workingDirectory must be absolute");
        return {};
    }
    path = QDir::cleanPath(path);
    if (!QFileInfo(path).isDir()) {
        if (error) *error = QStringLiteral("workingDirectory does not exist");
        return {};
    }
    return path;
}

QStringList stringList(const QJsonValue& value, bool* ok)
{
    QStringList result;
    *ok = false;
    if (!value.isArray())
        return result;
    for (const QJsonValue& item : value.toArray()) {
        if (!item.isString())
            return result;
        result.append(item.toString());
    }
    *ok = true;
    return result;
}

bool validPackageSpec(const QString& spec)
{
    if (spec.trimmed().isEmpty() || spec.trimmed().startsWith(QLatin1Char('-')))
        return false;
    for (const QChar ch : spec) {
        if (ch.isNull() || ch.category() == QChar::Other_Control)
            return false;
    }
    return true;
}

bool validPackageName(const QString& name)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.-]*\\z"));
    return pattern.match(name).hasMatch();
}

QJsonArray toJsonArray(const QStringList& values)
{
    QJsonArray result;
    for (const QString& value : values)
        result.append(value);
    return result;
}

QStringList argumentsFromRequest(const QJsonObject& request, const QString& key, bool* ok)
{
    const QJsonValue value = request.value(key);
    if (value.isUndefined() || value.isNull()) {
        *ok = true;
        return {};
    }
    return stringList(value, ok);
}

QString sanitizedDiagnostic(const QString& text)
{
    static const QRegularExpression userInfo(
        QStringLiteral("(https?://)[^/@\\s]+@"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression querySecret(
        QStringLiteral("([?&](?:token|access_token|auth|password|passwd|sig|signature|key|apikey)=)[^&\\s]+"),
        QRegularExpression::CaseInsensitiveOption);
    QString result = text;
    result.replace(userInfo, QStringLiteral("\\1***@"));
    result.replace(querySecret, QStringLiteral("\\1***"));
    return result;
}

QJsonObject buildEnvironment(const QJsonObject& network, const QJsonValue& extra, QString* error)
{
    QJsonObject environment{
        {QStringLiteral("PIP_CONFIG_FILE"), QStringLiteral("NUL")},
        {QStringLiteral("PIP_NO_INPUT"), QStringLiteral("1")},
        {QStringLiteral("PIP_DISABLE_PIP_VERSION_CHECK"), QStringLiteral("1")},
        {QStringLiteral("PIP_DEFAULT_TIMEOUT"), QStringLiteral("120")},
        {QStringLiteral("PIP_RETRIES"), QStringLiteral("5")},
        {QStringLiteral("PYTHONNOUSERSITE"), QStringLiteral("1")},
        {QStringLiteral("PYTHONSAFEPATH"), QStringLiteral("1")},
        {QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8")},
        {QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1")},
        {QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1")},
        {QStringLiteral("PYTHONPATH"), QJsonValue::Null},
        {QStringLiteral("PYTHONHOME"), QJsonValue::Null},
        {QStringLiteral("PYTHONSTARTUP"), QJsonValue::Null},
        {QStringLiteral("PIP_INDEX_URL"), QJsonValue::Null},
        {QStringLiteral("PIP_EXTRA_INDEX_URL"), QJsonValue::Null},
        {QStringLiteral("PIP_TARGET"), QJsonValue::Null},
        {QStringLiteral("PIP_USER"), QJsonValue::Null},
    };

    const QString proxy = network.value(QStringLiteral("proxyAddress")).toString().trimmed();
    if (!proxy.isEmpty()) {
        QNetworkProxy parsed;
        QString safeError;
        if (!cj::network::MirrorRouter::parseProxy(proxy, &parsed, &safeError)) {
            if (error) *error = safeError.isEmpty() ? QStringLiteral("proxyAddress is invalid") : safeError;
            return {};
        }
        for (const QString& key : {QStringLiteral("HTTP_PROXY"), QStringLiteral("HTTPS_PROXY"),
                 QStringLiteral("http_proxy"), QStringLiteral("https_proxy")})
            environment.insert(key, proxy);
    }
    const QString hf = network.value(QStringLiteral("huggingFaceEndpoint")).toString().trimmed();
    if (!hf.isEmpty())
        environment.insert(QStringLiteral("HF_ENDPOINT"), hf);

    if (!extra.isUndefined() && !extra.isNull()) {
        if (!extra.isObject()) {
            if (error) *error = QStringLiteral("environment must be an object");
            return {};
        }
        const QJsonObject overrides = extra.toObject();
        for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
            if (it.key().isEmpty() || it.key().contains(QChar::Null)) {
                if (error) *error = QStringLiteral("environment names must not be empty");
                return {};
            }
            if (it.value().isNull() || it.value().isString())
                environment.insert(it.key(), it.value());
            else {
                if (error) *error = QStringLiteral("environment values must be strings or null");
                return {};
            }
        }
    }
    return environment;
}

bool validateIndexUrl(const QString& text, bool allowLoopbackHttp, QString* error)
{
    const QUrl url(text);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()
        || (url.scheme() != QStringLiteral("https")
            && !(allowLoopbackHttp && url.scheme() == QStringLiteral("http")
                && (url.host() == QStringLiteral("127.0.0.1") || url.host() == QStringLiteral("localhost"))))) {
        if (error) *error = QStringLiteral("pip index must be a valid HTTPS URL");
        return false;
    }
    return true;
}

struct RouteSelection {
    QStringList indexUrls;
    QStringList extraIndexUrls;
    QString choice;
    QString configuredUrl;
    bool noIndex = false;
};

RouteSelection selectRoute(const QJsonObject& request, QString* error)
{
    RouteSelection selection;
    const QJsonObject network = request.value(QStringLiteral("network")).toObject();
    selection.noIndex = request.value(QStringLiteral("noIndex")).toBool(false);
    selection.choice = network.value(QStringLiteral("mirrors")).toObject()
        .value(QStringLiteral("pip")).toString().trimmed();
    if (selection.choice.isEmpty())
        selection.choice = request.value(QStringLiteral("mirror")).toString().trimmed();
    if (selection.choice.isEmpty())
        selection.choice = QStringLiteral("auto");

    QString configured = request.value(QStringLiteral("indexUrl")).toString().trimmed();
    if (configured.isEmpty())
        configured = network.value(QStringLiteral("pipIndexUrl")).toString().trimmed();
    selection.configuredUrl = configured;
    const bool allowHttp = request.value(QStringLiteral("allowHttpIndex")).toBool(false);

    if (selection.noIndex)
        return selection;
    if (!configured.isEmpty()) {
        if (!validateIndexUrl(configured, allowHttp, error))
            return {};
        selection.indexUrls.append(configured);
    } else {
        const auto ranked = cj::network::MirrorRouter::rank(
            QStringLiteral("pip"), selection.choice, QString(), {});
        for (const auto& source : ranked)
            selection.indexUrls.append(source.url.toString(QUrl::FullyEncoded));
    }
    if (selection.indexUrls.isEmpty()) {
        if (!validateIndexUrl(QStringLiteral("https://pypi.org/simple"), allowHttp, error))
            return {};
        selection.indexUrls.append(QStringLiteral("https://pypi.org/simple"));
    }

    // A PyTorch index carries CUDA wheels while ordinary dependencies come from
    // PyPI. Keep both indexes whenever the selected index is download.pytorch.org.
    const QUrl first(selection.indexUrls.first());
    if (first.host() == QStringLiteral("download.pytorch.org")
        && first.path().startsWith(QStringLiteral("/whl/"))) {
        const auto pypi = cj::network::MirrorRouter::rank(
            QStringLiteral("pip"), QStringLiteral("auto"), QString(), {});
        for (const auto& source : pypi) {
            const QString url = source.url.toString(QUrl::FullyEncoded);
            if (url != selection.indexUrls.first()) {
                selection.extraIndexUrls.append(url);
                break;
            }
        }
    }
    return selection;
}

void reportPipProgress(const QString& output, const Context& context)
{
    static const QRegularExpression pattern(QStringLiteral("Progress\\s+(\\d+)\\s+of\\s+(\\d+)"));
    auto it = pattern.globalMatch(output);
    QRegularExpressionMatch last;
    while (it.hasNext()) {
        last = it.next();
        if (last.hasMatch())
            reportProgress(context, QStringLiteral("download"), QStringLiteral("pip download"),
                last.captured(1).toLongLong(), last.captured(2).toLongLong());
    }
}

ProcessOutcome runProcess(const QString& executable, const QStringList& arguments,
    const QString& directory, const QJsonObject& environment, const Context& context,
    int timeoutMs, const QString& stage)
{
    ProcessOutcome outcome;
    if (isCancelled(context)) {
        outcome.cancelled = true;
        outcome.code = QStringLiteral("cancelled");
        outcome.message = QStringLiteral("operation was cancelled");
        return outcome;
    }
    reportProgress(context, stage, QStringLiteral("starting ") + QFileInfo(executable).fileName());
    if (context.log)
        context.log(QStringLiteral("running ") + QFileInfo(executable).fileName()
            + QStringLiteral(" (") + stage + QLatin1Char(')'));

    QJsonObject prepareRequest{
        {QStringLiteral("executable"), executable},
        {QStringLiteral("arguments"), toJsonArray(arguments)},
        {QStringLiteral("environment"), environment},
    };
    const QJsonObject prepared = cj::process::prepare(prepareRequest);
    if (!prepared.value(QStringLiteral("ok")).toBool()) {
        outcome.code = QStringLiteral("invalid_arguments");
        outcome.message = prepared.value(QStringLiteral("message")).toString();
        return outcome;
    }

    outcome.operationId = context.operationId + QLatin1Char('-')
        + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject runRequest{
        {QStringLiteral("operationId"), outcome.operationId},
        {QStringLiteral("executable"), executable},
        {QStringLiteral("arguments"), prepared.value(QStringLiteral("arguments"))},
        {QStringLiteral("environment"), environment},
    };
    if (!directory.isEmpty())
        runRequest.insert(QStringLiteral("workingDirectory"), directory);
    if (timeoutMs > 0)
        runRequest.insert(QStringLiteral("timeoutMs"), timeoutMs);

    std::jthread watcher;
    if (context.cancelled) {
        const CancelledCallback cancelled = context.cancelled;
        const QString childId = outcome.operationId;
        watcher = std::jthread([cancelled, childId](std::stop_token stop) {
            while (!stop.stop_requested()) {
                if (cancelled()) {
                    QJsonObject cancelRequest{{QStringLiteral("operationId"), childId}};
                    const QJsonObject acknowledged = cj::process::cancel(cancelRequest);
                    if (acknowledged.value(QStringLiteral("cancelRequested")).toBool())
                        return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
            }
        });
    }
    const QJsonObject result = cj::process::run(runRequest);
    if (watcher.joinable())
        watcher.request_stop();

    outcome.standardOutput = sanitizedDiagnostic(result.value(QStringLiteral("standardOutput")).toString());
    outcome.standardError = sanitizedDiagnostic(result.value(QStringLiteral("standardError")).toString());
    outcome.exitCode = result.value(QStringLiteral("exitCode")).toInt(-1);
    const bool timedOut = result.value(QStringLiteral("timedOut")).toBool();
    const bool wasCancelled = result.value(QStringLiteral("cancelled")).toBool();
    if (context.log) {
        for (const QString& line : outcome.standardOutput.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
            context.log(line);
        for (const QString& line : outcome.standardError.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
            context.log(line);
    }
    reportPipProgress(outcome.standardOutput, context);

    if (wasCancelled || isCancelled(context)) {
        outcome.cancelled = true;
        outcome.code = QStringLiteral("cancelled");
        outcome.message = QStringLiteral("operation was cancelled");
        return outcome;
    }
    if (timedOut) {
        outcome.retryable = true;
        outcome.code = QStringLiteral("timeout");
        outcome.message = QStringLiteral("process timed out");
        return outcome;
    }
    if (outcome.exitCode != 0 || !result.value(QStringLiteral("ok")).toBool()) {
        const QString diagnostic = outcome.standardError + QLatin1Char('\n') + outcome.standardOutput;
        outcome.retryable = cj::network::NetworkCommandRunner::isTransportFailure(diagnostic);
        outcome.code = outcome.retryable ? QStringLiteral("network") : QStringLiteral("process_failed");
        QString detail = outcome.standardError.trimmed();
        if (detail.isEmpty())
            detail = outcome.standardOutput.trimmed();
        if (detail.size() > 4000)
            detail = detail.right(4000);
        outcome.message = detail.isEmpty()
            ? QStringLiteral("process exited with code ") + QString::number(outcome.exitCode)
            : detail;
        return outcome;
    }
    outcome.ok = true;
    return outcome;
}

QJsonObject outcomeObject(const ProcessOutcome& outcome, const QString& stage)
{
    if (outcome.ok)
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("exitCode"), outcome.exitCode},
            {QStringLiteral("standardOutput"), outcome.standardOutput},
            {QStringLiteral("standardError"), outcome.standardError},
        };
    QJsonObject error = errorObject(outcome.code, outcome.message, outcome.retryable);
    error.insert(QStringLiteral("exitCode"), outcome.exitCode);
    error.insert(QStringLiteral("standardOutput"), outcome.standardOutput);
    error.insert(QStringLiteral("standardError"), outcome.standardError);
    error.insert(QStringLiteral("stage"), stage);
    return error;
}

bool sleepInterruptible(std::chrono::milliseconds duration, const Context& context)
{
    const auto deadline = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < deadline) {
        if (isCancelled(context))
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    return !isCancelled(context);
}

QJsonObject runPipWithRoute(const Context& context, const QString& pythonPath, const QString& working,
    const QJsonObject& environment, RouteSelection route, const QStringList& baseArguments,
    const QJsonObject& request, const QString& stage)
{
    const QJsonObject retry = request.value(QStringLiteral("retry")).toObject();
    const int maxAttempts = qBound(1, request.value(QStringLiteral("maxAttempts"))
        .toInt(retry.value(QStringLiteral("maxAttempts")).toInt(3)), 20);
    const qint64 initialDelay = qBound<qint64>(qint64(0), request.value(QStringLiteral("retryDelayMs"))
        .toInteger(retry.value(QStringLiteral("delayMs")).toInteger(500)), qint64(60'000));
    const qint64 maxDelay = qBound<qint64>(initialDelay, request.value(QStringLiteral("maxRetryDelayMs"))
        .toInteger(retry.value(QStringLiteral("maxDelayMs")).toInteger(30'000)), qint64(300'000));
    const int timeoutMs = request.value(QStringLiteral("timeoutMs")).toInt(stage == QStringLiteral("pip install")
        ? 90 * 60 * 1000 : 30 * 60 * 1000);

    if (route.noIndex) {
        const QStringList prefix{QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("install"),
            QStringLiteral("--disable-pip-version-check"), QStringLiteral("--no-input"), QStringLiteral("--no-index")};
        const QStringList args = prefix + baseArguments;
        const ProcessOutcome outcome = runProcess(pythonPath, args, working, environment, context, timeoutMs, stage);
        return outcomeObject(outcome, stage);
    }

    QString lastCode = QStringLiteral("network");
    QString lastMessage = QStringLiteral("no pip index candidate was available");
    bool lastRetryable = true;
    for (const QString& index : route.indexUrls) {
        QStringList base{QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("install"),
            QStringLiteral("--disable-pip-version-check"), QStringLiteral("--no-input"),
            QStringLiteral("--index-url"), index};
        for (const QString& extra : route.extraIndexUrls)
            base.append(QStringList{QStringLiteral("--extra-index-url"), extra});
        base.append(baseArguments);

        for (int attempt = 1; attempt <= maxAttempts; ++attempt) {
            if (isCancelled(context)) {
                QJsonObject error = errorObject(QStringLiteral("cancelled"), QStringLiteral("operation was cancelled"));
                error.insert(QStringLiteral("stage"), stage);
                return error;
            }
            const ProcessOutcome outcome = runProcess(
                pythonPath, base, working, environment, context, timeoutMs, stage);
            if (outcome.ok) {
                QJsonObject success = outcomeObject(outcome, stage);
                success.insert(QStringLiteral("indexUrl"), index);
                return success;
            }
            lastCode = outcome.code;
            lastMessage = outcome.message;
            lastRetryable = outcome.retryable;
            if (outcome.cancelled)
                break;
            if (!outcome.retryable)
                return outcomeObject(outcome, stage);
            if (attempt < maxAttempts) {
                const qint64 delay = qMin(maxDelay, initialDelay * attempt);
                if (context.log)
                    context.log(QStringLiteral("pip transport retry ") + QString::number(attempt + 1)
                        + QStringLiteral("/") + QString::number(maxAttempts) + QStringLiteral(" after ")
                        + QString::number(delay) + QStringLiteral(" ms"));
                if (!sleepInterruptible(std::chrono::milliseconds(delay), context)) {
                    QJsonObject error = errorObject(QStringLiteral("cancelled"), QStringLiteral("operation was cancelled"));
                    error.insert(QStringLiteral("stage"), stage);
                    return error;
                }
            }
        }
        if (context.log)
            context.log(QStringLiteral("pip index failed, trying next route candidate"));
    }
    QJsonObject error = errorObject(lastCode, lastMessage, lastRetryable);
    error.insert(QStringLiteral("stage"), stage);
    return error;
}

QJsonObject operationList(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    QString pathError;
    const QString python = resolvePath(request.value(QStringLiteral("pythonPath")), working, &pathError);
    if (!pathError.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), pathError);
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);

    const ProcessOutcome outcome = runProcess(python,
        {QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("list"),
            QStringLiteral("--format=json"), QStringLiteral("--disable-pip-version-check")},
        working, environment, context, request.value(QStringLiteral("timeoutMs")).toInt(120'000),
        QStringLiteral("pip list"));
    if (!outcome.ok)
        return outcomeObject(outcome, QStringLiteral("pip list"));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(outcome.standardOutput.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isArray())
        return errorObject(QStringLiteral("invalid_output"), QStringLiteral("pip list did not return JSON"));
    QJsonArray packages;
    for (const QJsonValue& value : document.array()) {
        const QJsonObject item = value.toObject();
        packages.append(QJsonObject{
            {QStringLiteral("name"), item.value(QStringLiteral("name")).toString()},
            {QStringLiteral("version"), item.value(QStringLiteral("version")).toString()},
        });
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("packages"), packages},
    };
}

QJsonObject operationInstall(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString python = resolvePath(request.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    bool packagesOk = false;
    QStringList packages = stringList(request.value(QStringLiteral("packages")), &packagesOk);
    if (!packagesOk || packages.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("packages must be a non-empty array of strings"));
    for (QString& spec : packages) {
        if (!validPackageSpec(spec))
            return errorObject(QStringLiteral("invalid_arguments"),
                QStringLiteral("package specs must not start with '-' or contain control characters"));
        if (spec.endsWith(QStringLiteral(".whl"), Qt::CaseInsensitive) && !spec.contains(QStringLiteral("://"))) {
            const QString wheel = resolvePath(QJsonValue(spec), working, &error);
            if (!error.isEmpty() || !QFileInfo(wheel).isFile())
                return errorObject(QStringLiteral("invalid_arguments"),
                    QStringLiteral("wheel path does not exist: ") + spec);
            spec = wheel;
        }
    }
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    RouteSelection route = selectRoute(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_network"), error);
    return runPipWithRoute(context, python, working, environment, route, packages, request,
        QStringLiteral("pip install"));
}

QJsonObject operationUninstall(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString python = resolvePath(request.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    bool packagesOk = false;
    const QStringList packages = stringList(request.value(QStringLiteral("packages")), &packagesOk);
    if (!packagesOk || packages.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("packages must be a non-empty array of strings"));
    for (const QString& name : packages) {
        if (!validPackageName(name))
            return errorObject(QStringLiteral("invalid_arguments"),
                QStringLiteral("uninstall accepts package names only: ") + name);
    }
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    QStringList args{QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("uninstall"),
        QStringLiteral("-y"), QStringLiteral("--disable-pip-version-check")};
    args.append(packages);
    const ProcessOutcome outcome = runProcess(python, args, working, environment, context,
        request.value(QStringLiteral("timeoutMs")).toInt(10 * 60 * 1000), QStringLiteral("pip uninstall"));
    return outcomeObject(outcome, QStringLiteral("pip uninstall"));
}

QJsonObject operationRequirements(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString python = resolvePath(request.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString requirements = resolvePath(request.value(QStringLiteral("requirementsPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    if (!QFileInfo(requirements).isFile())
        return errorObject(QStringLiteral("requirements_missing"),
            QStringLiteral("requirements file does not exist: ") + requirements);
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    RouteSelection route = selectRoute(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_network"), error);
    QStringList args{QStringLiteral("-r"), requirements};
    return runPipWithRoute(context, python, working, environment, route, args, request,
        QStringLiteral("pip requirements"));
}

QJsonObject operationCheck(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString python = resolvePath(request.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    const ProcessOutcome outcome = runProcess(python,
        {QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("check"),
            QStringLiteral("--disable-pip-version-check")},
        working, environment, context, request.value(QStringLiteral("timeoutMs")).toInt(120'000),
        QStringLiteral("pip check"));
    return outcomeObject(outcome, QStringLiteral("pip check"));
}

QJsonObject operationFreeze(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString python = resolvePath(request.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    const ProcessOutcome outcome = runProcess(python,
        {QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("freeze"), QStringLiteral("--all"),
            QStringLiteral("--disable-pip-version-check")},
        working, environment, context, request.value(QStringLiteral("timeoutMs")).toInt(120'000),
        QStringLiteral("pip freeze"));
    if (!outcome.ok)
        return outcomeObject(outcome, QStringLiteral("pip freeze"));
    QJsonArray lines;
    for (const QString& line : outcome.standardOutput.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
        lines.append(line.trimmed());
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("packages"), lines}};
}

QString venvPythonPath(const QString& venvPath)
{
#ifdef Q_OS_WIN
    return QDir(venvPath).filePath(QStringLiteral("Scripts/python.exe"));
#else
    return QDir(venvPath).filePath(QStringLiteral("bin/python"));
#endif
}

QJsonObject operationVenv(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString seed = resolvePath(request.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString venvPath = resolvePath(request.value(QStringLiteral("venvPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);

    const QString venvPython = venvPythonPath(venvPath);
    bool created = false;
    if (!QFileInfo(venvPython).isFile()) {
        if (!isCancelled(context)) {
            const QString parent = QFileInfo(venvPath).absolutePath();
            if (!QDir().mkpath(parent))
                return errorObject(QStringLiteral("io"), QStringLiteral("cannot create venv parent directory"));
            QStringList args{QStringLiteral("-I"), QStringLiteral("-m"), QStringLiteral("venv")};
            if (request.value(QStringLiteral("clear")).toBool(false))
                args.append(QStringLiteral("--clear"));
            args.append(venvPath);
            const ProcessOutcome outcome = runProcess(seed, args, working, environment, context,
                request.value(QStringLiteral("timeoutMs")).toInt(15 * 60 * 1000), QStringLiteral("venv"));
            if (!outcome.ok)
                return outcomeObject(outcome, QStringLiteral("venv"));
            created = true;
        }
    }
    if (!QFileInfo(venvPython).isFile())
        return errorObject(QStringLiteral("venv_failed"),
            QStringLiteral("venv did not create a Python interpreter: ") + venvPython);

    // Ensure pip exists so later package operations work offline on fresh venvs.
    const ProcessOutcome pip = runProcess(venvPython,
        {QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("--version")},
        working, environment, context, 60'000, QStringLiteral("venv pip"));
    if (!pip.ok) {
        const ProcessOutcome ensured = runProcess(venvPython,
            {QStringLiteral("-m"), QStringLiteral("ensurepip"), QStringLiteral("--upgrade")},
            working, environment, context, 10 * 60 * 1000, QStringLiteral("ensurepip"));
        if (!ensured.ok)
            return outcomeObject(ensured, QStringLiteral("ensurepip"));
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("venvPath"), venvPath},
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("created"), created},
        {QStringLiteral("reused"), !created},
    };
}

QString probeScript()
{
    return QStringLiteral(R"PY(
import importlib.metadata as metadata, json, os, sys, sysconfig
result = {
    "version": "%d.%d.%d" % sys.version_info[:3],
    "executable": os.path.abspath(sys.executable),
    "realExecutable": os.path.realpath(sys.executable),
    "baseExecutable": os.path.abspath(getattr(sys, "_base_executable", sys.executable)),
    "prefix": sys.prefix,
    "basePrefix": sys.base_prefix,
    "platform": sysconfig.get_platform(),
    "pythonTag": "cp%d%d%s" % (sys.version_info.major, sys.version_info.minor, "t" if sysconfig.get_config_var("Py_GIL_DISABLED") else ""),
    "venv": sys.prefix != sys.base_prefix,
    "torchVersion": "",
    "torchvisionVersion": "",
    "torchaudioVersion": "",
    "cudaRuntime": "",
    "cudaAvailable": False,
    "deviceCount": 0,
    "caps": [],
    "gpuNames": [],
}
for name in ("torch", "torchvision", "torchaudio"):
    try:
        result[name + "Version"] = metadata.version(name)
    except metadata.PackageNotFoundError:
        pass
try:
    import torch
    result["importedTorchVersion"] = str(torch.__version__)
    result["cudaRuntime"] = torch.version.cuda or ""
    result["cudaAvailable"] = bool(torch.cuda.is_available())
    result["deviceCount"] = int(torch.cuda.device_count()) if result["cudaAvailable"] else 0
    if result["cudaAvailable"]:
        result["caps"] = ["%d.%d" % torch.cuda.get_device_capability(i) for i in range(result["deviceCount"])]
        result["gpuNames"] = [torch.cuda.get_device_name(i) for i in range(result["deviceCount"])]
except Exception as exc:
    result["torchError"] = repr(exc)
print("CJ_PACKAGES_PROBE:" + json.dumps(result, ensure_ascii=True))
)PY");
}

QJsonObject probePython(const QString& python, const QString& working, const QJsonObject& environment,
    const Context& context, int timeoutMs)
{
    const ProcessOutcome outcome = runProcess(python,
        {QStringLiteral("-I"), QStringLiteral("-c"), probeScript()},
        working, environment, context, timeoutMs, QStringLiteral("probe"));
    if (!outcome.ok)
        return outcomeObject(outcome, QStringLiteral("probe"));
    const QString marker = QStringLiteral("CJ_PACKAGES_PROBE:");
    const qsizetype position = outcome.standardOutput.lastIndexOf(marker);
    if (position < 0)
        return errorObject(QStringLiteral("probe_failed"), QStringLiteral("probe did not return a result"));
    const QByteArray payload = outcome.standardOutput.mid(position + marker.size())
        .section(QLatin1Char('\n'), 0, 0).trimmed().toUtf8();
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return errorObject(QStringLiteral("probe_failed"), QStringLiteral("probe returned invalid JSON"));
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("python"), document.object()}};
}

QJsonObject probeSystemTools(const QJsonObject& request, const QString& working,
    const QJsonObject& environment, const Context& context, QJsonObject result)
{
    QJsonArray warnings;
    const auto read = [&](const QString& executable, const QStringList& arguments, const QString& stage) {
        return runProcess(executable, arguments, working, environment, context, 15'000, stage);
    };
    const auto addVersion = [&](const ProcessOutcome& probe, const QRegularExpression& pattern,
                                const QString& field, const QString& tool) {
        const auto match = pattern.match(probe.standardOutput + QLatin1Char('\n') + probe.standardError);
        if (probe.ok && match.hasMatch())
            result.insert(field, match.captured(1));
        else if (!probe.cancelled)
            warnings.append(tool + QStringLiteral(": ") + (probe.ok
                ? QStringLiteral("could not read version") : probe.message));
    };
    const QString requestedGit = request.value(QStringLiteral("gitPath")).toString().trimmed();
    const QString git = QDir::isAbsolutePath(requestedGit) ? requestedGit
        : QStandardPaths::findExecutable(requestedGit.isEmpty() ? QStringLiteral("git") : requestedGit);
    if (git.isEmpty()) {
        warnings.append(QStringLiteral("Git: executable unavailable"));
    } else {
        addVersion(read(git, {QStringLiteral("--version")}, QStringLiteral("Git probe")),
            QRegularExpression(QStringLiteral(R"(\bgit version (\d+\.\d+\S*))")),
            QStringLiteral("gitVersion"), QStringLiteral("Git"));
        if (result.contains(QStringLiteral("gitVersion")))
            result.insert(QStringLiteral("gitPath"), git);
    }

    const QString nvcc = QStandardPaths::findExecutable(QStringLiteral("nvcc"));
    if (nvcc.isEmpty()) {
        warnings.append(QStringLiteral("CUDA Toolkit: nvcc unavailable"));
    } else {
        addVersion(read(nvcc, {QStringLiteral("--version")}, QStringLiteral("CUDA Toolkit probe")),
            QRegularExpression(QStringLiteral(R"(\brelease\s+(\d+\.\d+))")),
            QStringLiteral("toolkitVersion"), QStringLiteral("CUDA Toolkit"));
    }

    QString smi = QStandardPaths::findExecutable(QStringLiteral("nvidia-smi"));
#ifdef Q_OS_WIN
    if (smi.isEmpty()) {
        const QStringList paths{
            QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32")),
            QDir(qEnvironmentVariable("ProgramFiles")).filePath(QStringLiteral("NVIDIA Corporation/NVSMI")),
        };
        smi = QStandardPaths::findExecutable(QStringLiteral("nvidia-smi.exe"), paths);
    }
#endif
    if (smi.isEmpty()) {
        warnings.append(QStringLiteral("NVIDIA driver: nvidia-smi unavailable"));
    } else {
        const auto probe = read(smi, {}, QStringLiteral("NVIDIA driver probe"));
        addVersion(probe, QRegularExpression(QStringLiteral(R"((?:Driver|KMD) Version:\s*([\d.]+))")),
            QStringLiteral("driverVersion"), QStringLiteral("NVIDIA driver"));
        addVersion(probe, QRegularExpression(QStringLiteral(R"(CUDA(?: UMD)? Version:\s*(\d+\.\d+))")),
            QStringLiteral("driverCuda"), QStringLiteral("NVIDIA driver CUDA"));
    }
    if (isCancelled(context))
        return errorObject(QStringLiteral("cancelled"), QStringLiteral("component probe cancelled"));
    result.insert(QStringLiteral("warnings"), warnings);
    return result;
}

QJsonObject operationProbe(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString python = resolvePath(request.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    QJsonObject result = probePython(python, working, environment, context,
        request.value(QStringLiteral("timeoutMs")).toInt(120'000));
    if (result.value(QStringLiteral("ok")).toBool()) {
        const QJsonObject pythonInfo = result.value(QStringLiteral("python")).toObject();
        result.insert(QStringLiteral("venv"), pythonInfo.value(QStringLiteral("venv")).toBool());
        result.insert(QStringLiteral("version"), pythonInfo.value(QStringLiteral("version")).toString());
        result.insert(QStringLiteral("torchVersion"), pythonInfo.value(QStringLiteral("torchVersion")).toString());
        result.insert(QStringLiteral("cudaRuntime"), pythonInfo.value(QStringLiteral("cudaRuntime")).toString());
        if (request.value(QStringLiteral("probeSystemTools")).toBool())
            result = probeSystemTools(request, working, environment, context, std::move(result));
    }
    return result;
}

QJsonObject operationToolVersion(const QJsonObject& request, const Context& context)
{
    const QString executable = request.value(QStringLiteral("executable")).toString().trimmed();
    if (executable.isEmpty() || executable.contains(QChar::Null))
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("executable must be a non-empty string"));
    bool argsOk = false;
    QStringList arguments = argumentsFromRequest(request, QStringLiteral("arguments"), &argsOk);
    if (!argsOk)
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("arguments must be an array of strings"));
    if (arguments.isEmpty())
        arguments.append(QStringLiteral("--version"));
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    const ProcessOutcome outcome = runProcess(executable, arguments, working, environment, context,
        request.value(QStringLiteral("timeoutMs")).toInt(60'000), QStringLiteral("tool version"));
    if (!outcome.ok)
        return outcomeObject(outcome, QStringLiteral("tool version"));
    QString version = outcome.standardOutput.trimmed();
    if (version.isEmpty())
        version = outcome.standardError.trimmed();
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("version"), version},
        {QStringLiteral("standardOutput"), outcome.standardOutput},
        {QStringLiteral("standardError"), outcome.standardError},
    };
}

void appendRequirements(QByteArray* input, const QString& path, QSet<QString>* visited)
{
    const QString absolute = QDir::toNativeSeparators(
        QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    const QString key = absolute.toLower();
    if (visited->contains(key))
        return;
    visited->insert(key);
    QFile file(absolute);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QByteArray bytes = file.readAll();
    file.close();
    input->append("\nFILE\n");
    input->append(absolute.toUtf8());
    input->append('\n');
    input->append(bytes);
    const QStringList lines = QString::fromUtf8(bytes).split(QLatin1Char('\n'));
    for (QString line : lines) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        QString include;
        if (line.startsWith(QStringLiteral("-r "), Qt::CaseInsensitive))
            include = line.mid(3).trimmed();
        else if (line.startsWith(QStringLiteral("--requirement "), Qt::CaseInsensitive))
            include = line.mid(14).trimmed();
        if (include.isEmpty())
            continue;
        include = include.section(QLatin1Char('#'), 0, 0).trimmed();
        while (!include.isEmpty()
            && (include.startsWith(QLatin1Char('"')) || include.startsWith(QLatin1Char('\''))))
            include.remove(0, 1);
        while (!include.isEmpty()
            && (include.endsWith(QLatin1Char('"')) || include.endsWith(QLatin1Char('\''))))
            include.chop(1);
        if (include.isEmpty())
            continue;
        const QString included = QDir::cleanPath(
            QDir(QFileInfo(absolute).absolutePath()).filePath(include));
        if (QFileInfo(included).isFile())
            appendRequirements(input, included, visited);
    }
}

QString dependencyStamp(const QString& pythonPath, const QString& comfyPath)
{
    const QString requirements = QDir(comfyPath).filePath(QStringLiteral("requirements.txt"));
    if (!QFileInfo(requirements).isFile())
        return {};
    QByteArray input = "v1\n";
    input.append(QDir::toNativeSeparators(
        QDir::cleanPath(QFileInfo(pythonPath).absoluteFilePath())).toUtf8());
    input.append('\n');
    input.append(QDir::toNativeSeparators(
        QDir::cleanPath(QFileInfo(comfyPath).absoluteFilePath())).toUtf8());
    input.append('\n');
    QSet<QString> visited;
    appendRequirements(&input, requirements, &visited);
    return QCryptographicHash::hash(input, QCryptographicHash::Sha256).toHex();
}

QString dependencyAuditScript()
{
    return QStringLiteral(R"PY(
import importlib.metadata as metadata, json, pathlib, sys
from pip._vendor.packaging.requirements import Requirement
root = pathlib.Path(sys.argv[1]).resolve()
missing, visited = [], set()
def inspect(path):
    path = path.resolve()
    if path in visited: return
    if not path.is_relative_to(root.parent): raise ValueError('Requirements include escapes ComfyUI directory')
    visited.add(path)
    text = path.read_text(encoding='utf-8-sig').replace('\\\n', '')
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith('#'): continue
        if line.startswith(('-r ', '--requirement ')):
            inspect(path.parent / line.split(maxsplit=1)[1]); continue
        if line.startswith('-'): continue
        line = line.split(' #', 1)[0].strip()
        try: requirement = Requirement(line)
        except Exception: continue
        if requirement.marker and not requirement.marker.evaluate(): continue
        try: version = metadata.version(requirement.name)
        except metadata.PackageNotFoundError:
            missing.append(str(requirement)); continue
        if requirement.specifier and not requirement.specifier.contains(version, prereleases=True): missing.append(str(requirement))
inspect(root)
print(json.dumps(missing))
)PY");
}

QJsonObject operationDependencyStamp(const QJsonObject& request, const Context&)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString python = resolvePath(request.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString comfy = resolvePath(request.value(QStringLiteral("comfyPath")), working, &error);
    if (!error.isEmpty() || !QFileInfo(comfy).isDir())
        return errorObject(QStringLiteral("invalid_arguments"),
            QStringLiteral("comfyPath must be an existing directory"));
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("stamp"), dependencyStamp(python, comfy)},
    };
}

QJsonObject operationDependencyAudit(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString python = resolvePath(request.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString comfy = resolvePath(request.value(QStringLiteral("comfyPath")), working, &error);
    if (!error.isEmpty() || !QFileInfo(comfy).isDir())
        return errorObject(QStringLiteral("invalid_arguments"),
            QStringLiteral("comfyPath must be an existing directory"));
    const QString requirements = QDir(comfy).filePath(QStringLiteral("requirements.txt"));
    if (!QFileInfo(requirements).isFile())
        return errorObject(QStringLiteral("requirements_missing"),
            QStringLiteral("requirements.txt does not exist in the environment"));
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    const ProcessOutcome outcome = runProcess(python,
        {QStringLiteral("-I"), QStringLiteral("-B"), QStringLiteral("-c"),
            dependencyAuditScript(), requirements},
        comfy, environment, context, request.value(QStringLiteral("timeoutMs")).toInt(120'000),
        QStringLiteral("dependency audit"));
    if (!outcome.ok)
        return outcomeObject(outcome, QStringLiteral("dependency audit"));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(outcome.standardOutput.trimmed().toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isArray())
        return errorObject(QStringLiteral("invalid_output"),
            QStringLiteral("dependency audit did not return a JSON array"));
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("missing"), document.array()},
        {QStringLiteral("stamp"), dependencyStamp(python, comfy)},
    };
}

QString componentHealthScript()
{
    return QStringLiteral(R"PY(
import importlib.metadata as m, sys
names = set()
for name in ('torch', 'torchvision', 'torchaudio'):
    try:
        m.version(name)
        names.add(name)
    except m.PackageNotFoundError:
        pass
if names:
    assert len(names) == 3, 'Incomplete PyTorch combination'
    import torch, torchvision, torchaudio
    assert torch.zeros(1).sum().item() == 0
    if torch.version.cuda is not None and sys.argv[1] not in ('cpu', 'directml'):
        assert torch.cuda.is_available(), 'CUDA runtime cannot use the current GPU'
        for device in range(torch.cuda.device_count()):
            with torch.cuda.device(device):
                x = torch.ones((16, 16), device='cuda')
                assert (x @ x).sum().item() == 4096
                torch.cuda.synchronize(device)
print('component-health-ok')
)PY");
}

QJsonObject operationComponentHealth(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString python = resolvePath(request.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString comfy = resolvePath(request.value(QStringLiteral("comfyPath")), working, &error);
    if (!error.isEmpty() || !QFileInfo(comfy).isDir())
        return errorObject(QStringLiteral("invalid_arguments"),
            QStringLiteral("comfyPath must be an existing directory"));
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    const int timeoutMs = request.value(QStringLiteral("timeoutMs")).toInt(120'000);
    QJsonArray checks;

    const ProcessOutcome pip = runProcess(python,
        {QStringLiteral("-I"), QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("check"),
            QStringLiteral("--disable-pip-version-check")},
        comfy, environment, context, timeoutMs, QStringLiteral("component health: pip check"));
    if (!pip.ok)
        return outcomeObject(pip, QStringLiteral("component health: pip check"));
    checks.append(QStringLiteral("pip check"));

    const QString device = request.value(QStringLiteral("device")).toString(
        QStringLiteral("auto"));
    const ProcessOutcome torch = runProcess(python,
        {QStringLiteral("-I"), QStringLiteral("-c"), componentHealthScript(), device},
        comfy, environment, context, timeoutMs, QStringLiteral("component health: torch"));
    if (!torch.ok)
        return outcomeObject(torch, QStringLiteral("component health: torch"));
    checks.append(QStringLiteral("torch"));

    const QString git = request.value(QStringLiteral("gitPath")).toString().trimmed();
    if (!git.isEmpty()) {
        const ProcessOutcome version = runProcess(git, {QStringLiteral("--version")},
            comfy, environment, context, timeoutMs, QStringLiteral("component health: git"));
        if (!version.ok)
            return outcomeObject(version, QStringLiteral("component health: git"));
        checks.append(QStringLiteral("git"));
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("checks"), checks},
    };
}

QString componentCacheIdentity(const QJsonObject& request)
{
    const auto fullPath = [](const QJsonValue& value) {
        if (!value.isString() || value.toString().trimmed().isEmpty())
            return QString();
        return QDir::toNativeSeparators(QDir::cleanPath(
            QFileInfo(value.toString()).absoluteFilePath())).toUpper();
    };
    const QJsonObject profile = request.value(QStringLiteral("profile")).toObject();
    const QJsonObject network = request.value(QStringLiteral("network")).toObject();
    QStringList fields{
        QStringLiteral("components-v1"),
        profile.value(QStringLiteral("id")).toString(),
        fullPath(profile.value(QStringLiteral("rootPath"))),
        fullPath(profile.value(QStringLiteral("comfyPath"))),
        fullPath(profile.value(QStringLiteral("pythonPath"))),
        fullPath(profile.value(QStringLiteral("gitPath"))),
        QSysInfo::prettyProductName(),
        QSysInfo::currentCpuArchitecture(),
        network.value(QStringLiteral("pipIndexUrl")).toString(),
        network.value(QStringLiteral("proxyAddress")).toString(),
        QStringLiteral("nuget.org/python|git-for-windows/git|pytorch.org/previous-versions"),
    };
    return QString::fromLatin1(QCryptographicHash::hash(
        fields.join(QLatin1Char('\n')).toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString componentCacheFile(const QString& directory, const QString& component, const QString& key)
{
    const QByteArray digest = QCryptographicHash::hash(
        (component + QLatin1Char('|') + key).toUtf8(), QCryptographicHash::Sha256).toHex();
    return QDir(directory).filePath(QString::fromLatin1(digest) + QStringLiteral(".json"));
}

QJsonObject operationComponentCacheIdentity(const QJsonObject& request, const Context&)
{
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("identity"), componentCacheIdentity(request)},
    };
}

QJsonObject operationComponentCacheSave(const QJsonObject& request, const Context&)
{
    const QString directory = request.value(QStringLiteral("directory")).toString().trimmed();
    const QString component = request.value(QStringLiteral("component")).toString().trimmed();
    const QString key = request.value(QStringLiteral("key")).toString().trimmed();
    if (directory.isEmpty() || !QDir::isAbsolutePath(directory) || component.isEmpty() || key.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"),
            QStringLiteral("directory, component and key are required"));
    if (!request.value(QStringLiteral("page")).isObject())
        return errorObject(QStringLiteral("invalid_arguments"),
            QStringLiteral("page must be an object"));
    const QJsonObject page = request.value(QStringLiteral("page")).toObject();
    if (page.value(QStringLiteral("key")).toString() != key
        || page.value(QStringLiteral("component")).toString() != component)
        return errorObject(QStringLiteral("invalid_arguments"),
            QStringLiteral("page key/component do not match the cache request"));
    if (!QDir().mkpath(directory))
        return errorObject(QStringLiteral("io"),
            QStringLiteral("cannot create component cache directory"));
    const QString path = componentCacheFile(directory, component, key);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return errorObject(QStringLiteral("io"),
            QStringLiteral("cannot open the component cache file"));
    const QJsonObject entry{
        {QStringLiteral("schema"), 1},
        {QStringLiteral("key"), key},
        {QStringLiteral("page"), page},
    };
    file.write(QJsonDocument(entry).toJson(QJsonDocument::Compact));
    if (!file.commit())
        return errorObject(QStringLiteral("io"),
            QStringLiteral("cannot commit the component cache file"));
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("path"), path}};
}

QJsonObject operationComponentCacheLoad(const QJsonObject& request, const Context&)
{
    const QString directory = request.value(QStringLiteral("directory")).toString().trimmed();
    const QString component = request.value(QStringLiteral("component")).toString().trimmed();
    const QString key = request.value(QStringLiteral("key")).toString().trimmed();
    if (directory.isEmpty() || !QDir::isAbsolutePath(directory) || component.isEmpty() || key.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"),
            QStringLiteral("directory, component and key are required"));
    QFile file(componentCacheFile(directory, component, key));
    if (!file.open(QIODevice::ReadOnly))
        return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("page"), QJsonValue::Null}};
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("page"), QJsonValue::Null}};
    const QJsonObject entry = document.object();
    const QJsonObject page = entry.value(QStringLiteral("page")).toObject();
    if (entry.value(QStringLiteral("schema")).toInt() != 1
        || entry.value(QStringLiteral("key")).toString() != key
        || page.value(QStringLiteral("key")).toString() != key
        || page.value(QStringLiteral("component")).toString() != component
        || !page.value(QStringLiteral("options")).isArray())
        return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("page"), QJsonValue::Null}};
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("page"), page},
    };
}

QString attentionDetectScript()
{
    return QStringLiteral(R"PY(
import json, os, sys
overlay, expected_torch, expected_caps = sys.argv[1:4]
if overlay:
    sys.path.insert(0, overlay)
result = {"available": False, "version": "", "tritonVersion": "", "torchVersion": "",
          "cudaRuntime": "", "cudaAvailable": False, "deviceCount": 0, "caps": [],
          "sagePath": "", "tritonPath": "", "gpuTested": False, "testedDevices": 0,
          "maxError": 0.0, "error": ""}
try:
    import importlib.metadata as md
    import torch
    result["torchVersion"] = str(torch.__version__)
    result["cudaRuntime"] = torch.version.cuda or ""
    result["cudaAvailable"] = bool(torch.cuda.is_available())
    result["deviceCount"] = int(torch.cuda.device_count()) if result["cudaAvailable"] else 0
    if result["cudaAvailable"]:
        result["caps"] = ["%d.%d" % torch.cuda.get_device_capability(i) for i in range(result["deviceCount"])]
    try:
        result["version"] = md.version("sageattention")
    except md.PackageNotFoundError:
        pass
    for name in ("triton-windows", "triton"):
        try:
            result["tritonVersion"] = md.version(name)
            break
        except md.PackageNotFoundError:
            pass
    import sageattention, triton
    result["sagePath"] = os.path.realpath(sageattention.__file__)
    result["tritonPath"] = os.path.realpath(triton.__file__)
    if overlay:
        base = os.path.realpath(overlay)
        for path in (result["sagePath"], result["tritonPath"]):
            assert os.path.commonpath((base, path)) == base, "Sage/Triton did not load from the overlay"
    if expected_torch:
        assert result["torchVersion"] == expected_torch == md.version("torch"), "PyTorch identity changed"
        assert result["version"] and result["tritonVersion"], "component metadata missing"
        assert result["deviceCount"] > 0 and result["caps"] == json.loads(expected_caps), "CUDA devices changed"
        from sageattention import sageattn
        from torch.nn.attention import SDPBackend, sdpa_kernel
        with torch.inference_mode():
            for device in range(result["deviceCount"]):
                with torch.cuda.device(device):
                    generator = torch.Generator(device="cuda").manual_seed(321 + device)
                    q, k, v = [torch.randn((1, 2, 128, 64), dtype=torch.float16, device="cuda",
                                           generator=generator) for _ in range(3)]
                    output = sageattn(q, k, v, tensor_layout="HND", is_causal=False)
                    torch.cuda.synchronize(device)
                    assert output.shape == q.shape and torch.isfinite(output).all().item(), "invalid kernel output"
                    with sdpa_kernel(backends=[SDPBackend.MATH]):
                        reference = torch.nn.functional.scaled_dot_product_attention(q.float(), k.float(), v.float())
                    delta = output.float() - reference
                    maximum = delta.abs().max().item()
                    relative = (delta.square().mean().sqrt() / reference.square().mean().sqrt().clamp_min(1e-6)).item()
                    assert maximum <= 0.15 and relative <= 0.05, "Sage SDPA accuracy check failed"
                    result["maxError"] = max(result["maxError"], maximum)
                    result["testedDevices"] += 1
        result["gpuTested"] = True
    result["available"] = True
except Exception as exc:
    result["error"] = repr(exc)
print("CJ_ATTENTION_PROBE:" + json.dumps(result, ensure_ascii=True))
)PY");
}

QJsonObject operationAttentionDetect(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QString python = resolvePath(request.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    QString overlay;
    const QJsonValue overlayValue = request.value(QStringLiteral("overlayPath"));
    if (!overlayValue.isUndefined() && !overlayValue.isNull()) {
        overlay = resolvePath(overlayValue, working, &error);
        if (!error.isEmpty())
            return errorObject(QStringLiteral("invalid_arguments"), error);
        if (!QFileInfo(overlay).isDir())
            return errorObject(QStringLiteral("invalid_arguments"),
                QStringLiteral("overlayPath must be an existing directory"));
    }
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    const ProcessOutcome outcome = runProcess(python,
        {QStringLiteral("-I"), QStringLiteral("-B"), QStringLiteral("-c"), attentionDetectScript(), overlay,
            request.value(QStringLiteral("expectedTorch")).toString(),
            QString::fromUtf8(QJsonDocument(request.value(QStringLiteral("expectedCaps")).toArray()).toJson(QJsonDocument::Compact))},
        working.isEmpty() ? QFileInfo(python).absolutePath() : working,
        environment, context, request.value(QStringLiteral("timeoutMs")).toInt(120'000),
        QStringLiteral("attention detect"));
    if (!outcome.ok)
        return outcomeObject(outcome, QStringLiteral("attention detect"));
    const QString marker = QStringLiteral("CJ_ATTENTION_PROBE:");
    const qsizetype position = outcome.standardOutput.lastIndexOf(marker);
    if (position < 0)
        return errorObject(QStringLiteral("probe_failed"),
            QStringLiteral("attention probe did not return a result"));
    const QByteArray payload = outcome.standardOutput.mid(position + marker.size())
        .section(QLatin1Char('\n'), 0, 0).trimmed().toUtf8();
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return errorObject(QStringLiteral("probe_failed"),
            QStringLiteral("attention probe returned invalid JSON"));
    QJsonObject result = document.object();
    result.insert(QStringLiteral("ok"), true);
    result.insert(QStringLiteral("overlayPath"), overlay);
    return result;
}

QJsonObject operationRoutes(const QJsonObject& request, const QString&)
{
    QString error;
    const RouteSelection route = selectRoute(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_network"), error);
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("indexUrls"), toJsonArray(route.indexUrls)},
        {QStringLiteral("extraIndexUrls"), toJsonArray(route.extraIndexUrls)},
        {QStringLiteral("choice"), route.choice},
        {QStringLiteral("noIndex"), route.noIndex},
    };
}

struct OwnershipRecord {
    QString token;
    QString target;
    QStringList createdPaths;
    QStringList directories;
    QHash<QString, QByteArray> files;
    bool finalized = false;
};

QMutex ownershipMutex;
QHash<QString, OwnershipRecord> ownershipRegistry;
QMutex candidateMutex;
QHash<QString, QJsonObject> preparedCandidates;
constexpr auto kOwnershipMarker = ".cj-packages-ownership";

QByteArray fileDigest(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    std::array<char, 256 * 1024> buffer;
    for (;;) {
        const qint64 count = file.read(buffer.data(), static_cast<qint64>(buffer.size()));
        if (count < 0) return {};
        if (count == 0) break;
        hash.addData(QByteArrayView(buffer.data(), static_cast<qsizetype>(count)));
    }
    return hash.result().toHex();
}

bool beginOwnership(const QString& token, const QString& target)
{
    if (token.trimmed().isEmpty() || target.trimmed().isEmpty())
        return false;
    QMutexLocker locker(&ownershipMutex);
    if (ownershipRegistry.contains(token))
        return false;
    ownershipRegistry.insert(token, OwnershipRecord{token, target, {}, {}, {}});
    return true;
}

void addOwnedPath(const QString& token, const QString& path)
{
    QMutexLocker locker(&ownershipMutex);
    auto found = ownershipRegistry.find(token);
    if (found != ownershipRegistry.end() && !found->createdPaths.contains(path))
        found->createdPaths.append(path);
}

void writeOwnershipMarker(const QString& path, const QString& token)
{
    QDir().mkpath(path);
    QFile file(QDir(path).filePath(QString::fromLatin1(kOwnershipMarker)));
    if (file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        file.write(QJsonDocument(QJsonObject{
            {QStringLiteral("version"), 1},
            {QStringLiteral("token"), token},
        }).toJson(QJsonDocument::Compact));
        file.close();
    }
}

bool markerMatches(const QString& path, const QString& token)
{
    QFile file(QDir(path).filePath(QString::fromLatin1(kOwnershipMarker)));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    return document.isObject()
        && document.object().value(QStringLiteral("version")).toInt() == 1
        && document.object().value(QStringLiteral("token")).toString() == token;
}

bool isUnredirected(const QFileInfo& info)
{
#ifdef Q_OS_WIN
    constexpr auto pathCase = Qt::CaseInsensitive;
#else
    constexpr auto pathCase = Qt::CaseSensitive;
#endif
    return !info.isSymLink() && !info.isJunction()
        && info.canonicalFilePath().compare(QDir::cleanPath(info.absoluteFilePath()), pathCase) == 0;
}

void collectOwnedEntries(const QString& root, OwnershipRecord& record)
{
    QDir directory(root);
    const QFileInfoList entries = directory.entryInfoList(
        QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks,
        QDir::Name);
    for (const QFileInfo& entry : entries) {
        if (!isUnredirected(entry))
            continue;
        if (entry.isDir()) {
            collectOwnedEntries(entry.absoluteFilePath(), record);
            record.directories.append(entry.absoluteFilePath());
        } else {
            const QByteArray digest = fileDigest(entry.absoluteFilePath());
            if (!digest.isEmpty())
                record.files.insert(entry.absoluteFilePath(), digest);
        }
    }
}

void finalizeOwnership(const QString& token)
{
    OwnershipRecord record;
    {
        QMutexLocker locker(&ownershipMutex);
        const auto found = ownershipRegistry.constFind(token);
        if (found == ownershipRegistry.constEnd()) return;
        record = *found;
    }
    for (const QString& path : record.createdPaths) {
        if (const QFileInfo info(path); info.isDir() && isUnredirected(info))
            collectOwnedEntries(path, record);
    }
    record.finalized = true;
    QMutexLocker locker(&ownershipMutex);
    ownershipRegistry.insert(token, std::move(record));
}

QJsonObject ownershipObject(const QString& token)
{
    QMutexLocker locker(&ownershipMutex);
    const auto found = ownershipRegistry.constFind(token);
    if (found == ownershipRegistry.constEnd())
        return {};
    return QJsonObject{
        {QStringLiteral("token"), found->token},
        {QStringLiteral("owned"), true},
        {QStringLiteral("target"), found->target},
        {QStringLiteral("createdPaths"), toJsonArray(found->createdPaths)},
    };
}

bool saveRequirements(const QString& path, const QStringList& requirements);
QJsonObject isolatedRequest(QJsonObject request);

QJsonObject torchPins(const QJsonValue& packages)
{
    static const QRegularExpression pin(
        QStringLiteral(R"(^(torch|torchvision|torchaudio)==([0-9][0-9A-Za-z.+_-]*)$)"));
    bool valid = false;
    const auto pins = stringList(packages, &valid);
    if (!valid || pins.size() != 3)
        return {};
    QJsonObject versions;
    for (const auto& package : pins) {
        const auto match = pin.match(package);
        if (!match.hasMatch() || versions.contains(match.captured(1)))
            return {};
        versions.insert(match.captured(1), match.captured(2));
    }
    return versions;
}

QJsonObject verifyTorch(const QString& python, const QString& working, const QJsonObject& environment,
    const QJsonObject& versions, const QJsonObject& selection, const Context& context)
{
    const QString script = QStringLiteral(R"PY(
import importlib.metadata as metadata, json, sys, torch, torchaudio, torchvision
expected = json.loads(sys.argv[1])
for name, version in expected.items():
    actual = metadata.version(name)
    assert (actual if '+' in version else actual.split('+', 1)[0]) == version, name + ' version mismatch'
assert str(torch.__version__) == metadata.version('torch'), 'PyTorch runtime version mismatch'
cuda = sys.argv[2]
assert not cuda or (torch.version.cuda or 'cpu') == cuda, 'CUDA runtime version mismatch'
if sys.argv[3] == '1':
    assert torch.cuda.is_available() and torch.cuda.device_count() > 0, 'CUDA device is unavailable'
    for index in range(torch.cuda.device_count()):
        with torch.cuda.device(index):
            x = torch.ones((16, 16), device='cuda')
            assert (x @ x).sum().item() == 4096, 'CUDA tensor health check failed'
            torch.cuda.synchronize(index)
)PY");
    const auto checked = runProcess(python,
        {QStringLiteral("-I"), QStringLiteral("-B"), QStringLiteral("-c"), script,
            QString::fromUtf8(QJsonDocument(versions).toJson(QJsonDocument::Compact)),
            selection.value(QStringLiteral("expectedCuda")).toString(),
            selection.value(QStringLiteral("requireCuda")).toBool() ? QStringLiteral("1") : QStringLiteral("0")},
        working, environment, context, 120'000, QStringLiteral("PyTorch verify"));
    return outcomeObject(checked, QStringLiteral("PyTorch verify"));
}

QJsonObject operationEnvironmentCreate(const QJsonObject& input, const Context& context)
{
    auto request = isolatedRequest(input);
    QString error;
    const QString target = resolvePath(request.value(QStringLiteral("target")), QString(), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    if (!QFileInfo(target).isDir() || !isUnredirected(QFileInfo(target)))
        return errorObject(QStringLiteral("target_missing"),
            QStringLiteral("environment target must already contain the repository: ") + target);
    QString working = workingDirectory(request, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    if (working.isEmpty())
        working = target;
    const QString targetPrefix = target.endsWith(QLatin1Char('/')) ? target : target + QLatin1Char('/');
    QString comfy = target;
    if (request.contains(QStringLiteral("comfyPath"))) {
        comfy = resolvePath(request.value(QStringLiteral("comfyPath")), target, &error);
        if (!error.isEmpty() || !QFileInfo(comfy).isDir()
            || (comfy != target && !comfy.startsWith(targetPrefix, Qt::CaseInsensitive))
            || !isUnredirected(QFileInfo(comfy)))
            return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("comfyPath must stay inside the environment target"));
    }
    const auto torch = request.value(QStringLiteral("torch")).toObject();
    bool validPins = false;
    const auto pins = stringList(torch.value(QStringLiteral("packages")), &validPins);
    const auto versions = torchPins(torch.value(QStringLiteral("packages")));
    if (request.contains(QStringLiteral("torch"))) {
        if (!validPins || versions.isEmpty()
            || !validateIndexUrl(torch.value(QStringLiteral("indexUrl")).toString(), false, &error))
            return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("three PyTorch pins and an HTTPS index are required"));
    }

    const QString seedPython = resolvePath(request.value(QStringLiteral("seedPython")), working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const QJsonValue venvValue = request.value(QStringLiteral("venvPath"));
    const QString venvPath = resolvePath(
        venvValue.isUndefined() || venvValue.isNull()
            ? QJsonValue(QDir(target).filePath(QStringLiteral(".venv"))) : venvValue,
        working, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    if (venvPath == target || !venvPath.startsWith(targetPrefix, Qt::CaseInsensitive))
        return errorObject(QStringLiteral("invalid_arguments"),
            QStringLiteral("venvPath must stay inside the environment target"));
    QFileInfo ancestor(venvPath);
    while (!ancestor.exists() && !ancestor.isSymLink() && !ancestor.isJunction()
        && ancestor.absoluteFilePath() != ancestor.absolutePath())
        ancestor = QFileInfo(ancestor.absolutePath());
    if (!ancestor.isDir() || !isUnredirected(ancestor))
        return errorObject(QStringLiteral("venv_path_not_owned"), QStringLiteral("venv path is redirected"));
    auto overrides = request.value(QStringLiteral("environment")).toObject();
    const QString git = request.value(QStringLiteral("gitPath")).toString();
    if (QDir::isAbsolutePath(git) && QFileInfo(git).isFile()) {
        overrides.insert(QStringLiteral("PATH"), QDir::toNativeSeparators(QFileInfo(git).absolutePath())
            + QDir::listSeparator() + qEnvironmentVariable("PATH"));
        request.insert(QStringLiteral("environment"), overrides);
    }
    const QJsonObject environment = buildEnvironment(
        request.value(QStringLiteral("network")).toObject(),
        request.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);

    const bool venvExists = QFileInfo(venvPythonPath(venvPath)).isFile();
    if (venvExists)
        return errorObject(QStringLiteral("venv_path_not_owned"),
            QStringLiteral("environment create refuses an existing interpreter directory"));
    if (QFileInfo(venvPath).exists() && !QDir(venvPath).isEmpty())
        return errorObject(QStringLiteral("venv_path_not_owned"),
            QStringLiteral("environment create requires an empty venv directory"));

    const QString ownershipToken = request.value(QStringLiteral("ownershipToken")).toString().trimmed().isEmpty()
        ? QUuid::createUuid().toString(QUuid::WithoutBraces)
        : request.value(QStringLiteral("ownershipToken")).toString().trimmed();
    if (!beginOwnership(ownershipToken, target))
        return errorObject(QStringLiteral("ownership_conflict"),
            QStringLiteral("ownership token is already in use"));
    addOwnedPath(ownershipToken, venvPath);
    writeOwnershipMarker(venvPath, ownershipToken);
    if (!markerMatches(venvPath, ownershipToken))
        return errorObject(QStringLiteral("io"),
            QStringLiteral("failed to write the ownership marker"));
    const auto withOwnership = [&](QJsonObject result) {
        reportProgress(context, QStringLiteral("ownership"),
            QStringLiteral("Recording files eligible for rollback"));
        finalizeOwnership(ownershipToken);
        const QJsonObject ownership = ownershipObject(ownershipToken);
        result.insert(QStringLiteral("ownership"), ownership);
        result.insert(QStringLiteral("createdPaths"),
            ownership.value(QStringLiteral("createdPaths")));
        return result;
    };
    QJsonObject venvRequest{
        {QStringLiteral("pythonPath"), seedPython},
        {QStringLiteral("venvPath"), venvPath},
        {QStringLiteral("workingDirectory"), working},
        {QStringLiteral("network"), request.value(QStringLiteral("network"))},
        {QStringLiteral("environment"), request.value(QStringLiteral("environment"))},
        {QStringLiteral("timeoutMs"), request.value(QStringLiteral("timeoutMs"))},
    };
    QJsonObject venv = operationVenv(venvRequest, context);
    if (!venv.value(QStringLiteral("ok")).toBool())
        return withOwnership(venv);

    const QString requirementsValue = request.value(QStringLiteral("requirementsPath")).toString().trimmed();
    const QString requirements = requirementsValue.isEmpty()
        ? QDir(comfy).filePath(QStringLiteral("requirements.txt"))
        : resolvePath(QJsonValue(requirementsValue), working, &error);
    if (!error.isEmpty())
        return withOwnership(errorObject(QStringLiteral("invalid_arguments"), error));
    const bool installRequirements = request.value(QStringLiteral("installRequirements")).toBool(true);
    const bool requirementsExist = QFileInfo(requirements).isFile();
    if (installRequirements && !requirementsExist) {
        QJsonObject failure = errorObject(QStringLiteral("requirements_missing"),
            QStringLiteral("requirements file does not exist: ") + requirements);
        return withOwnership(failure);
    }
    const QString python = venv.value(QStringLiteral("pythonPath")).toString();
    if (!versions.isEmpty()) {
        auto torchRequest = request;
        torchRequest.insert(QStringLiteral("pythonPath"), python);
        torchRequest.insert(QStringLiteral("workingDirectory"), working);
        torchRequest.insert(QStringLiteral("packages"), torch.value(QStringLiteral("packages")));
        torchRequest.insert(QStringLiteral("indexUrl"), torch.value(QStringLiteral("indexUrl")));
        const auto installed = operationInstall(torchRequest, context);
        if (!installed.value(QStringLiteral("ok")).toBool())
            return withOwnership(installed);
    }
    if (installRequirements) {
        QJsonObject requirementsRequest{
            {QStringLiteral("pythonPath"), venv.value(QStringLiteral("pythonPath")).toString()},
            {QStringLiteral("workingDirectory"), working},
            {QStringLiteral("requirementsPath"), requirements},
            {QStringLiteral("network"), request.value(QStringLiteral("network"))},
            {QStringLiteral("environment"), request.value(QStringLiteral("environment"))},
            {QStringLiteral("noIndex"), request.value(QStringLiteral("noIndex"))},
            {QStringLiteral("allowHttpIndex"), request.value(QStringLiteral("allowHttpIndex"))},
            {QStringLiteral("indexUrl"), request.value(QStringLiteral("indexUrl"))},
            {QStringLiteral("retry"), request.value(QStringLiteral("retry"))},
            {QStringLiteral("timeoutMs"), request.value(QStringLiteral("timeoutMs"))},
        };
        QJsonObject installed;
        if (pins.isEmpty()) {
            installed = operationRequirements(requirementsRequest, context);
        } else {
            const QString constraints = QDir(venvPath).filePath(QStringLiteral("torch-constraints.txt"));
            if (!saveRequirements(constraints, pins))
                return withOwnership(errorObject(QStringLiteral("io"), QStringLiteral("cannot save PyTorch constraints")));
            const auto route = selectRoute(requirementsRequest, &error);
            if (!error.isEmpty())
                return withOwnership(errorObject(QStringLiteral("invalid_network"), error));
            installed = runPipWithRoute(context, python, working, environment, route,
                {QStringLiteral("-r"), requirements, QStringLiteral("-c"), constraints}, requirementsRequest,
                QStringLiteral("pip requirements"));
        }
        if (!installed.value(QStringLiteral("ok")).toBool())
            return withOwnership(installed);
    }

    QJsonObject probeRequest{
        {QStringLiteral("pythonPath"), venv.value(QStringLiteral("pythonPath")).toString()},
        {QStringLiteral("workingDirectory"), working},
        {QStringLiteral("network"), request.value(QStringLiteral("network"))},
        {QStringLiteral("environment"), request.value(QStringLiteral("environment"))},
        {QStringLiteral("timeoutMs"), request.value(QStringLiteral("timeoutMs"))},
    };
    QJsonObject probe = operationProbe(probeRequest, context);
    if (!probe.value(QStringLiteral("ok")).toBool())
        return withOwnership(probe);
    const QJsonObject pythonInfo = probe.value(QStringLiteral("python")).toObject();
    if (!versions.isEmpty()) {
        const auto checked = verifyTorch(python, working, environment, versions, torch, context);
        if (!checked.value(QStringLiteral("ok")).toBool())
            return withOwnership(checked);
    }
    const auto dependencyCheck = operationCheck(probeRequest, context);
    if (!dependencyCheck.value(QStringLiteral("ok")).toBool())
        return withOwnership(dependencyCheck);
    const QString profileValue = request.value(QStringLiteral("profile")).toString();
    QJsonObject profileObject = request.value(QStringLiteral("profile")).toObject();
    const QString profileName = profileObject.value(QStringLiteral("name")).toString();
    const QString profileId = profileObject.value(QStringLiteral("id")).toString();
    QJsonObject profile{
        {QStringLiteral("id"), profileId},
        {QStringLiteral("name"), profileName.isEmpty() ? profileValue : profileName},
        {QStringLiteral("pythonPath"), venv.value(QStringLiteral("pythonPath")).toString()},
        {QStringLiteral("comfyPath"), comfy},
        {QStringLiteral("gitPath"), request.value(QStringLiteral("gitPath")).toString()},
        {QStringLiteral("repository"), request.value(QStringLiteral("repository")).toString()},
        {QStringLiteral("pythonVersion"), pythonInfo.value(QStringLiteral("version")).toString()},
        {QStringLiteral("torchVersion"), pythonInfo.value(QStringLiteral("torchVersion")).toString()},
        {QStringLiteral("cudaRuntime"), pythonInfo.value(QStringLiteral("cudaRuntime")).toString()},
    };
    return withOwnership(QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("action"), QStringLiteral("environment.create")},
        {QStringLiteral("operationId"), context.operationId},
        {QStringLiteral("profile"), profile},
        {QStringLiteral("python"), pythonInfo},
        {QStringLiteral("venvPath"), venvPath},
        {QStringLiteral("pythonPath"), venv.value(QStringLiteral("pythonPath"))},
        {QStringLiteral("message"), QStringLiteral("environment python prepared")},
    });
}

QJsonObject operationEnvironmentRollback(const QJsonObject& request, const Context&)
{
    const QJsonObject ownership = request.value(QStringLiteral("ownership")).toObject();
    const QString token = ownership.value(QStringLiteral("token")).toString().trimmed();
    if (token.isEmpty())
        return errorObject(QStringLiteral("invalid_ownership"),
            QStringLiteral("rollback requires the ownership token"));
    OwnershipRecord record;
    {
        QMutexLocker locker(&ownershipMutex);
        const auto found = ownershipRegistry.constFind(token);
        if (found == ownershipRegistry.constEnd())
            return errorObject(QStringLiteral("invalid_ownership"),
                QStringLiteral("ownership token was not issued by a create operation"));
        if (!found->finalized)
            return errorObject(QStringLiteral("ownership_pending"),
                QStringLiteral("Environment creation is still recording owned files"), true);
        record = *found;
    }
    const QString requestedTarget = ownership.value(QStringLiteral("target")).toString().trimmed();
    if (!requestedTarget.isEmpty() && !QDir::isAbsolutePath(requestedTarget))
        return errorObject(QStringLiteral("invalid_ownership"),
            QStringLiteral("ownership target must be absolute"));
    if (!requestedTarget.isEmpty()
        && QDir::cleanPath(requestedTarget).compare(record.target, Qt::CaseInsensitive) != 0)
        return errorObject(QStringLiteral("invalid_ownership"),
            QStringLiteral("ownership target does not match the recorded operation"));
    const QString target = record.target;
    if (!QFileInfo(target).isDir())
        return errorObject(QStringLiteral("target_missing"),
            QStringLiteral("rollback target does not exist"));
    const QString targetPrefix = target.endsWith(QLatin1Char('/'))
        ? target : target + QLatin1Char('/');
    QJsonArray removed;
    QJsonArray preserved;
    for (const QString& recordedPath : record.createdPaths) {
        const QString path = QDir::cleanPath(recordedPath);
        if (path != target && !path.startsWith(targetPrefix, Qt::CaseInsensitive))
            continue;
        if (!QFileInfo::exists(path))
            continue;
        const QFileInfo info(path);
        if (!info.isDir() || !isUnredirected(info) || !markerMatches(path, token)) {
            preserved.append(path);
            continue;
        }
        const QString pathPrefix = path + QLatin1Char('/');
        for (auto it = record.files.constBegin(); it != record.files.constEnd(); ++it) {
            const QString file = it.key();
            if (file != path && !file.startsWith(pathPrefix, Qt::CaseInsensitive))
                continue;
            const QFileInfo fileInfo(file);
            if (!fileInfo.exists())
                continue;
            if (!isUnredirected(fileInfo) || fileDigest(file) != it.value()) {
                preserved.append(file);
                continue;
            }
            if (QFile::remove(file))
                removed.append(file);
            else
                preserved.append(file);
        }
        for (const auto& child : record.directories) {
            if (child.startsWith(pathPrefix, Qt::CaseInsensitive) && isUnredirected(QFileInfo(child)))
                QDir().rmdir(child);
        }
        if (!isUnredirected(QFileInfo(path)) || !QDir().rmdir(path))
            preserved.append(path);
    }
    if (preserved.isEmpty()) {
        QMutexLocker locker(&ownershipMutex);
        ownershipRegistry.remove(token);
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("action"), QStringLiteral("environment.rollback")},
        {QStringLiteral("token"), token},
        {QStringLiteral("removed"), removed},
        {QStringLiteral("preserved"), preserved},
    };
}

QJsonObject isolatedRequest(QJsonObject request)
{
    QJsonObject env;
    for (const auto& name : QProcessEnvironment::systemEnvironment().keys()) {
        if (name.startsWith(QStringLiteral("PIP_"), Qt::CaseInsensitive)
            || name.startsWith(QStringLiteral("PYTHON"), Qt::CaseInsensitive))
            env.insert(name, QJsonValue::Null);
    }
    for (const auto& name : {QStringLiteral("PYTHONNOUSERSITE"), QStringLiteral("PYTHONSAFEPATH"),
             QStringLiteral("PYTHONDONTWRITEBYTECODE")})
        env.insert(name, QStringLiteral("1"));
    env.insert(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
#ifdef Q_OS_WIN
    env.insert(QStringLiteral("PIP_CONFIG_FILE"), QStringLiteral("NUL"));
#else
    env.insert(QStringLiteral("PIP_CONFIG_FILE"), QStringLiteral("/dev/null"));
#endif
    request.insert(QStringLiteral("environment"), env);
    return request;
}

QString profileKey(const QJsonObject& profile, const QString& key)
{
    for (auto item = profile.constBegin(); item != profile.constEnd(); ++item) {
        if (item.key().compare(key, Qt::CaseInsensitive) == 0)
            return item.key();
    }
    return key;
}

QString profileString(const QJsonObject& profile, const QString& key)
{
    return profile.value(profileKey(profile, key)).toString();
}

QJsonObject operationStageTool(const QJsonObject& request, const Context& context)
{
    const QString tool = request.value(QStringLiteral("tool")).toString();
    const bool pythonTool = tool == QStringLiteral("python");
    static const QRegularExpression pythonVersion(QStringLiteral(R"(^3\.(10|11|12|13)\.\d+$)"));
    static const QRegularExpression gitVersion(QStringLiteral(R"(^\d+\.\d+\.\d+(?:\.windows\.\d+)?$)"));
    const QString version = request.value(QStringLiteral("version")).toString();
    if ((!pythonTool && tool != QStringLiteral("git"))
        || !(pythonTool ? pythonVersion : gitVersion).match(version).hasMatch())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("unsupported private tool version"));

    static const QRegularExpression sha256Pattern(QStringLiteral("^[0-9a-fA-F]{64}$"));
    static const QRegularExpression sha512Pattern(QStringLiteral("^[0-9a-fA-F]{128}$"));
    const QString sha256 = request.value(QStringLiteral("sha256")).toString();
    const QString sha512 = request.value(QStringLiteral("sha512")).toString();
    QByteArray expected512;
    if (!sha512.isEmpty()) {
        expected512 = sha512Pattern.match(sha512).hasMatch() ? QByteArray::fromHex(sha512.toLatin1())
            : QByteArray::fromBase64(sha512.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    }
    if ((sha256.isEmpty() && expected512.isEmpty())
        || (!sha256.isEmpty() && !sha256Pattern.match(sha256).hasMatch())
        || (!sha512.isEmpty() && expected512.size() != 64))
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("a valid trusted archive digest is required"));

    QString error;
    const QFileInfo root(resolvePath(request.value(QStringLiteral("toolRoot")), {}, &error));
    if (!error.isEmpty() || !root.isDir() || !isUnredirected(root))
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("toolRoot must be an existing unredirected directory"));
    const QFileInfo seed(resolvePath(request.value(QStringLiteral("seedPython")), {}, &error));
    if (!error.isEmpty() || !seed.isFile())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("seedPython must be an existing interpreter"));
    const bool useLocal = request.contains(QStringLiteral("archivePath"));
    const QString urlText = request.value(QStringLiteral("url")).toString();
    const QUrl url(urlText, QUrl::StrictMode);
    QString local;
    if (useLocal) {
        local = resolvePath(request.value(QStringLiteral("archivePath")), {}, &error);
        if (!error.isEmpty() || !QFileInfo(local).isFile() || !urlText.isEmpty())
            return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("archivePath must be the sole archive source"));
    } else {
        const QString release = QStringLiteral("/git-for-windows/git/releases/download/v") + version + QLatin1Char('/');
        const QString nuget = QStringLiteral("/v3-flatcontainer/python/%1/python.%1.nupkg").arg(version);
        static const QRegularExpression minGit(QStringLiteral(R"(^MinGit-\d+\.\d+\.\d+(?:\.\d+)?-64-bit\.zip$)"));
        const bool trustedUrl = pythonTool ? url.host() == QStringLiteral("api.nuget.org") && url.path() == nuget
            : url.host() == QStringLiteral("github.com") && url.path() == release + url.fileName()
                && minGit.match(url.fileName()).hasMatch();
        if (!url.isValid() || url.scheme() != QStringLiteral("https") || !url.userInfo().isEmpty()
            || url.port(443) != 443 || url.hasQuery() || url.hasFragment() || !trustedUrl)
            return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("url must match the official tool release"));
    }

    const auto work = isolatedRequest(request);
    const auto network = request.value(QStringLiteral("network")).toObject();
    const auto environment = buildEnvironment(network, work.value(QStringLiteral("environment")), &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    QNetworkProxy proxy;
    if (!cj::network::MirrorRouter::parseProxy(network.value(QStringLiteral("proxyAddress")).toString(), &proxy, &error))
        return errorObject(QStringLiteral("invalid_network"), error);
    if (isCancelled(context))
        return errorObject(QStringLiteral("cancelled"), QStringLiteral("tool staging cancelled"));
    QTemporaryDir directory(QDir(root.absoluteFilePath()).filePath(tool + QStringLiteral("-XXXXXX")));
    if (!directory.isValid())
        return errorObject(QStringLiteral("io"), QStringLiteral("unable to create private tool directory"));
    directory.setAutoRemove(false);
    const auto resultAt = [&](QJsonObject result) {
        result.insert(QStringLiteral("candidatePath"), directory.path());
        return result;
    };
    const auto fail = [&](const QString& code, const QString& message) { return resultAt(errorObject(code, message)); };
    const QDir candidate(directory.path());
    const QString archive = candidate.filePath(QStringLiteral("package.zip"));
    if (useLocal) {
        if (!QFile::copy(local, archive))
            return fail(QStringLiteral("io"), QStringLiteral("unable to copy tool archive"));
    } else {
        const auto download = cj::network::DownloadService::download({url}, archive, sha256.toLatin1(), proxy, {},
            [&](qint64 bytes, std::optional<qint64> total) {
                reportProgress(context, QStringLiteral("download"), tool, bytes, total);
            }, context.cancelled);
        if (!download.succeeded()) {
            const QString code = download.error == cj::network::ErrorKind::Cancelled ? QStringLiteral("cancelled")
                : download.error == cj::network::ErrorKind::Integrity ? QStringLiteral("integrity") : QStringLiteral("download_failed");
            return fail(code, sanitizedDiagnostic(download.message));
        }
    }
    QFile input(archive);
    if (!input.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("io"), QStringLiteral("unable to read tool archive"));
    QCryptographicHash hash256(QCryptographicHash::Sha256);
    QCryptographicHash hash512(QCryptographicHash::Sha512);
    while (!input.atEnd()) {
        if (isCancelled(context))
            return fail(QStringLiteral("cancelled"), QStringLiteral("tool digest verification cancelled"));
        const auto chunk = input.read(1024 * 1024);
        if (chunk.isEmpty())
            return fail(QStringLiteral("io"), QStringLiteral("unable to read tool archive"));
        hash256.addData(chunk);
        if (!expected512.isEmpty())
            hash512.addData(chunk);
    }
    input.close();
    if ((!sha256.isEmpty() && hash256.result().toHex() != sha256.toLatin1().toLower())
        || (!expected512.isEmpty() && hash512.result() != expected512))
        return fail(QStringLiteral("integrity"), QStringLiteral("tool archive digest mismatch"));

    const QString unpacked = candidate.filePath(QStringLiteral("distribution"));
    if (!QDir().mkdir(unpacked))
        return fail(QStringLiteral("io"), QStringLiteral("unable to create tool extraction directory"));
    const int timeout = request.value(QStringLiteral("timeoutMs")).toInt(120'000);
    const auto extracted = runProcess(seed.absoluteFilePath(),
        {QStringLiteral("-I"), QStringLiteral("-B"), QStringLiteral("-c"), detail::extractToolArchiveScript(), archive, unpacked},
        directory.path(), environment, context, timeout, QStringLiteral("extract private tool"));
    if (!extracted.ok)
        return resultAt(outcomeObject(extracted, QStringLiteral("extract private tool")));
    const QFileInfo executable(QDir(unpacked).filePath(pythonTool
        ? QStringLiteral("tools/python.exe") : QStringLiteral("cmd/git.exe")));
    if (!executable.isFile() || executable.size() == 0 || !isUnredirected(executable))
        return fail(QStringLiteral("component_health"), QStringLiteral("archive does not contain the expected private executable"));
    const QStringList arguments = pythonTool ? QStringList{QStringLiteral("-I"), QStringLiteral("-B"),
        QStringLiteral("-c"), QStringLiteral("import platform, venv, ensurepip; print(platform.python_version())")}
        : QStringList{QStringLiteral("--version")};
    const auto checked = runProcess(executable.absoluteFilePath(), arguments, executable.absolutePath(),
        environment, context, timeout, QStringLiteral("verify private tool"));
    if (!checked.ok)
        return resultAt(outcomeObject(checked, QStringLiteral("verify private tool")));
    QString actual = checked.standardOutput.trimmed();
    const QString gitPrefix = QStringLiteral("git version ");
    if (!pythonTool && actual.startsWith(gitPrefix))
        actual = actual.sliced(gitPrefix.size());
    if (actual != version && (pythonTool || !actual.startsWith(version + QStringLiteral(".windows."))))
        return fail(QStringLiteral("component_health"), QStringLiteral("private tool version mismatch"));
    if (isCancelled(context))
        return fail(QStringLiteral("cancelled"), QStringLiteral("tool staging cancelled"));
    QFile::remove(archive);
    return resultAt({{QStringLiteral("ok"), true}, {QStringLiteral("version"), actual},
        {QStringLiteral("path"), executable.absoluteFilePath()},
        {QStringLiteral("sha256"), QString::fromLatin1(hash256.result().toHex())}});
}

QStringList frozenRequirements(const QJsonObject& snapshot, QString* error)
{
    QStringList lines;
    static const QRegularExpression direct(QStringLiteral(R"(^([A-Za-z0-9_.-]+\s*@\s*)(.+)$)"));
    for (const auto& value : snapshot.value(QStringLiteral("packages")).toArray()) {
        QString line = value.toString();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        QString spec = line;
        if (spec.startsWith(QStringLiteral("-e ")) || spec.startsWith(QStringLiteral("--editable ")))
            spec = spec.section(QLatin1Char(' '), 1).trimmed();
        if (!validPackageSpec(spec) || line.endsWith(QLatin1Char('\\'))) {
            *error = QStringLiteral("freeze contains an unsupported requirement");
            return {};
        }
        const auto match = direct.match(line);
        if (match.hasMatch()) {
            const QUrl url(match.captured(2));
            if (url.isValid() && !url.isRelative())
                line = match.captured(1) + url.toString(QUrl::FullyEncoded);
        }
        lines.append(line);
    }
    lines.removeDuplicates();
    lines.sort();
    return lines;
}

QStringList torchRequirements(const QStringList& requirements)
{
    static const QRegularExpression pattern(QStringLiteral(R"(^(torch|torchvision|torchaudio)(==|\s*@\s*))"),
        QRegularExpression::CaseInsensitiveOption);
    return requirements.filter(pattern);
}

bool saveRequirements(const QString& path, const QStringList& requirements)
{
    QSaveFile file(path);
    const QByteArray bytes = (requirements.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

QJsonObject registerCandidate(const QJsonObject& original, const QJsonObject& prepared, const QString& path = {})
{
    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject result{
        {QStringLiteral("ok"), true}, {QStringLiteral("candidateToken"), token},
        {QStringLiteral("originalProfile"), original}, {QStringLiteral("preparedProfile"), prepared},
    };
    if (!path.isEmpty())
        result.insert(QStringLiteral("candidatePath"), path);
    QMutexLocker locker(&candidateMutex);
    preparedCandidates.insert(token, result);
    return result;
}

QJsonObject prepareGitCandidate(const QJsonObject& original, const QJsonObject& change,
    const QJsonObject& request, const Context& context)
{
    QString error;
    const QString path = resolvePath(change.value(QStringLiteral("gitPath")), {}, &error);
    if (!error.isEmpty() || !QFileInfo(path).isFile())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("gitPath must be an existing executable"));
    auto probe = isolatedRequest(request);
    probe.insert(QStringLiteral("executable"), path);
    probe.insert(QStringLiteral("workingDirectory"), profileString(original, QStringLiteral("comfyPath")));
    probe.insert(QStringLiteral("arguments"), QJsonArray{QStringLiteral("--version")});
    const auto detected = operationToolVersion(probe, context);
    if (!detected.value(QStringLiteral("ok")).toBool())
        return detected;
    const QString version = detected.value(QStringLiteral("version")).toString();
    const QString expected = change.value(QStringLiteral("expectedVersion")).toString();
    const QString prefix = QStringLiteral("git version ");
    if (!version.startsWith(prefix) || version.size() == prefix.size()
        || (!expected.isEmpty() && version.sliced(prefix.size()) != expected))
        return errorObject(QStringLiteral("component_health"), QStringLiteral("Git version does not match the selected component"));
    if (isCancelled(context))
        return errorObject(QStringLiteral("cancelled"), QStringLiteral("candidate preparation cancelled"));
    auto prepared = original;
    prepared.insert(profileKey(prepared, QStringLiteral("gitPath")), path);
    return registerCandidate(original, prepared);
}

QJsonObject inheritKernelPackages(const QString& sourcePython, const QString& candidatePython,
    const QString& working, const QJsonObject& environment, const Context& context)
{
    const QString sitePathsScript = QStringLiteral(R"PY(
import json, pathlib, sys
paths = dict.fromkeys(str(p) for entry in sys.path if entry
    for p in [pathlib.Path(entry)] if p.is_absolute() and p.is_dir() and p.name.lower() == 'site-packages')
print('CJ_KERNEL_SITE_PATHS:' + json.dumps(list(paths), ensure_ascii=True))
)PY");
    const auto source = runProcess(sourcePython,
        {QStringLiteral("-I"), QStringLiteral("-B"), QStringLiteral("-c"), sitePathsScript},
        working, environment, context, 120'000, QStringLiteral("read kernel package paths"));
    if (!source.ok)
        return outcomeObject(source, QStringLiteral("read kernel package paths"));
    const QString marker = QStringLiteral("CJ_KERNEL_SITE_PATHS:");
    const auto position = source.standardOutput.lastIndexOf(marker);
    const auto paths = QJsonDocument::fromJson(source.standardOutput.mid(position + marker.size())
        .section(QLatin1Char('\n'), 0, 0).trimmed().toUtf8());
    if (position < 0 || !paths.isArray() || paths.array().isEmpty())
        return errorObject(QStringLiteral("probe_failed"), QStringLiteral("source Python has no package paths"));

    const QString addPathsScript = QStringLiteral(R"PY(
import json, pathlib, sys, sysconfig
target = pathlib.Path(sysconfig.get_path('purelib')).resolve()
prefix = pathlib.Path(sys.prefix).resolve()
if sys.prefix == sys.base_prefix or not target.is_relative_to(prefix):
    raise RuntimeError('Target site-packages is outside the candidate venv')
paths = json.loads(sys.argv[1])
with (target / 'chuangjie-kernel.pth').open('x', encoding='ascii') as link:
    for path in paths:
        print('import site; site.addsitedir(' + ascii(path) + ')', file=link)
)PY");
    const auto linked = runProcess(candidatePython, {QStringLiteral("-I"), QStringLiteral("-B"),
        QStringLiteral("-c"), addPathsScript, QString::fromUtf8(paths.toJson(QJsonDocument::Compact))},
        working, environment, context, 120'000, QStringLiteral("inherit kernel packages"));
    if (!linked.ok)
        return outcomeObject(linked, QStringLiteral("inherit kernel packages"));
    return {{QStringLiteral("ok"), true}};
}

QJsonObject operationCandidatePrepare(const QJsonObject& request, const Context& context)
{
    const auto original = request.value(QStringLiteral("profile")).toObject();
    const QString comfy = profileString(original, QStringLiteral("comfyPath"));
    const QString sourcePython = profileString(original, QStringLiteral("pythonPath"));
    if (profileString(original, QStringLiteral("id")).isEmpty() || !QDir::isAbsolutePath(comfy)
        || !QFileInfo(comfy).isDir() || !QDir::isAbsolutePath(sourcePython) || !QFileInfo(sourcePython).isFile())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("profile requires id, ComfyUI and Python paths"));
    const auto change = request.value(QStringLiteral("change")).toObject();
    const QString action = change.value(QStringLiteral("action")).toString(QStringLiteral("replicate"));
    if (action == QStringLiteral("git"))
        return prepareGitCandidate(original, change, request, context);
    const bool kernelPatch = action == QStringLiteral("kernelRequirements");
    static const QStringList actions{QStringLiteral("replicate"), QStringLiteral("install"),
        QStringLiteral("update"), QStringLiteral("uninstall"), QStringLiteral("requirements"),
        QStringLiteral("kernelRequirements"), QStringLiteral("torch"), QStringLiteral("python")};
    if (!actions.contains(action))
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("unsupported candidate change"));

    QString error;
    QJsonObject selectedTorch;
    if (action == QStringLiteral("torch")) {
        selectedTorch = torchPins(change.value(QStringLiteral("packages")));
        if (selectedTorch.isEmpty()
            || !validateIndexUrl(change.value(QStringLiteral("indexUrl")).toString(), false, &error))
            return errorObject(QStringLiteral("invalid_arguments"),
                QStringLiteral("three exact PyTorch pins and an HTTPS index are required"));
    }
    const QString root = resolvePath(request.value(QStringLiteral("candidateRoot")), {}, &error);
    if (!error.isEmpty() || !QFileInfo(root).isDir())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("candidateRoot must be an existing directory"));
    QString seed = sourcePython;
    if (action == QStringLiteral("python") && (!request.contains(QStringLiteral("seedPython"))
            || change.value(QStringLiteral("expectedVersion")).toString().isEmpty()))
        return errorObject(QStringLiteral("invalid_arguments"),
            QStringLiteral("Python replacement requires seedPython and change.expectedVersion"));
    if (!kernelPatch && request.contains(QStringLiteral("seedPython"))) {
        seed = resolvePath(request.value(QStringLiteral("seedPython")), {}, &error);
        if (!error.isEmpty() || !QFileInfo(seed).isFile())
            return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("seedPython must be an existing interpreter"));
    }
    auto work = isolatedRequest(request);
    work.insert(QStringLiteral("pythonPath"), sourcePython);
    work.insert(QStringLiteral("workingDirectory"), comfy);
    work.insert(QStringLiteral("comfyPath"), comfy);
    auto env = work.value(QStringLiteral("environment")).toObject();
    const QString git = profileString(original, QStringLiteral("gitPath"));
    if (QDir::isAbsolutePath(git) && QFileInfo(git).isFile()) {
        env.insert(QStringLiteral("PATH"), QDir::toNativeSeparators(QFileInfo(git).absolutePath())
            + QDir::listSeparator() + qEnvironmentVariable("PATH"));
        work.insert(QStringLiteral("environment"), env);
    }
    const auto environment = buildEnvironment(work.value(QStringLiteral("network")).toObject(), env, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_environment"), error);
    auto route = selectRoute(work, &error);
    QStringList localArguments;
    if (error.isEmpty() && request.contains(QStringLiteral("wheelDirectory"))) {
        const QString wheels = resolvePath(request.value(QStringLiteral("wheelDirectory")), {}, &error);
        if (!QFileInfo(wheels).isDir())
            error = QStringLiteral("wheelDirectory must be an existing directory");
        localArguments = {QStringLiteral("--find-links"), wheels};
    }
    if (!error.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), error);
    const auto snapshot = operationFreeze(work, context);
    if (!snapshot.value(QStringLiteral("ok")).toBool())
        return snapshot;
    const auto source = frozenRequirements(snapshot, &error);
    if (!error.isEmpty())
        return errorObject(QStringLiteral("unsupported_requirements"), error);
    const auto torch = torchRequirements(source);
    static const QRegularExpression channelPattern(QStringLiteral(R"(\+(cu[0-9]{2,3}|cpu)$)"));
    for (const auto& requirement : torch) {
        const auto channel = channelPattern.match(requirement);
        if (channel.hasMatch())
            route.extraIndexUrls.append(QStringLiteral("https://download.pytorch.org/whl/") + channel.captured(1));
    }
    route.extraIndexUrls.removeDuplicates();

    if (isCancelled(context))
        return errorObject(QStringLiteral("cancelled"), QStringLiteral("candidate preparation cancelled"));
    const QString canonicalRoot = QFileInfo(root).canonicalFilePath();
    if (canonicalRoot.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("candidateRoot is unavailable"));
    QTemporaryDir directory(QDir(canonicalRoot).filePath(QStringLiteral("component-XXXXXX")));
    if (!directory.isValid())
        return errorObject(QStringLiteral("io"), QStringLiteral("cannot create candidate directory"));
    directory.setAutoRemove(false);
    const auto resultAt = [&](QJsonObject result) {
        result.insert(QStringLiteral("candidatePath"), directory.path());
        return result;
    };
    const auto fail = [&](const QString& code, const QString& message) { return resultAt(errorObject(code, message)); };
    auto venv = work;
    venv.insert(QStringLiteral("pythonPath"), seed);
    venv.insert(QStringLiteral("venvPath"), directory.path());
    venv.remove(QStringLiteral("clear"));
    const auto created = operationVenv(venv, context);
    if (!created.value(QStringLiteral("ok")).toBool())
        return resultAt(created);
    const QString python = created.value(QStringLiteral("pythonPath")).toString();
    work.insert(QStringLiteral("pythonPath"), python);
    const auto identity = operationProbe(work, context);
    if (!identity.value(QStringLiteral("ok")).toBool())
        return resultAt(identity);
    const auto interpreter = identity.value(QStringLiteral("python")).toObject();
    if (!interpreter.value(QStringLiteral("venv")).toBool()
        || QFileInfo(interpreter.value(QStringLiteral("prefix")).toString()).canonicalFilePath()
            != QFileInfo(directory.path()).canonicalFilePath())
        return fail(QStringLiteral("venv_failed"), QStringLiteral("candidate interpreter is outside its venv"));
    if (action == QStringLiteral("python") && interpreter.value(QStringLiteral("version"))
            != change.value(QStringLiteral("expectedVersion")))
        return fail(QStringLiteral("component_health"), QStringLiteral("Python version does not match the selected component"));

    if (kernelPatch) {
        const auto inherited = inheritKernelPackages(sourcePython, python, comfy, environment, context);
        if (!inherited.value(QStringLiteral("ok")).toBool())
            return resultAt(inherited);
    } else {
        const auto seededSnapshot = operationFreeze(work, context);
        if (!seededSnapshot.value(QStringLiteral("ok")).toBool())
            return resultAt(seededSnapshot);
        const auto seeded = frozenRequirements(seededSnapshot, &error);
        if (!error.isEmpty())
            return fail(QStringLiteral("unsupported_requirements"), error);
        QStringList restoreLines;
        for (const auto& requirement : source) {
            if (!seeded.contains(requirement))
                restoreLines.append(requirement);
        }
        if (!restoreLines.isEmpty()) {
            const QString restore = QDir(directory.path()).filePath(QStringLiteral("source-requirements.txt"));
            if (!saveRequirements(restore, restoreLines))
                return fail(QStringLiteral("io"), QStringLiteral("cannot save source requirements"));
            const auto restored = runPipWithRoute(context, python, comfy, environment, route,
                localArguments + QStringList{QStringLiteral("--no-deps"), QStringLiteral("--src"),
                    QDir(directory.path()).filePath(QStringLiteral("src")), QStringLiteral("-r"), restore},
                work, QStringLiteral("candidate restore"));
            QFile::remove(restore);
            if (!restored.value(QStringLiteral("ok")).toBool())
                return resultAt(restored);
        }
        const auto reproduced = operationFreeze(work, context);
        if (!reproduced.value(QStringLiteral("ok")).toBool())
            return resultAt(reproduced);
        if (frozenRequirements(reproduced, &error) != source || !error.isEmpty())
            return fail(QStringLiteral("snapshot_mismatch"), QStringLiteral("candidate dependencies differ from source"));
    }

    if (action != QStringLiteral("replicate") && action != QStringLiteral("python")) {
        QStringList arguments = localArguments;
        if (action == QStringLiteral("requirements") || kernelPatch) {
            const auto path = resolvePath(change.value(QStringLiteral("requirementsPath")), comfy, &error);
            if (!error.isEmpty() || !QFileInfo(path).isFile())
                return fail(QStringLiteral("requirements_missing"), QStringLiteral("requirements path does not exist"));
            arguments.append({QStringLiteral("-r"), path});
            if (!torch.isEmpty()) {
                const QString constraints = QDir(directory.path()).filePath(QStringLiteral("torch-constraints.txt"));
                if (!saveRequirements(constraints, torch))
                    return fail(QStringLiteral("io"), QStringLiteral("cannot save PyTorch constraints"));
                arguments.append({QStringLiteral("-c"), constraints});
            }
        } else {
            bool valid = false;
            const auto specs = stringList(change.value(QStringLiteral("packages")), &valid);
            if (!valid || specs.isEmpty() || !std::all_of(specs.cbegin(), specs.cend(), validPackageSpec))
                return fail(QStringLiteral("invalid_arguments"), QStringLiteral("candidate change requires package specs"));
            arguments.append(specs);
        }
        QJsonObject modified;
        if (action == QStringLiteral("uninstall")) {
            work.insert(QStringLiteral("packages"), change.value(QStringLiteral("packages")));
            modified = operationUninstall(work, context);
        } else {
            auto changeRoute = route;
            if (action == QStringLiteral("torch")) {
                auto torchRequest = work;
                torchRequest.insert(QStringLiteral("indexUrl"), change.value(QStringLiteral("indexUrl")));
                changeRoute = selectRoute(torchRequest, &error);
                if (!error.isEmpty())
                    return fail(QStringLiteral("invalid_network"), error);
            }
            if (action == QStringLiteral("torch") || action == QStringLiteral("update"))
                arguments.prepend(QStringLiteral("--upgrade"));
            modified = runPipWithRoute(context, python, comfy, environment, changeRoute, arguments,
                work, QStringLiteral("candidate install"));
        }
        if (!modified.value(QStringLiteral("ok")).toBool())
            return resultAt(modified);
    }

    const auto installed = operationFreeze(work, context);
    if (!installed.value(QStringLiteral("ok")).toBool())
        return resultAt(installed);
    const auto installedTorch = torchRequirements(frozenRequirements(installed, &error));
    if (!error.isEmpty() || (action != QStringLiteral("torch") && installedTorch != torch))
        return fail(QStringLiteral("snapshot_mismatch"), QStringLiteral("candidate changed the PyTorch combination"));
    if (action == QStringLiteral("torch") && installedTorch.size() != 3)
        return fail(QStringLiteral("component_health"), QStringLiteral("candidate requires PyTorch, torchvision and torchaudio"));
    if (!selectedTorch.isEmpty()) {
        const auto checked = verifyTorch(python, comfy, environment, selectedTorch, change, context);
        if (!checked.value(QStringLiteral("ok")).toBool())
            return resultAt(checked);
    }
    const QString device = profileString(original, QStringLiteral("device"));
    if (!work.contains(QStringLiteral("device")) && !device.isEmpty())
        work.insert(QStringLiteral("device"), device);
    const auto health = operationComponentHealth(work, context);
    if (!health.value(QStringLiteral("ok")).toBool())
        return resultAt(health);
    if (request.value(QStringLiteral("auditComfy")).toBool()) {
        const auto audit = operationDependencyAudit(work, context);
        if (!audit.value(QStringLiteral("ok")).toBool())
            return resultAt(audit);
        if (!audit.value(QStringLiteral("missing")).toArray().isEmpty()) {
            auto failure = errorObject(QStringLiteral("dependencies_missing"), QStringLiteral("candidate does not satisfy ComfyUI requirements"));
            failure.insert(QStringLiteral("missing"), audit.value(QStringLiteral("missing")));
            return resultAt(failure);
        }
    }
    if (isCancelled(context))
        return fail(QStringLiteral("cancelled"), QStringLiteral("candidate preparation cancelled"));
    auto prepared = original;
    prepared.insert(profileKey(prepared, QStringLiteral("pythonPath")), python);
    return registerCandidate(original, prepared, directory.path());
}

QJsonObject operationCandidateGet(const QJsonObject& request)
{
    QMutexLocker locker(&candidateMutex);
    const auto candidate = preparedCandidates.value(request.value(QStringLiteral("candidateToken")).toString());
    const auto profile = candidate.value(QStringLiteral("preparedProfile")).toObject();
    const QString python = profileString(profile, QStringLiteral("pythonPath"));
    const QString git = profileString(profile, QStringLiteral("gitPath"));
    if (candidate.isEmpty() || !QFileInfo(python).isFile()
        || (QDir::isAbsolutePath(git) && !QFileInfo(git).isFile()))
        return errorObject(QStringLiteral("invalid_candidate"), QStringLiteral("candidate is unavailable"));
    return candidate;
}

QJsonObject operationCandidateRelease(const QJsonObject& request)
{
    QMutexLocker locker(&candidateMutex);
    const auto token = request.value(QStringLiteral("candidateToken")).toString();
    return {{QStringLiteral("ok"), true}, {QStringLiteral("released"), preparedCandidates.remove(token) != 0}};
}

QJsonObject operationAttentionInstall(const QJsonObject& request, const Context& context)
{
    QString error;
    const QString root = resolvePath(request.value(QStringLiteral("overlayRoot")), {}, &error);
    if (!error.isEmpty() || !QFileInfo(root).isDir())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("overlayRoot must be an existing directory"));
    const auto selection = request.value(QStringLiteral("compatibility")).toObject();
    const auto wheels = request.value(QStringLiteral("wheels")).toArray();
    if (wheels.size() != 2 || selection.value(QStringLiteral("caps")).toArray().isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("a CUDA compatibility record and two verified wheels are required"));
    struct Wheel {
        QString name;
        QByteArray sha256;
        QVector<QUrl> sources;
    };
    static const QRegularExpression wheelPattern(QStringLiteral(R"(^(sageattention|triton_windows|triton)-[A-Za-z0-9_.+!-]+\.whl$)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression hashPattern(QStringLiteral(R"(^[A-Fa-f0-9]{64}$)"));
    QList<Wheel> downloads;
    QSet<QString> components;
    for (const auto& value : wheels) {
        const auto entry = value.toObject();
        const QString name = entry.value(QStringLiteral("name")).toString();
        const QString hash = entry.value(QStringLiteral("sha256")).toString();
        const auto match = wheelPattern.match(name);
        if (!match.hasMatch() || !hashPattern.match(hash).hasMatch())
            return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("wheel name or SHA-256 is invalid"));
        components.insert(match.captured(1).toLower() == QStringLiteral("sageattention")
            ? QStringLiteral("sageattention") : QStringLiteral("triton"));
        QVector<QUrl> urls;
        for (const auto& source : entry.value(QStringLiteral("sources")).toArray()) {
            const QUrl url(source.toString());
            if (!url.isValid() || url.scheme() != QStringLiteral("https") || url.host().isEmpty() || !url.userInfo().isEmpty())
                return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("wheel sources require HTTPS URLs without user information"));
            urls.append(url);
        }
        if (urls.isEmpty())
            return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("wheel sources are required"));
        downloads.append(Wheel{name, hash.toLatin1(), urls});
    }
    if (components.size() != 2)
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("select one SageAttention wheel and one Triton wheel"));
    auto work = isolatedRequest(request);
    const auto probe = operationProbe(work, context);
    if (!probe.value(QStringLiteral("ok")).toBool())
        return probe;
    const auto identity = probe.value(QStringLiteral("python")).toObject();
    if (!identity.value(QStringLiteral("cudaAvailable")).toBool())
        return errorObject(QStringLiteral("unsupported"), QStringLiteral("SageAttention requires a usable CUDA GPU"));
    for (const auto& key : {QStringLiteral("pythonTag"), QStringLiteral("torchVersion"),
             QStringLiteral("cudaRuntime"), QStringLiteral("platform"), QStringLiteral("caps")}) {
        if (selection.value(key) != identity.value(key))
            return errorObject(QStringLiteral("incompatible_wheels"), QStringLiteral("wheel compatibility does not match the interpreter: ") + key);
    }
    const auto network = request.value(QStringLiteral("network")).toObject();
    QNetworkProxy proxy(QNetworkProxy::DefaultProxy);
    if (!cj::network::MirrorRouter::parseProxy(network.value(QStringLiteral("proxyAddress")).toString(), &proxy, &error))
        return errorObject(QStringLiteral("invalid_network"), error);
    const QString canonicalRoot = QFileInfo(root).canonicalFilePath();
    if (canonicalRoot.isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("overlayRoot is unavailable"));
    QTemporaryDir directory(QDir(canonicalRoot).filePath(QStringLiteral("sage-XXXXXX")));
    if (!directory.isValid())
        return errorObject(QStringLiteral("io"), QStringLiteral("cannot create SageAttention candidate directory"));
    directory.setAutoRemove(false);
    const auto resultAt = [&](QJsonObject result) {
        result.insert(QStringLiteral("candidatePath"), directory.path());
        return result;
    };
    const QDir candidate(directory.path());
    const QString overlay = candidate.filePath(QStringLiteral("overlay"));
    QStringList pip{QStringLiteral("-I"), QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("install"),
        QStringLiteral("--disable-pip-version-check"), QStringLiteral("--no-input"), QStringLiteral("--no-index"),
        QStringLiteral("--no-deps"), QStringLiteral("--no-compile"), QStringLiteral("--target"), overlay};
    for (const auto& wheel : downloads) {
        const QString destination = candidate.filePath(wheel.name);
        const auto download = cj::network::DownloadService::download(wheel.sources, destination, wheel.sha256, proxy, {},
            [&](qint64 bytes, std::optional<qint64> total) {
                reportProgress(context, QStringLiteral("download"), wheel.name, bytes, total);
            }, context.cancelled);
        if (!download.succeeded()) {
            const auto code = download.error == cj::network::ErrorKind::Cancelled ? QStringLiteral("cancelled")
                : download.error == cj::network::ErrorKind::Integrity ? QStringLiteral("integrity") : QStringLiteral("download_failed");
            return resultAt(errorObject(code, sanitizedDiagnostic(download.message)));
        }
        pip.append(destination);
    }
    auto overrides = work.value(QStringLiteral("environment")).toObject();
    for (const auto& key : {QStringLiteral("TRITON_CACHE_DIR"), QStringLiteral("TORCH_EXTENSIONS_DIR"), QStringLiteral("CUDA_CACHE_PATH")}) {
        const QString cache = candidate.filePath(key.toLower());
        if (!QDir().mkpath(cache))
            return resultAt(errorObject(QStringLiteral("io"), QStringLiteral("cannot create isolated GPU cache")));
        overrides.insert(key, cache);
    }
    work.insert(QStringLiteral("environment"), overrides);
    const auto environment = buildEnvironment(network, overrides, &error);
    if (!error.isEmpty())
        return resultAt(errorObject(QStringLiteral("invalid_environment"), error));
    const QString working = workingDirectory(work, &error);
    const QString python = resolvePath(work.value(QStringLiteral("pythonPath")), working, &error);
    if (!error.isEmpty())
        return resultAt(errorObject(QStringLiteral("invalid_arguments"), error));
    const auto installed = runProcess(python, pip, working, environment, context,
        work.value(QStringLiteral("timeoutMs")).toInt(480'000), QStringLiteral("attention install"));
    if (!installed.ok)
        return resultAt(outcomeObject(installed, QStringLiteral("attention install")));
    work.insert(QStringLiteral("overlayPath"), overlay);
    work.insert(QStringLiteral("expectedTorch"), selection.value(QStringLiteral("torchVersion")));
    work.insert(QStringLiteral("expectedCaps"), selection.value(QStringLiteral("caps")));
    work.insert(QStringLiteral("timeoutMs"), work.value(QStringLiteral("timeoutMs")).toInt(480'000));
    const auto result = operationAttentionDetect(work, context);
    if (!result.value(QStringLiteral("ok")).toBool())
        return resultAt(result);
    if (!result.value(QStringLiteral("gpuTested")).toBool())
        return resultAt(errorObject(QStringLiteral("probe_failed"), result.value(QStringLiteral("error")).toString()));
    if (isCancelled(context))
        return resultAt(errorObject(QStringLiteral("cancelled"), QStringLiteral("SageAttention preparation cancelled")));
    return resultAt(result);
}

QJsonObject dispatch(const QString& operation, const QJsonObject& request, const Context& context)
{
    if (operation == QStringLiteral("packages.attention.install"))
        return operationAttentionInstall(request, context);
    if (operation == QStringLiteral("packages.candidate.prepare"))
        return operationCandidatePrepare(request, context);
    if (operation == QStringLiteral("packages.candidate.get"))
        return operationCandidateGet(request);
    if (operation == QStringLiteral("packages.candidate.release"))
        return operationCandidateRelease(request);
    if (operation == QStringLiteral("packages.list"))
        return operationList(request, context);
    if (operation == QStringLiteral("packages.install") || operation == QStringLiteral("packages.installWheel"))
        return operationInstall(request, context);
    if (operation == QStringLiteral("packages.uninstall"))
        return operationUninstall(request, context);
    if (operation == QStringLiteral("packages.installRequirements"))
        return operationRequirements(request, context);
    if (operation == QStringLiteral("packages.check"))
        return operationCheck(request, context);
    if (operation == QStringLiteral("packages.freeze"))
        return operationFreeze(request, context);
    if (operation == QStringLiteral("packages.venv") || operation == QStringLiteral("packages.ensureVenv"))
        return operationVenv(request, context);
    if (operation == QStringLiteral("packages.probe"))
        return operationProbe(request, context);
    if (operation == QStringLiteral("packages.toolVersion"))
        return operationToolVersion(request, context);
    if (operation == QStringLiteral("packages.tools.stage"))
        return operationStageTool(request, context);
    if (operation == QStringLiteral("packages.dependencies.audit"))
        return operationDependencyAudit(request, context);
    if (operation == QStringLiteral("packages.dependencies.stamp"))
        return operationDependencyStamp(request, context);
    if (operation == QStringLiteral("packages.components.health"))
        return operationComponentHealth(request, context);
    if (operation == QStringLiteral("packages.components.cache.identity"))
        return operationComponentCacheIdentity(request, context);
    if (operation == QStringLiteral("packages.components.cache.save"))
        return operationComponentCacheSave(request, context);
    if (operation == QStringLiteral("packages.components.cache.load"))
        return operationComponentCacheLoad(request, context);
    if (operation == QStringLiteral("packages.attention.detect"))
        return operationAttentionDetect(request, context);
    if (operation == QStringLiteral("packages.routes"))
        return operationRoutes(request, operation);
    if (operation == QStringLiteral("packages.environment.create"))
        return operationEnvironmentCreate(request, context);
    if (operation == QStringLiteral("packages.environment.rollback"))
        return operationEnvironmentRollback(request, context);
    return errorObject(QStringLiteral("unknown_operation"), QStringLiteral("unknown packages operation: ") + operation);
}

} // namespace

QStringList operations()
{
    return {
        QStringLiteral("packages.list"),
        QStringLiteral("packages.install"),
        QStringLiteral("packages.installWheel"),
        QStringLiteral("packages.uninstall"),
        QStringLiteral("packages.installRequirements"),
        QStringLiteral("packages.check"),
        QStringLiteral("packages.freeze"),
        QStringLiteral("packages.venv"),
        QStringLiteral("packages.ensureVenv"),
        QStringLiteral("packages.probe"),
        QStringLiteral("packages.toolVersion"),
        QStringLiteral("packages.tools.stage"),
        QStringLiteral("packages.dependencies.audit"),
        QStringLiteral("packages.dependencies.stamp"),
        QStringLiteral("packages.components.health"),
        QStringLiteral("packages.components.cache.identity"),
        QStringLiteral("packages.components.cache.save"),
        QStringLiteral("packages.components.cache.load"),
        QStringLiteral("packages.attention.detect"),
        QStringLiteral("packages.attention.install"),
        QStringLiteral("packages.candidate.prepare"),
        QStringLiteral("packages.candidate.get"),
        QStringLiteral("packages.candidate.release"),
        QStringLiteral("packages.routes"),
        QStringLiteral("packages.environment.create"),
        QStringLiteral("packages.environment.rollback"),
    };
}

QJsonObject invoke(const QString& operation, const QJsonObject& request,
    ProgressCallback progress, CancelledCallback cancelled, LogCallback log)
{
    Context context{
        generateOperationId(request),
        std::move(progress),
        std::move(cancelled),
        std::move(log),
    };
    if (operation.trimmed().isEmpty())
        return errorObject(QStringLiteral("invalid_arguments"), QStringLiteral("operation must be a non-empty string"));
    return dispatch(operation, request, context);
}

QJsonObject invoke(const QJsonObject& request, ProgressCallback progress,
    CancelledCallback cancelled, LogCallback log)
{
    const QString operation = request.value(QStringLiteral("op")).toString().trimmed();
    return invoke(operation, request, std::move(progress), std::move(cancelled), std::move(log));
}

} // namespace cj::packages
