#include "component_catalog.hpp"

#include "cj/core/bootstrap.hpp"
#include "cj/core/packages.hpp"
#include "network_transport.hpp"
#include "process_runner.h"

#include <QByteArray>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVersionNumber>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace cj::component_catalog {
namespace {

constexpr int kDefaultCatalogTimeoutMs = 30'000;
constexpr int kDefaultProbeTimeoutMs = 120'000;
constexpr int kDefaultProcessTimeoutMs = 15'000;
constexpr qsizetype kMaxResponseBytes = 16 * 1024 * 1024;
constexpr int kBatchConcurrency = 6;

const QString kNugetBase = QStringLiteral("https://api.nuget.org/v3-flatcontainer/python/");
const QString kTorchPage = QStringLiteral("https://pytorch.org/get-started/previous-versions/");
const QString kMirrorTorchPage = QStringLiteral("https://mirrors.aliyun.com/pytorch-wheels/");
const QString kGitApiBase =
    QStringLiteral("https://api.github.com/repos/git-for-windows/git/releases");
const QString kGitAtom = QStringLiteral("https://github.com/git-for-windows/git/releases.atom");
const QString kGitReleasePrefix = QStringLiteral("https://github.com/git-for-windows/git/releases/");

struct HttpResult final {
    bool ok = false;
    bool fallbackEligible = false;
    bool cancelled = false;
    bool timedOut = false;
    int status = 0;
    QByteArray body;
    QHash<QByteArray, QByteArray> headers;
    QString code;
    QString error;
};

struct FetchSpec final {
    QString key;
    QUrl url;
    QByteArray method = QByteArrayLiteral("GET");
    QList<QPair<QByteArray, QByteArray>> headers;
};

struct ProcessOutcome final {
    bool ok = false;
    bool cancelled = false;
    bool timedOut = false;
    int exitCode = -1;
    QString standardOutput;
    QString standardError;
    QString error;
};

struct TorchCommand final {
    QStringList packages;
    QString indexUrl;
    QString cuda;
};

bool isCancelled(const CancelledCallback& cancelled)
{
    return cancelled && cancelled();
}

QJsonObject failure(const QString& code, const QString& message, bool retryable = false)
{
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
        {QStringLiteral("error"), message},
        {QStringLiteral("retryable"), retryable},
    };
}

QJsonValue property(const QJsonObject& object, const QString& name)
{
    const QJsonValue direct = object.value(name);
    if (!direct.isUndefined()) {
        return direct;
    }
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
            return it.value();
        }
    }
    return QJsonValue(QJsonValue::Undefined);
}

QString textValue(const QJsonObject& object, const QString& name, const QString& fallback = {})
{
    const QJsonValue value = property(object, name);
    return value.isString() ? value.toString() : fallback;
}

bool boolValue(const QJsonObject& object, const QString& name, bool fallback = false)
{
    const QJsonValue value = property(object, name);
    return value.isBool() ? value.toBool() : fallback;
}

QStringList stringList(const QJsonValue& value)
{
    QStringList result;
    if (!value.isArray()) {
        return result;
    }
    for (const QJsonValue& item : value.toArray()) {
        if (item.isString()) {
            result.append(item.toString());
        }
    }
    return result;
}

QJsonArray stringArray(const QStringList& values)
{
    QJsonArray result;
    for (const QString& value : values) {
        result.append(value);
    }
    return result;
}

QString lowerAscii(QString value)
{
    return value.trimmed().toLower();
}

bool isWindowsX64(const QString& platform)
{
    return platform.compare(QStringLiteral("win-amd64"), Qt::CaseInsensitive) == 0
        || platform.compare(QStringLiteral("win_amd64"), Qt::CaseInsensitive) == 0;
}

bool isKnownCapability(const QString& value)
{
    static const QSet<QString> known{
        QStringLiteral("5.0"), QStringLiteral("5.2"), QStringLiteral("5.3"),
        QStringLiteral("6.0"), QStringLiteral("6.1"), QStringLiteral("6.2"),
        QStringLiteral("7.0"), QStringLiteral("7.5"), QStringLiteral("8.0"),
        QStringLiteral("8.6"), QStringLiteral("8.9"), QStringLiteral("9.0"),
        QStringLiteral("10.0"), QStringLiteral("12.0"),
    };
    return known.contains(value);
}

QVersionNumber versionOf(const QString& value)
{
    QString normalized = value.trimmed();
    const qsizetype plus = normalized.indexOf(QLatin1Char('+'));
    if (plus >= 0) {
        normalized.truncate(plus);
    }
    return QVersionNumber::fromString(normalized);
}

bool validSha256(const QString& value)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-fA-F]{64}$"));
    return pattern.match(value).hasMatch();
}

bool validSha512(const QString& value)
{
    static const QRegularExpression hexPattern(QStringLiteral("^[0-9a-fA-F]{128}$"));
    if (hexPattern.match(value).hasMatch()) {
        return true;
    }
    const QByteArray decoded =
        QByteArray::fromBase64(value.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    return decoded.size() == 64;
}

void emitProgress(const ProgressCallback& progress, const QString& stage,
    const QString& message, std::optional<qint64> current = std::nullopt,
    std::optional<qint64> total = std::nullopt)
{
    if (!progress) {
        return;
    }
    QJsonObject event{
        {QStringLiteral("operation"), QStringLiteral("components.catalog")},
        {QStringLiteral("stage"), stage},
        {QStringLiteral("message"), message},
    };
    if (current) {
        event.insert(QStringLiteral("current"), *current);
    }
    if (total) {
        event.insert(QStringLiteral("total"), *total);
    }
    progress(event);
}

QString decodeHtml(QString value)
{
    value.replace(QStringLiteral("&nbsp;"), QStringLiteral(" "));
    value.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
    value.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
    value.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    value.replace(QStringLiteral("&apos;"), QStringLiteral("'"));
    value.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
    value.replace(QStringLiteral("&amp;"), QStringLiteral("&"));

    static const QRegularExpression decimalPattern(QStringLiteral("&#(\\d+);"));
    static const QRegularExpression hexPattern(QStringLiteral("&#[xX]([0-9a-fA-F]+);"));
    const auto replaceNumeric = [&value](const QRegularExpression& pattern, int base) {
        QString output;
        qsizetype last = 0;
        auto matches = pattern.globalMatch(value);
        while (matches.hasNext()) {
            const QRegularExpressionMatch match = matches.next();
            output += value.mid(last, match.capturedStart() - last);
            bool ok = false;
            const uint codePoint = match.captured(1).toUInt(&ok, base);
            if (ok && codePoint > 0 && codePoint <= 0xFFFF) {
                output.append(QChar(static_cast<ushort>(codePoint)));
            } else {
                output += match.captured(0);
            }
            last = match.capturedEnd();
        }
        output += value.mid(last);
        value = std::move(output);
    };
    replaceNumeric(decimalPattern, 10);
    replaceNumeric(hexPattern, 16);
    return value;
}

QString stripHtml(const QString& html)
{
    QString text = html;
    text.remove(QRegularExpression(QStringLiteral("<[^>]+>"),
        QRegularExpression::DotMatchesEverythingOption));
    return decodeHtml(text);
}

QString releaseBodyHash(const QString& body, const QString& name)
{
    QStringList lines;
    static const QRegularExpression rowPattern(QStringLiteral("<tr\\b[^>]*>.*?</tr>"),
        QRegularExpression::DotMatchesEverythingOption | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression cellPattern(QStringLiteral("</?t[dh]\\b[^>]*>"),
        QRegularExpression::CaseInsensitiveOption);
    auto rows = rowPattern.globalMatch(body);
    while (rows.hasNext()) {
        QString row = rows.next().captured(0);
        row.replace(cellPattern, QStringLiteral(" "));
        lines.append(stripHtml(row));
    }
    for (const QString& raw : body.split(QLatin1Char('\n'))) {
        lines.append(stripHtml(raw));
    }

    const QRegularExpression filePattern(
        QStringLiteral("(?<![A-Za-z0-9_.-])") + QRegularExpression::escape(name)
        + QStringLiteral("(?![A-Za-z0-9_.-])"));
    static const QRegularExpression hashPattern(
        QStringLiteral("(?<![a-fA-F0-9])[a-fA-F0-9]{64}(?![a-fA-F0-9])"));
    for (const QString& line : lines) {
        if (!filePattern.match(line).hasMatch()) {
            continue;
        }
        QString found;
        int count = 0;
        auto hashes = hashPattern.globalMatch(line);
        while (hashes.hasNext()) {
            found = hashes.next().captured(0);
            ++count;
        }
        if (count == 1) {
            return found;
        }
    }
    return {};
}

QNetworkProxy networkProxy(const QJsonObject& network, QString* error)
{
    QNetworkProxy proxy(QNetworkProxy::DefaultProxy);
    const QString address = textValue(network, QStringLiteral("proxyAddress")).trimmed();
    if (address.isEmpty()) {
        return proxy;
    }
    QString safeError;
    if (!cj::network::MirrorRouter::parseProxy(address, &proxy, &safeError)) {
        if (error != nullptr) {
            *error = safeError.isEmpty() ? QStringLiteral("proxyAddress is invalid") : safeError;
        }
        return {};
    }
    return proxy;
}

HttpResult resultFromReply(QNetworkReply* reply, const QByteArray& method,
    bool timedOut, bool cancelRequested)
{
    HttpResult result;
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    for (const QByteArray& name : reply->rawHeaderList()) {
        result.headers.insert(name.toLower(), reply->rawHeader(name));
    }
    if (method != QByteArrayLiteral("HEAD")) {
        result.body = reply->readAll();
        if (result.body.size() > kMaxResponseBytes) {
            result.code = QStringLiteral("invalid_data");
            result.error = QStringLiteral("catalog response is too large");
            return result;
        }
    }
    if (cancelRequested) {
        result.cancelled = true;
        result.code = QStringLiteral("cancelled");
        result.error = QStringLiteral("operation was cancelled");
        return result;
    }
    if (timedOut) {
        result.timedOut = true;
        result.fallbackEligible = true;
        result.code = QStringLiteral("timeout");
        result.error = QStringLiteral("catalog request timed out");
        return result;
    }
    if (result.status >= 200 && result.status < 300
        && reply->error() == QNetworkReply::NoError) {
        result.ok = true;
        return result;
    }
    if (result.status >= 400) {
        const bool transient = result.status == 403 || result.status == 429
            || result.status >= 500;
        result.fallbackEligible = transient;
        result.code = transient ? QStringLiteral("network") : QStringLiteral("http");
        result.error = QStringLiteral("HTTP %1").arg(result.status);
        return result;
    }
    result.fallbackEligible = true;
    result.code = QStringLiteral("network");
    result.error = reply->errorString().isEmpty()
        ? QStringLiteral("network request failed") : reply->errorString();
    return result;
}

QHash<QString, HttpResult> fetchBatch(const QVector<FetchSpec>& requests,
    const QJsonObject& network, int timeoutMs, const CancelledCallback& cancelled)
{
    QHash<QString, HttpResult> output;
    if (requests.isEmpty()) {
        return output;
    }

    QString proxyError;
    const QNetworkProxy proxy = networkProxy(network, &proxyError);
    if (!proxyError.isEmpty()) {
        for (const FetchSpec& spec : requests) {
            HttpResult result;
            result.code = QStringLiteral("invalid_network");
            result.error = proxyError;
            output.insert(spec.key, result);
        }
        return output;
    }

    QNetworkAccessManager manager;
    manager.setProxy(proxy);

    struct Pending final {
        QNetworkReply* reply = nullptr;
        int index = -1;
        QElapsedTimer timer;
        bool timedOut = false;
    };
    QHash<QNetworkReply*, Pending> pending;
    int next = 0;
    int completed = 0;
    bool cancelRequested = false;
    QEventLoop loop;
    QTimer pollTimer;
    pollTimer.setInterval(50);

    std::function<void()> startMore;
    startMore = [&] {
        while (!cancelRequested && pending.size() < kBatchConcurrency
            && next < requests.size()) {
            const FetchSpec& spec = requests.at(next);
            const int index = next++;
            QNetworkRequest request(spec.url);
            request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                QNetworkRequest::NoLessSafeRedirectPolicy);
            request.setRawHeader("User-Agent",
                "ChuangJie-Launcher/ComponentCatalog");
            request.setRawHeader("Accept", "*/*");
            for (const auto& header : spec.headers) {
                request.setRawHeader(header.first, header.second);
            }
            QNetworkReply* reply = spec.method == QByteArrayLiteral("HEAD")
                ? manager.head(request) : manager.get(request);
            Pending item;
            item.reply = reply;
            item.index = index;
            item.timer.start();
            pending.insert(reply, item);
            QObject::connect(reply, &QNetworkReply::finished, &loop, [&, reply, index] {
                const Pending state = pending.take(reply);
                const FetchSpec& current = requests.at(index);
                HttpResult result = resultFromReply(reply, current.method,
                    state.timedOut, cancelRequested);
                output.insert(current.key, result);
                reply->deleteLater();
                ++completed;
                if (!cancelRequested) {
                    startMore();
                }
                if (completed == requests.size()) {
                    loop.quit();
                }
            });
        }
    };

    QObject::connect(&pollTimer, &QTimer::timeout, &loop, [&] {
        if (!cancelRequested && isCancelled(cancelled)) {
            cancelRequested = true;
            for (auto it = pending.begin(); it != pending.end(); ++it) {
                it.key()->abort();
            }
            while (next < requests.size()) {
                HttpResult result;
                result.cancelled = true;
                result.code = QStringLiteral("cancelled");
                result.error = QStringLiteral("operation was cancelled");
                output.insert(requests.at(next).key, result);
                ++next;
                ++completed;
            }
        }
        for (auto it = pending.begin(); it != pending.end(); ++it) {
            if (!it->timedOut && it->timer.elapsed() > timeoutMs) {
                it->timedOut = true;
                it.key()->abort();
            }
        }
        if (completed == requests.size()) {
            loop.quit();
        }
    });

    startMore();
    if (completed < requests.size()) {
        pollTimer.start();
        loop.exec();
        pollTimer.stop();
    }
    return output;
}

HttpResult fetchOne(const QUrl& url, const QJsonObject& network, int timeoutMs,
    const CancelledCallback& cancelled,
    const QList<QPair<QByteArray, QByteArray>>& headers = {},
    const QByteArray& method = QByteArrayLiteral("GET"))
{
    FetchSpec spec;
    spec.key = QStringLiteral("single");
    spec.url = url;
    spec.method = method;
    spec.headers = headers;
    const QHash<QString, HttpResult> results =
        fetchBatch(QVector<FetchSpec>{spec}, network, timeoutMs, cancelled);
    return results.value(spec.key);
}

ProcessOutcome runProcess(const QString& executable, const QStringList& arguments,
    const QString& workingDirectory, int timeoutMs, const CancelledCallback& cancelled)
{
    ProcessOutcome outcome;
    if (isCancelled(cancelled)) {
        outcome.cancelled = true;
        outcome.error = QStringLiteral("cancelled");
        return outcome;
    }
    const QString operationId = QStringLiteral("component-catalog-")
        + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject request{
        {QStringLiteral("operationId"), operationId},
        {QStringLiteral("executable"), executable},
        {QStringLiteral("arguments"), stringArray(arguments)},
        {QStringLiteral("timeoutMs"), timeoutMs},
    };
    if (!workingDirectory.isEmpty()) {
        request.insert(QStringLiteral("workingDirectory"), workingDirectory);
    }

    std::jthread watcher;
    if (cancelled) {
        watcher = std::jthread([cancelled, operationId](std::stop_token stop) {
            while (!stop.stop_requested()) {
                if (cancelled()) {
                    (void)cj::process::cancel(
                        QJsonObject{{QStringLiteral("operationId"), operationId}});
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
            }
        });
    }
    const QJsonObject result = cj::process::run(request);
    if (watcher.joinable()) {
        watcher.request_stop();
    }

    outcome.cancelled = result.value(QStringLiteral("cancelled")).toBool()
        || isCancelled(cancelled);
    outcome.timedOut = result.value(QStringLiteral("timedOut")).toBool();
    outcome.exitCode = result.value(QStringLiteral("exitCode")).toInt(-1);
    outcome.standardOutput = result.value(QStringLiteral("standardOutput")).toString();
    outcome.standardError = result.value(QStringLiteral("standardError")).toString();
    outcome.ok = result.value(QStringLiteral("ok")).toBool() && outcome.exitCode == 0
        && !outcome.cancelled && !outcome.timedOut;
    if (!outcome.ok) {
        if (outcome.cancelled) {
            outcome.error = QStringLiteral("cancelled");
        } else if (outcome.timedOut) {
            outcome.error = QStringLiteral("timeout");
        } else if (result.value(QStringLiteral("message")).isString()) {
            outcome.error = result.value(QStringLiteral("message")).toString();
        } else if (!outcome.standardError.trimmed().isEmpty()) {
            outcome.error = outcome.standardError.trimmed();
        } else {
            outcome.error = QStringLiteral("process failed");
        }
    }
    return outcome;
}

QString resolveNvidiaSmi()
{
    const QString onPath = QStandardPaths::findExecutable(QStringLiteral("nvidia-smi"));
    if (!onPath.isEmpty()) {
        return QDir::cleanPath(onPath);
    }
#if defined(Q_OS_WIN)
    const QString systemRoot = qEnvironmentVariable("SystemRoot");
    if (!systemRoot.isEmpty()) {
        const QString path =
            QDir(systemRoot).filePath(QStringLiteral("System32/nvidia-smi.exe"));
        if (QFileInfo(path).isFile()) {
            return QDir::cleanPath(path);
        }
    }
    const QString programFiles = qEnvironmentVariable("ProgramFiles");
    if (!programFiles.isEmpty()) {
        const QString path = QDir(programFiles)
            .filePath(QStringLiteral("NVIDIA Corporation/NVSMI/nvidia-smi.exe"));
        if (QFileInfo(path).isFile()) {
            return QDir::cleanPath(path);
        }
    }
#endif
    return {};
}

QString unquoteCsv(QString value)
{
    value = value.trimmed();
    if (value.size() >= 2 && value.startsWith(QLatin1Char('"'))
        && value.endsWith(QLatin1Char('"'))) {
        value = value.mid(1, value.size() - 2);
        value.replace(QStringLiteral("\"\""), QStringLiteral("\""));
    }
    return value;
}

bool probeNvidiaComputeCapabilities(const CancelledCallback& cancelled,
    QStringList* names, QStringList* caps, QString* warning)
{
    names->clear();
    caps->clear();
    const QString smi = resolveNvidiaSmi();
    if (smi.isEmpty()) {
        if (warning != nullptr) {
            *warning = QStringLiteral(
                "GPU 计算能力：未找到 nvidia-smi，仅提供 CPU 组合，不按显卡名称猜测架构");
        }
        return false;
    }
    const ProcessOutcome result = runProcess(smi,
        {QStringLiteral("--query-gpu=name,compute_cap"),
            QStringLiteral("--format=csv,noheader")},
        {}, kDefaultProcessTimeoutMs, cancelled);
    if (result.cancelled) {
        if (warning != nullptr) {
            *warning = QStringLiteral("cancelled");
        }
        return false;
    }
    if (!result.ok) {
        if (warning != nullptr) {
            *warning = QStringLiteral("GPU 计算能力探测失败：") + result.error;
        }
        return false;
    }

    QStringList parsedNames;
    QStringList parsedCaps;
    const QStringList rows = result.standardOutput.split(
        QRegularExpression(QStringLiteral("[\\r\\n]+")), Qt::SkipEmptyParts);
    for (const QString& rawRow : rows) {
        const QString row = rawRow.trimmed();
        if (row.isEmpty()) {
            continue;
        }
        const qsizetype comma = row.lastIndexOf(QLatin1Char(','));
        if (comma <= 0) {
            if (warning != nullptr) {
                *warning = QStringLiteral("无法解析 GPU 名称和计算能力");
            }
            return false;
        }
        parsedNames.append(unquoteCsv(row.left(comma)));
        parsedCaps.append(unquoteCsv(row.mid(comma + 1)));
    }
    *names = parsedNames;
    *caps = parsedCaps;
    if (parsedCaps.isEmpty()
        || std::any_of(parsedCaps.cbegin(), parsedCaps.cend(),
            [](const QString& cap) { return !isKnownCapability(cap); })) {
        if (warning != nullptr) {
            *warning = QStringLiteral(
                "GPU 计算能力未知或尚未适配；仅提供 CPU 组合，不按显卡名称猜测架构");
        }
        return false;
    }
    return true;
}

QJsonObject bootstrapCatalog()
{
    const QJsonObject result =
        cj::bootstrap::invoke(QStringLiteral("bootstrap.catalog"), QJsonObject{});
    return result.value(QStringLiteral("ok")).toBool() ? result : QJsonObject{};
}

QJsonObject catalogSuccess(const QString& component, const QJsonArray& options,
    bool fallback = false, const QString& warning = {})
{
    QJsonObject result{
        {QStringLiteral("ok"), true},
        {QStringLiteral("component"), component},
        {QStringLiteral("hasCatalog"), true},
        {QStringLiteral("options"), options},
    };
    if (fallback) {
        result.insert(QStringLiteral("fallback"), true);
    }
    if (!warning.isEmpty()) {
        result.insert(QStringLiteral("warning"), warning);
    }
    return result;
}

QJsonObject catalogFailure(const QString& code, const QString& message, bool retryable)
{
    QJsonObject result = failure(code, message, retryable);
    result.insert(QStringLiteral("hasCatalog"), false);
    return result;
}

QString torchCudaVersion(const QString& channel)
{
    if (channel.compare(QStringLiteral("cpu"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("cpu");
    }
    if (channel.size() >= 3 && channel.startsWith(QStringLiteral("cu"))) {
        const QString digits = channel.mid(2);
        if (!digits.isEmpty()) {
            return digits.left(digits.size() - 1) + QLatin1Char('.')
                + digits.right(1);
        }
    }
    return channel;
}

bool supportsHardware(const TorchCommand& command, const QJsonObject& detection)
{
    if (command.cuda.compare(QStringLiteral("cpu"), Qt::CaseInsensitive) == 0) {
        return true;
    }
    const QVersionNumber driver =
        QVersionNumber::fromString(textValue(detection, QStringLiteral("driverCuda")));
    const QVersionNumber cuda = QVersionNumber::fromString(command.cuda);
    if (driver.isNull() || cuda.isNull() || cuda > driver) {
        return false;
    }
    QStringList caps =
        stringList(property(detection, QStringLiteral("gpuComputeCapabilities")));
    if (caps.isEmpty()) {
        caps = stringList(property(detection, QStringLiteral("caps")));
    }
    if (caps.isEmpty()
        || std::any_of(caps.cbegin(), caps.cend(),
            [](const QString& cap) { return !isKnownCapability(cap); })) {
        return false;
    }
    if (command.packages.isEmpty()
        || !command.packages.first().contains(QStringLiteral("=="))) {
        return false;
    }
    const QString pin = command.packages.first().section(QStringLiteral("=="), 1, 1);
    const QVersionNumber torch = versionOf(pin);
    if (torch.isNull()) {
        return false;
    }
    static const QVersionNumber v12_8(12, 8);
    static const QVersionNumber v11_8(11, 8);
    static const QVersionNumber v11_1(11, 1);
    static const QVersionNumber v11_0(11, 0);
    static const QVersionNumber v10_0(10, 0);
    static const QVersionNumber v13_0(13, 0);
    static const QVersionNumber v2_7(2, 7, 0);
    static const QVersionNumber v2_8(2, 8, 0);
    static const QVersionNumber v2_11(2, 11, 0);
    static const QVersionNumber v7_5(7, 5);
    static const QVersionNumber v7_0(7, 0);

    for (const QString& cap : caps) {
        QVersionNumber minimumCuda(0, 0);
        if (cap == QStringLiteral("10.0") || cap == QStringLiteral("12.0")) {
            minimumCuda = v12_8;
        } else if (cap == QStringLiteral("9.0") || cap == QStringLiteral("8.9")) {
            minimumCuda = v11_8;
        } else if (cap == QStringLiteral("8.6")) {
            minimumCuda = v11_1;
        } else if (cap == QStringLiteral("8.0")) {
            minimumCuda = v11_0;
        } else if (cap == QStringLiteral("7.5")) {
            minimumCuda = v10_0;
        }
        if (cuda < minimumCuda) {
            return false;
        }
        if ((cap == QStringLiteral("10.0") || cap == QStringLiteral("12.0"))
            && torch < v2_7) {
            return false;
        }
        if (cap == QStringLiteral("9.0") && torch < QVersionNumber(2, 0, 0)) {
            return false;
        }
        if (QVersionNumber::fromString(cap) < v7_5 && cuda >= v13_0) {
            return false;
        }
        if (cap == QStringLiteral("7.0") && torch >= v2_11 && cuda >= v12_8) {
            return false;
        }
        if ((cap.startsWith(QLatin1Char('5')) || cap.startsWith(QLatin1Char('6')))
            && torch >= v2_8 && cuda >= v12_8) {
            return false;
        }
    }
    return true;
}

QStringList parseTorchPackages(const QString& line)
{
    static const QRegularExpression packagePattern(
        QStringLiteral("(?:^|\\s)(torch|torchvision|torchaudio)==([0-9]+\\.[0-9]+\\.[0-9]+(?:\\+(?:cpu|cu[0-9]{2,3}))?)(?=\\s|$)"));
    QHash<QString, QString> found;
    auto matches = packagePattern.globalMatch(line);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        found.insert(match.captured(1), match.captured(2));
    }
    if (found.size() != 3 || !found.contains(QStringLiteral("torch"))
        || !found.contains(QStringLiteral("torchvision"))
        || !found.contains(QStringLiteral("torchaudio"))) {
        return {};
    }
    return {QStringLiteral("torch==") + found.value(QStringLiteral("torch")),
        QStringLiteral("torchvision==") + found.value(QStringLiteral("torchvision")),
        QStringLiteral("torchaudio==") + found.value(QStringLiteral("torchaudio"))};
}

QVector<TorchCommand> parseTorchCommands(const QString& html, bool* recognized)
{
    *recognized = false;
    QVector<TorchCommand> commands;
    QSet<QString> seen;
    QString section;
    static const QRegularExpression tokenPattern(
        QStringLiteral("<h[1-6]\\b[^>]*>.*?</h[1-6]>|<pre\\b[^>]*>.*?</pre>"),
        QRegularExpression::DotMatchesEverythingOption | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression sectionPattern(
        QStringLiteral("OSX|macOS|Linux only"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression pipLinePattern(
        QStringLiteral("^(?:pip|pip3) install "));
    static const QRegularExpression indexPattern(
        QStringLiteral("(?:^|\\s)--index-url\\s+(https://download\\.pytorch\\.org/whl/(cpu|cu[0-9]{2,3}))/?(?:\\s|$)"));
    auto tokens = tokenPattern.globalMatch(html);
    while (tokens.hasNext()) {
        const QString token = tokens.next().captured(0);
        if (!token.startsWith(QStringLiteral("<pre"), Qt::CaseInsensitive)) {
            section = stripHtml(token).trimmed();
            continue;
        }
        const QString text = stripHtml(token);
        if (text.contains(QStringLiteral("pip install torch=="))
            || text.contains(QStringLiteral("pip3 install torch=="))) {
            *recognized = true;
        }
        if (sectionPattern.match(section).hasMatch()) {
            continue;
        }
        bool linuxOnly = false;
        for (const QString& raw : text.split(QLatin1Char('\n'))) {
            const QString line = raw.trimmed();
            if (line.startsWith(QLatin1Char('#'))) {
                linuxOnly = line.contains(QStringLiteral("Linux only"),
                    Qt::CaseInsensitive);
                continue;
            }
            if (linuxOnly || !pipLinePattern.match(line).hasMatch()) {
                continue;
            }
            const QRegularExpressionMatch index = indexPattern.match(line);
            if (!index.hasMatch()) {
                continue;
            }
            const QStringList packages = parseTorchPackages(line);
            if (packages.isEmpty()) {
                continue;
            }
            const QString channel = index.captured(2);
            const QString cuda = torchCudaVersion(channel);
            const QString indexUrl = index.captured(1);
            const QString key = packages.join(QLatin1Char(' ')) + QLatin1Char('|') + indexUrl;
            if (seen.contains(key)) {
                continue;
            }
            seen.insert(key);
            commands.append(TorchCommand{packages, indexUrl, cuda});
        }
    }
    return commands;
}

QString torchWheelVersion(const QString& page, const QString& package,
    const QString& requested, const QString& channel, const QString& pythonTag)
{
    static const QRegularExpression anchorPattern(
        QStringLiteral("href\\s*=\\s*[\"']([^\"']+)[\"']"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression wheelPattern(
        QStringLiteral("^") + QRegularExpression::escape(package)
            + QStringLiteral("-(\\d+\\.\\d+\\.\\d+(?:\\+(?:cpu|cu[0-9]{2,3}))?)-")
            + QRegularExpression::escape(pythonTag) + QLatin1Char('-')
            + QRegularExpression::escape(pythonTag)
            + QStringLiteral("-win_amd64\\.whl$"),
        QRegularExpression::CaseInsensitiveOption);

    QStringList found;
    auto anchors = anchorPattern.globalMatch(page);
    while (anchors.hasNext()) {
        const QString href = decodeHtml(anchors.next().captured(1));
        const QUrl wheel =
            QUrl(QStringLiteral("https://download.pytorch.org/whl/")).resolved(QUrl(href));
        if (!wheel.isRelative() && wheel.host() != QStringLiteral("download.pytorch.org")
            && wheel.host() != QStringLiteral("download-r2.pytorch.org")) {
            continue;
        }
        QString pathPart = href.section(QLatin1Char('#'), 0, 0)
                               .section(QLatin1Char('?'), 0, 0);
        const QString filename = QUrl::fromPercentEncoding(
            pathPart.section(QLatin1Char('/'), -1).toUtf8());
        const QRegularExpressionMatch match = wheelPattern.match(filename);
        if (!match.hasMatch()) {
            continue;
        }
        const QString version = match.captured(1);
        const bool compatible = requested.contains(QLatin1Char('+'))
            ? version == requested
            : (version == requested
                || version == requested + QLatin1Char('+') + channel);
        if (compatible) {
            found.append(version);
        }
    }
    if (found.isEmpty()) {
        return {};
    }
    found.removeDuplicates();
    const QString exact = requested.contains(QLatin1Char('+'))
        ? requested : requested + QLatin1Char('+') + channel;
    if (found.contains(exact)) {
        return exact;
    }
    if (found.contains(requested)) {
        return requested;
    }
    std::sort(found.begin(), found.end(), [](const QString& left, const QString& right) {
        const bool leftPlus = left.contains(QLatin1Char('+'));
        const bool rightPlus = right.contains(QLatin1Char('+'));
        if (leftPlus != rightPlus) {
            return leftPlus;
        }
        return versionOf(left) > versionOf(right);
    });
    return found.first();
}

QString mirrorTorchUrl(const QString& officialUrl, bool* valid)
{
    *valid = false;
    const QUrl url(officialUrl);
    if (!url.isValid() || url.scheme() != QStringLiteral("https")
        || url.host() != QStringLiteral("download.pytorch.org")
        || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment()) {
        return {};
    }
    static const QRegularExpression pattern(
        QStringLiteral("^/whl/(cpu|cu[0-9]{2,3})/[A-Za-z0-9_.+-]+/?$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = pattern.match(url.path());
    if (!match.hasMatch()) {
        return {};
    }
    *valid = true;
    return kMirrorTorchPage + match.captured(1) + QLatin1Char('/');
}

QJsonObject bootstrapPythonFallback(const QJsonObject& request, const QString& reason)
{
    const QJsonObject catalog = bootstrapCatalog();
    const QJsonObject python = catalog.value(QStringLiteral("python")).toObject();
    const QString version = python.value(QStringLiteral("version")).toString();
    const QString url = python.value(QStringLiteral("url")).toString();
    const QString sha256 = python.value(QStringLiteral("sha256")).toString();
    static const QRegularExpression versionPattern(QStringLiteral("^3\\.(10|11|12|13)\\.\\d+$"));
    const QUrl parsed(url);
    const bool valid = versionPattern.match(version).hasMatch()
        && version == QStringLiteral("3.13.11")
        && parsed.isValid() && parsed.scheme() == QStringLiteral("https")
        && parsed.host() == QStringLiteral("www.python.org") && validSha256(sha256);
    if (!valid) {
        return catalogFailure(QStringLiteral("catalog_unavailable"),
            QStringLiteral("NuGet 官方清单加载失败且 bootstrap Python 回退不可用：") + reason,
            true);
    }
    QJsonArray options;
    options.append(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("python-") + version},
        {QStringLiteral("version"), version},
        {QStringLiteral("detail"),
         QStringLiteral("bootstrap.catalog 官方固定发行包（断网回退）；使用 bootstrap.tools.ensurePython 安装到启动器私有工具目录；适配范围 3.10–3.13，激活前必须验收 venv/ensurepip 与依赖")},
        {QStringLiteral("source"), QStringLiteral("bootstrap.catalog")},
        {QStringLiteral("downloadUrl"), url},
        {QStringLiteral("sha256"), sha256.toLower()},
        {QStringLiteral("pythonTag"),
         QStringLiteral("cp3") + QString::number(versionOf(version).minorVersion())},
    });
    QJsonObject result = catalogSuccess(QStringLiteral("python"), options, true, reason);
    if (!request.isEmpty()) {
        result.insert(QStringLiteral("bootstrapFallback"), true);
    }
    return result;
}

QJsonObject bootstrapGitFallback(const QJsonObject& request, const QString& reason)
{
    const QJsonObject catalog = bootstrapCatalog();
    const QJsonObject git = catalog.value(QStringLiteral("git")).toObject();
    const QString version = git.value(QStringLiteral("version")).toString();
    const QString urlText = git.value(QStringLiteral("url")).toString();
    const QString sha256 = git.value(QStringLiteral("sha256")).toString();
    static const QRegularExpression versionPattern(
        QStringLiteral("^\\d+\\.\\d+\\.\\d+(?:\\.windows\\.\\d+)?$"));
    static const QRegularExpression assetPattern(
        QStringLiteral("^MinGit-\\d+\\.\\d+\\.\\d+(?:\\.\\d+)?-64-bit\\.zip$"));
    const QUrl url(urlText);
    const QString fileName = QUrl::fromPercentEncoding(url.fileName().toUtf8());
    const bool valid = versionPattern.match(version).hasMatch() && validSha256(sha256)
        && url.isValid() && url.scheme() == QStringLiteral("https")
        && url.host() == QStringLiteral("github.com") && url.userInfo().isEmpty()
        && !url.hasQuery() && !url.hasFragment()
        && url.path() == QStringLiteral("/git-for-windows/git/releases/download/v")
                + version + QLatin1Char('/') + fileName
        && assetPattern.match(fileName).hasMatch();
    if (!valid) {
        return catalogFailure(QStringLiteral("catalog_unavailable"),
            QStringLiteral("Git 官方目录加载失败且 bootstrap Git 回退不可用：") + reason,
            true);
    }
    QJsonArray options;
    options.append(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("git-") + version},
        {QStringLiteral("version"), version},
        {QStringLiteral("detail"),
         QStringLiteral("bootstrap.catalog 官方固定 MinGit win-x64 回退包；仅供启动器私有工具目录")},
        {QStringLiteral("source"), QStringLiteral("bootstrap.catalog")},
        {QStringLiteral("downloadUrl"), urlText},
        {QStringLiteral("sha256"), sha256.toLower()},
    });
    QJsonObject result = catalogSuccess(QStringLiteral("git"), options, true, reason);
    if (!request.isEmpty()) {
        result.insert(QStringLiteral("bootstrapFallback"), true);
    }
    return result;
}

QJsonObject bootstrapTorchFallback(const QJsonObject& detection, const QString& pythonTag,
    const QString& reason)
{
    const QJsonObject catalog = bootstrapCatalog();
    const QJsonObject torch = catalog.value(QStringLiteral("torch")).toObject();
    const QStringList packages = stringList(torch.value(QStringLiteral("packages")));
    const QString indexUrl = torch.value(QStringLiteral("indexUrl")).toString();
    const QString expectedCuda = torch.value(QStringLiteral("expectedCuda")).toString();
    const QUrl index(indexUrl);
    static const QRegularExpression indexPattern(
        QStringLiteral("^/whl/(cpu|cu[0-9]{2,3})/?$"));
    const QRegularExpressionMatch indexMatch = indexPattern.match(index.path());
    bool valid = packages.size() == 3 && index.isValid()
        && index.scheme() == QStringLiteral("https")
        && index.host() == QStringLiteral("download.pytorch.org")
        && index.userInfo().isEmpty() && !index.hasQuery() && !index.hasFragment()
        && indexMatch.hasMatch();
    if (valid) {
        QSet<QString> names;
        static const QRegularExpression pinPattern(
            QStringLiteral("^(torch|torchvision|torchaudio)==([A-Za-z0-9][A-Za-z0-9.!+_-]*)$"));
        for (const QString& pin : packages) {
            const QRegularExpressionMatch match = pinPattern.match(pin);
            if (!match.hasMatch()) {
                valid = false;
                break;
            }
            names.insert(match.captured(1));
        }
        valid = valid && names.size() == 3;
    }
    if (!valid) {
        return catalogFailure(QStringLiteral("catalog_unavailable"),
            QStringLiteral("PyTorch 官方目录加载失败且 bootstrap 回退不可用：") + reason,
            true);
    }
    const QString channel = indexMatch.captured(1);
    const QString cuda = expectedCuda.isEmpty() ? torchCudaVersion(channel) : expectedCuda;
    const TorchCommand command{packages, indexUrl, cuda};
    if (!supportsHardware(command, detection)) {
        return catalogFailure(QStringLiteral("catalog_unavailable"),
            QStringLiteral("PyTorch 官方目录加载失败；bootstrap 固定组合不满足当前驱动/GPU 条件：")
                + reason,
            true);
    }
    const QString version = packages.first().section(QStringLiteral("=="), 1, 1);
    const QString detail = packages.join(QStringLiteral(" / "))
        + QStringLiteral("；bootstrap.catalog 固定回退组合；安装后由 PyTorch 三包导入、CUDA 运行时与 GPU 张量校验；")
        + (cuda == QStringLiteral("cpu") ? QStringLiteral("CPU")
                                         : QStringLiteral("PyTorch 配套 CUDA ") + cuda);
    QJsonArray options;
    options.append(QJsonObject{
        {QStringLiteral("id"),
         QStringLiteral("torch-") + version + QLatin1Char('-') + pythonTag + QLatin1Char('-') + cuda},
        {QStringLiteral("version"), version},
        {QStringLiteral("detail"), detail},
        {QStringLiteral("source"), QStringLiteral("bootstrap.catalog")},
        {QStringLiteral("packages"), stringArray(packages)},
        {QStringLiteral("indexUrl"), indexUrl},
        {QStringLiteral("cuda"), cuda},
        {QStringLiteral("pythonTag"), pythonTag},
    });
    QJsonObject result = catalogSuccess(QStringLiteral("torch"), options, true, reason);
    result.insert(QStringLiteral("bootstrapFallback"), true);
    return result;
}

QJsonObject pythonOptionsResponse(const QJsonObject& detection,
    const QJsonObject& request, const QJsonObject& network, int timeoutMs,
    const CancelledCallback& cancelled, const ProgressCallback& progress)
{
    if (!isWindowsX64(textValue(detection, QStringLiteral("platform")))) {
        return catalogSuccess(QStringLiteral("python"), QJsonArray{});
    }
    emitProgress(progress, QStringLiteral("catalog"),
        QStringLiteral("正在读取官方 NuGet Python 版本清单"));
    const HttpResult index = fetchOne(QUrl(kNugetBase + QStringLiteral("index.json")),
        network, timeoutMs, cancelled);
    if (index.cancelled) {
        return catalogFailure(QStringLiteral("cancelled"),
            QStringLiteral("Python 目录刷新已取消"), false);
    }
    if (!index.ok) {
        if (index.fallbackEligible) {
            return bootstrapPythonFallback(request, index.error);
        }
        return catalogFailure(index.code.isEmpty() ? QStringLiteral("catalog_failed") : index.code,
            index.error, false);
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(index.body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return catalogFailure(QStringLiteral("invalid_data"),
            QStringLiteral("官方 NuGet Python 目录响应格式错误"), false);
    }
    const QJsonValue versionsValue = document.object().value(QStringLiteral("versions"));
    if (!versionsValue.isArray()) {
        return catalogFailure(QStringLiteral("invalid_data"),
            QStringLiteral("官方 NuGet Python 目录缺少 versions"), false);
    }
    static const QRegularExpression versionPattern(
        QStringLiteral("^3\\.(10|11|12|13)\\.\\d+$"));
    QStringList versions;
    for (const QJsonValue& item : versionsValue.toArray()) {
        if (!item.isString()) {
            continue;
        }
        const QString version = item.toString();
        if (versionPattern.match(version).hasMatch()) {
            versions.append(version);
        }
    }
    versions.removeDuplicates();
    std::sort(versions.begin(), versions.end(), [](const QString& left, const QString& right) {
        return versionOf(left) > versionOf(right);
    });
    if (versions.isEmpty()) {
        return catalogSuccess(QStringLiteral("python"), QJsonArray{});
    }

    QVector<FetchSpec> heads;
    heads.reserve(versions.size());
    for (const QString& version : versions) {
        FetchSpec spec;
        spec.key = version;
        spec.url = QUrl(kNugetBase + version + QStringLiteral("/python.") + version
            + QStringLiteral(".nupkg"));
        spec.method = QByteArrayLiteral("HEAD");
        heads.append(spec);
    }
    emitProgress(progress, QStringLiteral("verify"),
        QStringLiteral("正在核验官方 NuGet Python 摘要"));
    const QHash<QString, HttpResult> results =
        fetchBatch(heads, network, timeoutMs, cancelled);
    QJsonArray options;
    for (const QString& version : versions) {
        const HttpResult result = results.value(version);
        if (result.cancelled) {
            return catalogFailure(QStringLiteral("cancelled"),
                QStringLiteral("Python 目录刷新已取消"), false);
        }
        if (!result.ok) {
            if (result.status == 404) {
                continue;
            }
            if (result.fallbackEligible) {
                return bootstrapPythonFallback(request, result.error);
            }
            return catalogFailure(result.code.isEmpty()
                    ? QStringLiteral("catalog_failed") : result.code,
                result.error, false);
        }
        const QByteArray hashBytes = result.headers.value("x-ms-meta-sha512").trimmed();
        const QByteArray decoded = QByteArray::fromBase64(
            hashBytes, QByteArray::AbortOnBase64DecodingErrors);
        if (hashBytes.isEmpty() || decoded.size() != 64) {
            return catalogFailure(QStringLiteral("integrity"),
                QStringLiteral("官方 NuGet 未提供有效 SHA-512：") + version, false);
        }
        const QString url = kNugetBase + version + QStringLiteral("/python.") + version
            + QStringLiteral(".nupkg");
        options.append(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("python-") + version},
            {QStringLiteral("version"), version},
            {QStringLiteral("detail"),
             QStringLiteral("官方 NuGet win-x64 私有 CI 发行包；解压 tools/python.exe；适配范围 3.10–3.13，激活前必须验收 venv/ensurepip 与依赖")},
            {QStringLiteral("source"), kNugetBase + QStringLiteral("index.json")},
            {QStringLiteral("downloadUrl"), url},
            {QStringLiteral("sha512"), QString::fromLatin1(hashBytes)},
            {QStringLiteral("pythonTag"),
             QStringLiteral("cp3") + QString::number(versionOf(version).minorVersion())},
        });
    }
    return catalogSuccess(QStringLiteral("python"), options);
}

QJsonArray parseGitApiPage(const QByteArray& body, const QString& pageUrl,
    bool* valid, QString* error)
{
    *valid = false;
    QJsonArray options;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isArray()) {
        *error = QStringLiteral("GitHub releases 响应格式错误");
        return options;
    }
    static const QRegularExpression tagPattern(
        QStringLiteral("^v\\d+\\.\\d+\\.\\d+\\.windows\\.\\d+$"));
    static const QRegularExpression assetPattern(
        QStringLiteral("^MinGit-\\d+\\.\\d+\\.\\d+(?:\\.\\d+)?-64-bit\\.zip$"));
    static const QRegularExpression digestPattern(
        QStringLiteral("^sha256:([a-fA-F0-9]{64})$"));
    for (const QJsonValue& releaseValue : document.array()) {
        if (!releaseValue.isObject()) {
            *error = QStringLiteral("GitHub releases 条目格式错误");
            return {};
        }
        const QJsonObject release = releaseValue.toObject();
        if (release.value(QStringLiteral("draft")).toBool()
            || release.value(QStringLiteral("prerelease")).toBool()) {
            continue;
        }
        const QString tag = release.value(QStringLiteral("tag_name")).toString();
        if (!tagPattern.match(tag).hasMatch()) {
            continue;
        }
        const QString bodyText = release.value(QStringLiteral("body")).toString();
        const QJsonValue assetsValue = release.value(QStringLiteral("assets"));
        if (!assetsValue.isArray()) {
            continue;
        }
        for (const QJsonValue& assetValue : assetsValue.toArray()) {
            const QJsonObject asset = assetValue.toObject();
            const QString name = asset.value(QStringLiteral("name")).toString();
            if (!assetPattern.match(name).hasMatch()) {
                continue;
            }
            const QString urlText =
                asset.value(QStringLiteral("browser_download_url")).toString();
            const QUrl url(urlText);
            const QString fileName =
                QUrl::fromPercentEncoding(url.fileName().toUtf8());
            if (!url.isValid() || url.scheme() != QStringLiteral("https")
                || url.host() != QStringLiteral("github.com") || !url.userInfo().isEmpty()
                || url.path() != QStringLiteral("/git-for-windows/git/releases/download/")
                        + tag + QLatin1Char('/') + fileName
                || fileName != name) {
                *error = QStringLiteral("MinGit 下载地址不属于官方发行");
                return {};
            }
            QString digestHash;
            const QJsonValue digestValue = asset.value(QStringLiteral("digest"));
            if (digestValue.isString() && !digestValue.toString().isEmpty()) {
                const QRegularExpressionMatch match =
                    digestPattern.match(digestValue.toString());
                if (!match.hasMatch()) {
                    *error = QStringLiteral("GitHub 附件摘要格式错误：") + name;
                    return {};
                }
                digestHash = match.captured(1);
            }
            const QString bodyHash = releaseBodyHash(bodyText, name);
            if (!digestHash.isEmpty() && !bodyHash.isEmpty()
                && digestHash.compare(bodyHash, Qt::CaseInsensitive) != 0) {
                *error = QStringLiteral("GitHub API 与 release 校验值冲突：") + name;
                return {};
            }
            const QString hash = digestHash.isEmpty() ? bodyHash : digestHash;
            if (hash.isEmpty()) {
                continue;
            }
            options.append(QJsonObject{
                {QStringLiteral("id"), QStringLiteral("git-") + tag.mid(1)},
                {QStringLiteral("version"), tag.mid(1)},
                {QStringLiteral("detail"),
                 QStringLiteral("官方 MinGit win-x64；仅供启动器私有工具目录")},
                {QStringLiteral("source"), pageUrl},
                {QStringLiteral("downloadUrl"), urlText},
                {QStringLiteral("sha256"), hash.toLower()},
            });
        }
    }
    *valid = true;
    return options;
}

QJsonArray dedupeGitOptions(const QJsonArray& first, const QJsonArray& second,
    const QString& note)
{
    QHash<QString, QJsonObject> byId;
    QStringList order;
    const auto append = [&](const QJsonArray& values, const QString& suffix) {
        for (const QJsonValue& value : values) {
            QJsonObject object = value.toObject();
            const QString id = object.value(QStringLiteral("id")).toString();
            if (id.isEmpty()) {
                continue;
            }
            if (!suffix.isEmpty()) {
                object.insert(QStringLiteral("detail"),
                    object.value(QStringLiteral("detail")).toString() + suffix);
            }
            if (!byId.contains(id)) {
                order.append(id);
            }
            byId.insert(id, object);
        }
    };
    append(first, {});
    append(second, note);
    std::sort(order.begin(), order.end(), [&](const QString& left, const QString& right) {
        const auto versionKey = [](const QString& version) {
            QString normalized = version;
            normalized.replace(QStringLiteral(".windows."), QStringLiteral("."));
            return QVersionNumber::fromString(normalized);
        };
        return versionKey(left.mid(4)) > versionKey(right.mid(4));
    });
    QJsonArray result;
    for (const QString& id : order) {
        result.append(byId.value(id));
    }
    return result;
}

QJsonObject gitAtomOptionsResponse(const QString& reason, const QJsonObject& network,
    int timeoutMs, const CancelledCallback& cancelled, const ProgressCallback& progress)
{
    emitProgress(progress, QStringLiteral("catalog"),
        QStringLiteral("GitHub API 限流，读取官网 Atom 回退目录"));
    const HttpResult feed = fetchOne(QUrl(kGitAtom), network, timeoutMs, cancelled);
    if (feed.cancelled) {
        return catalogFailure(QStringLiteral("cancelled"),
            QStringLiteral("Git 目录刷新已取消"), false);
    }
    if (!feed.ok) {
        return catalogFailure(feed.fallbackEligible ? QStringLiteral("network")
                                                    : (feed.code.isEmpty()
                                                            ? QStringLiteral("catalog_failed")
                                                            : feed.code),
            feed.error, feed.fallbackEligible);
    }
    const QString feedText = QString::fromUtf8(feed.body);
    if (!feedText.contains(QStringLiteral("<feed"), Qt::CaseInsensitive)
        || (!feedText.contains(QStringLiteral("http://www.w3.org/2005/Atom"))
            && !feedText.contains(QStringLiteral("<entry"), Qt::CaseInsensitive))) {
        return catalogFailure(QStringLiteral("invalid_data"),
            QStringLiteral("GitHub Atom 响应格式错误"), false);
    }
    static const QRegularExpression tagPattern(
        QStringLiteral("href\\s*=\\s*[\"']https://github\\.com/git-for-windows/git/releases/tag/(v\\d+\\.\\d+\\.\\d+\\.windows\\.\\d+)[\"']"),
        QRegularExpression::CaseInsensitiveOption);
    QStringList tags;
    auto matches = tagPattern.globalMatch(feedText);
    while (matches.hasNext() && tags.size() < 12) {
        const QString tag = matches.next().captured(1);
        if (!tags.contains(tag)) {
            tags.append(tag);
        }
    }
    if (tags.isEmpty()) {
        return catalogSuccess(QStringLiteral("git"), QJsonArray{});
    }

    QVector<FetchSpec> specs;
    for (const QString& tag : tags) {
        FetchSpec tagSpec;
        tagSpec.key = QStringLiteral("tag:") + tag;
        tagSpec.url = QUrl(kGitReleasePrefix + QStringLiteral("tag/") + tag);
        specs.append(tagSpec);
        FetchSpec assetsSpec;
        assetsSpec.key = QStringLiteral("assets:") + tag;
        assetsSpec.url = QUrl(kGitReleasePrefix + QStringLiteral("expanded_assets/") + tag);
        specs.append(assetsSpec);
    }
    const QHash<QString, HttpResult> results =
        fetchBatch(specs, network, timeoutMs, cancelled);
    static const QRegularExpression linkPattern(
        QStringLiteral("href\\s*=\\s*[\"']([^\"']+)[\"']"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression assetPattern(
        QStringLiteral("^MinGit-\\d+\\.\\d+\\.\\d+(?:\\.\\d+)?-64-bit\\.zip$"));
    static const QRegularExpression clipboardPattern(
        QStringLiteral("<clipboard-copy\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression labelPattern(
        QStringLiteral("aria-label\\s*=\\s*[\"']([^\"']*)[\"']"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression valuePattern(
        QStringLiteral("\\bvalue\\s*=\\s*[\"']sha256:([a-fA-F0-9]{64})[\"']"),
        QRegularExpression::CaseInsensitiveOption);

    QJsonArray options;
    for (const QString& tag : tags) {
        const HttpResult tagPage = results.value(QStringLiteral("tag:") + tag);
        const HttpResult assetsPage = results.value(QStringLiteral("assets:") + tag);
        if (tagPage.cancelled || assetsPage.cancelled) {
            return catalogFailure(QStringLiteral("cancelled"),
                QStringLiteral("Git 目录刷新已取消"), false);
        }
        if (!tagPage.ok || !assetsPage.ok) {
            const HttpResult failed = !tagPage.ok ? tagPage : assetsPage;
            return catalogFailure(failed.fallbackEligible ? QStringLiteral("network")
                                                          : (failed.code.isEmpty()
                                                                  ? QStringLiteral("catalog_failed")
                                                                  : failed.code),
                failed.error, failed.fallbackEligible);
        }
        const QString assetsText = QString::fromUtf8(assetsPage.body);
        if (!QRegularExpression(QStringLiteral("<a\\b|<ul\\b"),
                QRegularExpression::CaseInsensitiveOption)
                 .match(assetsText)
                 .hasMatch()) {
            return catalogFailure(QStringLiteral("invalid_data"),
                QStringLiteral("GitHub expanded_assets 格式错误"), false);
        }
        const QString tagText = QString::fromUtf8(tagPage.body);
        const QString releaseUrl = kGitReleasePrefix + QStringLiteral("tag/") + tag;
        auto links = linkPattern.globalMatch(assetsText);
        while (links.hasNext()) {
            const QString href = decodeHtml(links.next().captured(1));
            const QUrl download =
                QUrl(QStringLiteral("https://github.com")).resolved(QUrl(href));
            if (!download.isValid() || download.scheme() != QStringLiteral("https")
                || download.host() != QStringLiteral("github.com")
                || !download.userInfo().isEmpty()) {
                continue;
            }
            const QString fileName =
                QUrl::fromPercentEncoding(download.fileName().toUtf8());
            if (!assetPattern.match(fileName).hasMatch()) {
                continue;
            }
            if (download.path() != QStringLiteral("/git-for-windows/git/releases/download/")
                    + tag + QLatin1Char('/') + fileName) {
                continue;
            }
            const QString hash = releaseBodyHash(tagText, fileName);
            if (hash.isEmpty()) {
                continue;
            }
            auto copies = clipboardPattern.globalMatch(assetsText);
            while (copies.hasNext()) {
                const QString copy = copies.next().captured(0);
                const QRegularExpressionMatch label = labelPattern.match(copy);
                if (!label.hasMatch()
                    || decodeHtml(label.captured(1))
                        != QStringLiteral("Copy to clipboard digest for ") + fileName) {
                    continue;
                }
                const QRegularExpressionMatch digest = valuePattern.match(copy);
                if (digest.hasMatch()
                    && digest.captured(1).compare(hash, Qt::CaseInsensitive) != 0) {
                    return catalogFailure(QStringLiteral("invalid_data"),
                        QStringLiteral("GitHub 附件与 release 校验值冲突：") + fileName,
                        false);
                }
            }
            options.append(QJsonObject{
                {QStringLiteral("id"), QStringLiteral("git-") + tag.mid(1)},
                {QStringLiteral("version"), tag.mid(1)},
                {QStringLiteral("detail"),
                 QStringLiteral("官方 MinGit win-x64；官网校验表与附件链接核验；目录有限（Atom）")},
                {QStringLiteral("source"), releaseUrl},
                {QStringLiteral("downloadUrl"), download.toString(QUrl::FullyEncoded)},
                {QStringLiteral("sha256"), hash.toLower()},
            });
        }
    }
    QJsonObject result = catalogSuccess(QStringLiteral("git"),
        dedupeGitOptions(options, {}, {}), true, reason);
    return result;
}

QJsonObject gitOptionsResponse(const QJsonObject& detection, const QJsonObject& request,
    const QJsonObject& network, int timeoutMs, const CancelledCallback& cancelled,
    const ProgressCallback& progress)
{
    if (!isWindowsX64(textValue(detection, QStringLiteral("platform")))) {
        return catalogSuccess(QStringLiteral("git"), QJsonArray{});
    }
    QJsonArray options;
    for (int page = 1; page <= 10; ++page) {
        if (isCancelled(cancelled)) {
            return catalogFailure(QStringLiteral("cancelled"),
                QStringLiteral("Git 目录刷新已取消"), false);
        }
        emitProgress(progress, QStringLiteral("catalog"),
            QStringLiteral("正在读取 Git for Windows 官方发布目录（第 %1 页）").arg(page));
        const QString url = kGitApiBase
            + QStringLiteral("?per_page=20&page=") + QString::number(page);
        const HttpResult response = fetchOne(QUrl(url), network, timeoutMs, cancelled,
            {{QByteArrayLiteral("Accept"), QByteArrayLiteral("application/vnd.github+json")}});
        if (response.cancelled) {
            return catalogFailure(QStringLiteral("cancelled"),
                QStringLiteral("Git 目录刷新已取消"), false);
        }
        if (!response.ok) {
            if (response.status == 403 || response.status == 429) {
                const QJsonObject atom = gitAtomOptionsResponse(response.error, network,
                    timeoutMs, cancelled, progress);
                if (atom.value(QStringLiteral("ok")).toBool()) {
                    const QJsonArray atomOptions =
                        atom.value(QStringLiteral("options")).toArray();
                    const QJsonArray combined = dedupeGitOptions(options, atomOptions,
                        QStringLiteral("；API 限流，官网 Atom 回退目录有限，仅含已核验标签"));
                    QJsonObject result = catalogSuccess(QStringLiteral("git"), combined,
                        true, response.error);
                    result.insert(QStringLiteral("warning"),
                        QStringLiteral("GitHub API 限流，已使用官网 Atom 回退目录（有限）"));
                    return result;
                }
                if (!options.isEmpty()) {
                    QJsonObject result = catalogSuccess(QStringLiteral("git"), options,
                        true, response.error);
                    result.insert(QStringLiteral("warning"),
                        QStringLiteral("目录有限：API 限流，网页回退失败（%1），保留此前已核验版本")
                            .arg(atom.value(QStringLiteral("message")).toString()));
                    return result;
                }
                return bootstrapGitFallback(request, response.error);
            }
            if (response.fallbackEligible) {
                return bootstrapGitFallback(request, response.error);
            }
            return catalogFailure(response.code.isEmpty()
                    ? QStringLiteral("catalog_failed") : response.code,
                response.error, false);
        }
        bool valid = false;
        QString parseError;
        const QJsonArray pageOptions =
            parseGitApiPage(response.body, url, &valid, &parseError);
        if (!valid) {
            return catalogFailure(QStringLiteral("invalid_data"), parseError, false);
        }
        for (const QJsonValue& value : pageOptions) {
            options.append(value);
        }
        QJsonParseError rawError;
        const QJsonDocument raw = QJsonDocument::fromJson(response.body, &rawError);
        if (rawError.error == QJsonParseError::NoError && raw.isArray()
            && raw.array().size() < 20) {
            break;
        }
    }
    return catalogSuccess(QStringLiteral("git"), dedupeGitOptions(options, {}, {}));
}

QJsonObject torchOptionsResponse(const QJsonObject& detection, const QJsonObject& request,
    const QJsonObject& network, int timeoutMs, const CancelledCallback& cancelled,
    const ProgressCallback& progress)
{
    if (!isWindowsX64(textValue(detection, QStringLiteral("platform")))) {
        return catalogSuccess(QStringLiteral("torch"), QJsonArray{});
    }
    QString pythonTag = textValue(detection, QStringLiteral("pythonTag"));
    if (pythonTag.isEmpty()) {
        pythonTag = textValue(detection, QStringLiteral("python_tag"));
    }
    static const QRegularExpression pythonTagPattern(
        QStringLiteral("^cp3(10|11|12|13)$"));
    if (!pythonTagPattern.match(pythonTag).hasMatch()) {
        return catalogSuccess(QStringLiteral("torch"), QJsonArray{});
    }

    emitProgress(progress, QStringLiteral("catalog"),
        QStringLiteral("正在读取 PyTorch 官方历史版本目录"));
    const HttpResult page = fetchOne(QUrl(kTorchPage), network, timeoutMs, cancelled);
    if (page.cancelled) {
        return catalogFailure(QStringLiteral("cancelled"),
            QStringLiteral("PyTorch 目录刷新已取消"), false);
    }
    if (!page.ok) {
        if (page.fallbackEligible) {
            return bootstrapTorchFallback(detection, pythonTag, page.error);
        }
        return catalogFailure(page.code.isEmpty()
                ? QStringLiteral("catalog_failed") : page.code,
            page.error, false);
    }

    bool recognized = false;
    const QVector<TorchCommand> commands =
        parseTorchCommands(QString::fromUtf8(page.body), &recognized);
    if (!recognized) {
        return catalogFailure(QStringLiteral("invalid_data"),
            QStringLiteral("PyTorch 官方页面缺少可识别的 pip 安装指令，不能覆盖已有目录缓存"),
            false);
    }
    QVector<TorchCommand> candidates;
    for (const TorchCommand& command : commands) {
        if (supportsHardware(command, detection)) {
            candidates.append(command);
        }
    }
    if (candidates.isEmpty()) {
        return catalogSuccess(QStringLiteral("torch"), QJsonArray{});
    }

    QSet<QString> uniqueIndexes;
    QVector<FetchSpec> indexSpecs;
    for (const TorchCommand& command : candidates) {
        for (const QString& pin : command.packages) {
            const QString name = pin.section(QStringLiteral("=="), 0, 0);
            const QString index = command.indexUrl + QLatin1Char('/') + name
                + QLatin1Char('/');
            if (!uniqueIndexes.contains(index)) {
                uniqueIndexes.insert(index);
                FetchSpec spec;
                spec.key = index;
                spec.url = QUrl(index);
                indexSpecs.append(spec);
            }
        }
    }
    emitProgress(progress, QStringLiteral("verify"),
        QStringLiteral("正在核验 PyTorch 官方 wheel 索引"));
    QHash<QString, HttpResult> indexResults =
        fetchBatch(indexSpecs, network, timeoutMs, cancelled);

    QVector<FetchSpec> mirrorSpecs;
    QHash<QString, QString> mirrorForKey;
    QSet<QString> uniqueMirrors;
    for (const FetchSpec& spec : indexSpecs) {
        const HttpResult result = indexResults.value(spec.key);
        if (result.cancelled) {
            return catalogFailure(QStringLiteral("cancelled"),
                QStringLiteral("PyTorch 目录刷新已取消"), false);
        }
        if (result.ok) {
            continue;
        }
        bool validMirror = false;
        const QString mirror = mirrorTorchUrl(spec.key, &validMirror);
        if (!validMirror) {
            return catalogFailure(QStringLiteral("invalid_data"),
                QStringLiteral("PyTorch wheel 地址不属于已核验官方源：") + spec.key,
                false);
        }
        mirrorForKey.insert(spec.key, mirror);
        if (!uniqueMirrors.contains(mirror)) {
            uniqueMirrors.insert(mirror);
            FetchSpec mirrorSpec;
            mirrorSpec.key = mirror;
            mirrorSpec.url = QUrl(mirror);
            mirrorSpecs.append(mirrorSpec);
        }
    }
    if (!mirrorSpecs.isEmpty()) {
        emitProgress(progress, QStringLiteral("verify"),
            QStringLiteral("官方 wheel 索引不可用，尝试阿里云 PyTorch 镜像"));
        const QHash<QString, HttpResult> mirrorResults =
            fetchBatch(mirrorSpecs, network, timeoutMs, cancelled);
        for (const FetchSpec& spec : indexSpecs) {
            if (indexResults.value(spec.key).ok) {
                continue;
            }
            const QString mirror = mirrorForKey.value(spec.key);
            const HttpResult mirrorResult = mirrorResults.value(mirror);
            if (mirrorResult.cancelled) {
                return catalogFailure(QStringLiteral("cancelled"),
                    QStringLiteral("PyTorch 目录刷新已取消"), false);
            }
            if (!mirrorResult.ok) {
                return catalogFailure(QStringLiteral("catalog_unavailable"),
                    QStringLiteral("PyTorch wheel 索引加载失败：") + spec.key, true);
            }
            indexResults.insert(spec.key, mirrorResult);
        }
    }

    QStringList mirrorNotes;
    for (const FetchSpec& spec : indexSpecs) {
        const HttpResult result = indexResults.value(spec.key);
        if (!result.ok) {
            return catalogFailure(result.code.isEmpty()
                    ? QStringLiteral("catalog_failed") : result.code,
                result.error, result.fallbackEligible);
        }
        const QString bodyText = QString::fromUtf8(result.body);
        if (!QRegularExpression(
                QStringLiteral("Links for\\s+|href\\s*=\\s*[\"'][^\"']*\\.whl"),
                QRegularExpression::CaseInsensitiveOption)
                 .match(bodyText)
                 .hasMatch()) {
            return catalogFailure(QStringLiteral("invalid_data"),
                QStringLiteral("PyTorch wheel 索引格式错误：") + spec.key, false);
        }
    }
    for (const FetchSpec& spec : indexSpecs) {
        if (mirrorForKey.contains(spec.key)
            && indexResults.value(spec.key).ok) {
            mirrorNotes.append(QStringLiteral("官方 wheel 索引加载失败后使用阿里云镜像。"));
            break;
        }
    }

    QJsonArray options;
    for (const TorchCommand& command : candidates) {
        const QString channel =
            command.indexUrl.section(QLatin1Char('/'), -1);
        QStringList exact;
        for (const QString& pin : command.packages) {
            const QString name = pin.section(QStringLiteral("=="), 0, 0);
            const QString requested = pin.section(QStringLiteral("=="), 1, 1);
            const QString index = command.indexUrl + QLatin1Char('/') + name
                + QLatin1Char('/');
            const QString pageText =
                QString::fromUtf8(indexResults.value(index).body);
            const QString selected =
                torchWheelVersion(pageText, name, requested, channel, pythonTag);
            if (selected.isEmpty()) {
                break;
            }
            exact.append(name + QStringLiteral("==") + selected);
        }
        if (exact.size() != 3) {
            continue;
        }
        const QString version = exact.first().section(QStringLiteral("=="), 1, 1);
        QStringList caps =
            stringList(property(detection, QStringLiteral("gpuComputeCapabilities")));
        if (caps.isEmpty()) {
            caps = stringList(property(detection, QStringLiteral("caps")));
        }
        QString detail = exact.join(QStringLiteral(" / ")) + QStringLiteral("；")
            + (command.cuda == QStringLiteral("cpu")
                    ? QStringLiteral("CPU")
                    : QStringLiteral("PyTorch 配套 CUDA ") + command.cuda
                        + QStringLiteral("；保守硬件策略：全部 GPU 的计算能力（")
                        + caps.join(QStringLiteral(", "))
                        + QStringLiteral("）均须满足架构引入/移除边界与驱动上限；安装后仍须逐卡 GPU 张量验收，不修改系统 Toolkit 或驱动"))
            + QStringLiteral("；目录来源：PyTorch 官方");
        if (!mirrorNotes.isEmpty()) {
            detail += QStringLiteral("；") + mirrorNotes.join(QString());
        }
        options.append(QJsonObject{
            {QStringLiteral("id"),
             QStringLiteral("torch-") + version + QLatin1Char('-') + pythonTag
                 + QLatin1Char('-') + command.cuda},
            {QStringLiteral("version"), version},
            {QStringLiteral("detail"), detail},
            {QStringLiteral("source"), kTorchPage},
            {QStringLiteral("packages"), stringArray(exact)},
            {QStringLiteral("indexUrl"), command.indexUrl},
            {QStringLiteral("cuda"), command.cuda},
            {QStringLiteral("pythonTag"), pythonTag},
        });
    }

    QHash<QString, QJsonObject> unique;
    for (const QJsonValue& value : options) {
        const QJsonObject object = value.toObject();
        unique.insert(object.value(QStringLiteral("id")).toString(), object);
    }
    QJsonArray ordered;
    QStringList ids = unique.keys();
    std::sort(ids.begin(), ids.end(), [&](const QString& left, const QString& right) {
        const QJsonObject l = unique.value(left);
        const QJsonObject r = unique.value(right);
        const QVersionNumber lv = versionOf(l.value(QStringLiteral("version")).toString());
        const QVersionNumber rv = versionOf(r.value(QStringLiteral("version")).toString());
        if (lv != rv) {
            return lv > rv;
        }
        return l.value(QStringLiteral("cuda")).toString()
            < r.value(QStringLiteral("cuda")).toString();
    });
    for (const QString& id : ids) {
        ordered.append(unique.value(id));
    }
    return catalogSuccess(QStringLiteral("torch"), ordered);
}

QJsonObject bootstrapPythonRequest(const QJsonObject& option, const QJsonObject& request,
    QJsonArray* requiredFields, QString* error)
{
    const QString version = textValue(option, QStringLiteral("version"));
    if (version != QStringLiteral("3.13.11")) {
        *error = QStringLiteral("bootstrap Python 回退仅支持 3.13.11");
        return {};
    }
    QString root = textValue(request, QStringLiteral("root"));
    if (root.isEmpty()) {
        root = textValue(request, QStringLiteral("launcherRoot"));
    }
    if (root.isEmpty()) {
        root = textValue(request, QStringLiteral("installationRoot"));
    }
    QJsonObject stageRequest{
        {QStringLiteral("operation"), QStringLiteral("bootstrap.tools.ensurePython")},
        {QStringLiteral("tool"), QStringLiteral("python")},
        {QStringLiteral("version"), version},
    };
    if (!root.isEmpty()) {
        stageRequest.insert(QStringLiteral("root"), root);
    } else {
        requiredFields->append(QStringLiteral("root"));
    }
    return stageRequest;
}

QJsonObject validateDigests(const QJsonObject& option, QString* error)
{
    const QString sha256 = textValue(option, QStringLiteral("sha256"));
    const QString sha512 = textValue(option, QStringLiteral("sha512"));
    if (sha256.isEmpty() && sha512.isEmpty()) {
        *error = QStringLiteral("缺少可信 SHA-256 / SHA-512 摘要，拒绝安装");
        return {};
    }
    if (!sha256.isEmpty() && !validSha256(sha256)) {
        *error = QStringLiteral("SHA-256 摘要格式无效");
        return {};
    }
    if (!sha512.isEmpty() && !validSha512(sha512)) {
        *error = QStringLiteral("SHA-512 摘要格式无效");
        return {};
    }
    QJsonObject result;
    if (!sha256.isEmpty()) {
        result.insert(QStringLiteral("sha256"), sha256);
    }
    if (!sha512.isEmpty()) {
        result.insert(QStringLiteral("sha512"), sha512);
    }
    return result;
}

void forwardOptional(const QJsonObject& source, QJsonObject& target,
    std::initializer_list<const char*> keys)
{
    for (const char* key : keys) {
        const QString name = QString::fromLatin1(key);
        const QJsonValue value = property(source, name);
        if (!value.isUndefined() && !value.isNull()) {
            target.insert(name, value);
        }
    }
}

QJsonObject optionFromRequest(const QJsonObject& request, QString* error)
{
    const QJsonValue optionValue = request.value(QStringLiteral("option"));
    if (optionValue.isObject()) {
        return optionValue.toObject();
    }
    const QString id = textValue(request, QStringLiteral("id"));
    const QString version = textValue(request, QStringLiteral("version"));
    const QJsonValue optionsValue = request.value(QStringLiteral("options"));
    if (optionsValue.isArray()) {
        for (const QJsonValue& value : optionsValue.toArray()) {
            if (!value.isObject()) {
                continue;
            }
            const QJsonObject candidate = value.toObject();
            if (!id.isEmpty()
                && candidate.value(QStringLiteral("id")).toString() == id) {
                return candidate;
            }
            if (id.isEmpty() && !version.isEmpty()
                && candidate.value(QStringLiteral("version")).toString() == version) {
                return candidate;
            }
        }
        *error = QStringLiteral("所选版本不在当前目录中，请重新加载列表");
        return {};
    }
    if (!id.isEmpty() || !textValue(request, QStringLiteral("downloadUrl")).isEmpty()
        || property(request, QStringLiteral("packages")).isArray()
        || !textValue(request, QStringLiteral("indexUrl")).isEmpty()) {
        return request;
    }
    *error = QStringLiteral("缺少选中的组件版本");
    return {};
}

QJsonObject pythonInstallRequest(const QJsonObject& option, const QJsonObject& request)
{
    const QString version = textValue(option, QStringLiteral("version"));
    static const QRegularExpression versionPattern(QStringLiteral("^3\\.(10|11|12|13)\\.\\d+$"));
    if (!versionPattern.match(version).hasMatch()) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("Python 版本不在适配范围 3.10–3.13"));
    }
    const QString downloadUrl = textValue(option, QStringLiteral("downloadUrl"));
    const QUrl url(downloadUrl);
    if (!url.isValid() || url.scheme() != QStringLiteral("https")
        || url.host().isEmpty() || !url.userInfo().isEmpty()) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("Python 下载地址必须为 HTTPS 官方发行地址"));
    }
    QString digestError;
    const QJsonObject digests = validateDigests(option, &digestError);
    if (!digestError.isEmpty()) {
        return failure(QStringLiteral("invalid_arguments"), digestError);
    }

    const QString source = textValue(option, QStringLiteral("source"));
    const bool bootstrapInstaller =
        source.compare(QStringLiteral("bootstrap.catalog"), Qt::CaseInsensitive) == 0
        || (url.host() == QStringLiteral("www.python.org")
            && url.path().endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive));
    QJsonArray requiredFields;
    QJsonObject stageRequest;
    QString stageOperation;
    if (bootstrapInstaller) {
        QString error;
        stageRequest = bootstrapPythonRequest(option, request, &requiredFields, &error);
        if (!error.isEmpty()) {
            return failure(QStringLiteral("invalid_arguments"), error);
        }
        stageOperation = QStringLiteral("bootstrap.tools.ensurePython");
    } else {
        if (url.host() != QStringLiteral("api.nuget.org")
            || url.path() != QStringLiteral("/v3-flatcontainer/python/") + version
                    + QStringLiteral("/python.") + version + QStringLiteral(".nupkg")
            || url.hasQuery() || url.hasFragment()) {
            return failure(QStringLiteral("invalid_arguments"),
                QStringLiteral("Python 下载地址不属于官方 NuGet 发行"));
        }
        QString toolRoot = textValue(request, QStringLiteral("toolRoot"));
        if (toolRoot.isEmpty()) {
            toolRoot = textValue(request, QStringLiteral("toolsRoot"));
        }
        QString seedPython = textValue(request, QStringLiteral("seedPython"));
        if (seedPython.isEmpty()) {
            const QJsonObject profile = request.value(QStringLiteral("profile")).toObject();
            seedPython = textValue(profile, QStringLiteral("pythonPath"));
        }
        stageRequest = QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("packages.tools.stage")},
            {QStringLiteral("tool"), QStringLiteral("python")},
            {QStringLiteral("version"), version},
            {QStringLiteral("url"), downloadUrl},
        };
        for (auto it = digests.constBegin(); it != digests.constEnd(); ++it) {
            stageRequest.insert(it.key(), it.value());
        }
        if (!toolRoot.isEmpty()) {
            stageRequest.insert(QStringLiteral("toolRoot"), toolRoot);
        } else {
            requiredFields.append(QStringLiteral("toolRoot"));
        }
        if (!seedPython.isEmpty()) {
            stageRequest.insert(QStringLiteral("seedPython"), seedPython);
        } else {
            requiredFields.append(QStringLiteral("seedPython"));
        }
        forwardOptional(request, stageRequest,
            {"network", "environment", "timeoutMs"});
        stageOperation = QStringLiteral("packages.tools.stage");
    }

    QJsonObject candidateChange{
        {QStringLiteral("action"), QStringLiteral("python")},
        {QStringLiteral("expectedVersion"), version},
    };
    QJsonObject binding{
        {QStringLiteral("stagePath"), QStringLiteral("seedPython")},
        {QStringLiteral("candidateField"), QStringLiteral("seedPython")},
    };
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("component"), QStringLiteral("python")},
        {QStringLiteral("option"), option},
        {QStringLiteral("operation"), stageOperation},
        {QStringLiteral("stageOperation"), stageOperation},
        {QStringLiteral("stageRequest"), stageRequest},
        {QStringLiteral("candidateChange"), candidateChange},
        {QStringLiteral("binding"), binding},
        {QStringLiteral("requiredFields"), requiredFields},
        {QStringLiteral("canExecute"), requiredFields.isEmpty()},
        {QStringLiteral("message"),
         QStringLiteral("已生成 Python 安装请求，需先准备私有工具并创建独立候选环境")},
    };
}

QJsonObject gitInstallRequest(const QJsonObject& option, const QJsonObject& request)
{
    const QString version = textValue(option, QStringLiteral("version"));
    static const QRegularExpression versionPattern(
        QStringLiteral("^\\d+\\.\\d+\\.\\d+(?:\\.windows\\.\\d+)?$"));
    static const QRegularExpression assetPattern(
        QStringLiteral("^MinGit-\\d+\\.\\d+\\.\\d+(?:\\.\\d+)?-64-bit\\.zip$"));
    if (!versionPattern.match(version).hasMatch()) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("Git 版本格式无效"));
    }
    const QString downloadUrl = textValue(option, QStringLiteral("downloadUrl"));
    const QUrl url(downloadUrl);
    const QString fileName = QUrl::fromPercentEncoding(url.fileName().toUtf8());
    if (!url.isValid() || url.scheme() != QStringLiteral("https")
        || url.host() != QStringLiteral("github.com") || !url.userInfo().isEmpty()
        || url.hasQuery() || url.hasFragment()
        || url.path() != QStringLiteral("/git-for-windows/git/releases/download/v")
                + version + QLatin1Char('/') + fileName
        || !assetPattern.match(fileName).hasMatch()) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("Git 下载地址不属于官方 MinGit 发行"));
    }
    QString digestError;
    const QJsonObject digests = validateDigests(option, &digestError);
    if (!digestError.isEmpty()) {
        return failure(QStringLiteral("invalid_arguments"), digestError);
    }
    QJsonArray requiredFields;
    QString toolRoot = textValue(request, QStringLiteral("toolRoot"));
    if (toolRoot.isEmpty()) {
        toolRoot = textValue(request, QStringLiteral("toolsRoot"));
    }
    QString seedPython = textValue(request, QStringLiteral("seedPython"));
    if (seedPython.isEmpty()) {
        const QJsonObject profile = request.value(QStringLiteral("profile")).toObject();
        seedPython = textValue(profile, QStringLiteral("pythonPath"));
    }
    QJsonObject stageRequest{
        {QStringLiteral("operation"), QStringLiteral("packages.tools.stage")},
        {QStringLiteral("tool"), QStringLiteral("git")},
        {QStringLiteral("version"), version},
        {QStringLiteral("url"), downloadUrl},
    };
    for (auto it = digests.constBegin(); it != digests.constEnd(); ++it) {
        stageRequest.insert(it.key(), it.value());
    }
    if (!toolRoot.isEmpty()) {
        stageRequest.insert(QStringLiteral("toolRoot"), toolRoot);
    } else {
        requiredFields.append(QStringLiteral("toolRoot"));
    }
    if (!seedPython.isEmpty()) {
        stageRequest.insert(QStringLiteral("seedPython"), seedPython);
    } else {
        requiredFields.append(QStringLiteral("seedPython"));
    }
    forwardOptional(request, stageRequest,
        {"network", "environment", "timeoutMs"});

    QJsonObject candidateChange{
        {QStringLiteral("action"), QStringLiteral("git")},
        {QStringLiteral("expectedVersion"), version},
    };
    QJsonObject binding{
        {QStringLiteral("stagePath"), QStringLiteral("gitPath")},
        {QStringLiteral("candidateField"), QStringLiteral("change.gitPath")},
    };
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("component"), QStringLiteral("git")},
        {QStringLiteral("option"), option},
        {QStringLiteral("operation"), QStringLiteral("packages.tools.stage")},
        {QStringLiteral("stageOperation"), QStringLiteral("packages.tools.stage")},
        {QStringLiteral("stageRequest"), stageRequest},
        {QStringLiteral("candidateChange"), candidateChange},
        {QStringLiteral("binding"), binding},
        {QStringLiteral("requiredFields"), requiredFields},
        {QStringLiteral("canExecute"), requiredFields.isEmpty()},
        {QStringLiteral("message"),
         QStringLiteral("已生成 Git 安装请求，需先准备私有 MinGit 并更新环境 Git 路径")},
    };
}

QJsonObject torchInstallRequest(const QJsonObject& option, const QJsonObject& request)
{
    const QStringList packages =
        stringList(option.value(QStringLiteral("packages")));
    static const QRegularExpression pinPattern(
        QStringLiteral("^(torch|torchvision|torchaudio)==([A-Za-z0-9][A-Za-z0-9.!+_-]*)$"));
    QSet<QString> names;
    if (packages.size() != 3) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("PyTorch 组合必须包含 torch / torchvision / torchaudio 三个精确版本"));
    }
    for (const QString& pin : packages) {
        const QRegularExpressionMatch match = pinPattern.match(pin);
        if (!match.hasMatch()) {
            return failure(QStringLiteral("invalid_arguments"),
                QStringLiteral("PyTorch 组合版本格式无效"));
        }
        names.insert(match.captured(1));
    }
    if (names.size() != 3) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("PyTorch 组合必须且只能包含 torch / torchvision / torchaudio"));
    }
    const QString indexUrl = textValue(option, QStringLiteral("indexUrl"));
    const QUrl index(indexUrl);
    static const QRegularExpression indexPattern(
        QStringLiteral("^/whl/(cpu|cu[0-9]{2,3})/?$"));
    if (!index.isValid() || index.scheme() != QStringLiteral("https")
        || index.host() != QStringLiteral("download.pytorch.org")
        || !index.userInfo().isEmpty() || index.hasQuery() || index.hasFragment()
        || !indexPattern.match(index.path()).hasMatch()) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("PyTorch wheel 源必须为官方 HTTPS 索引"));
    }
    QString cuda = textValue(option, QStringLiteral("cuda"));
    if (cuda.isEmpty()) {
        cuda = torchCudaVersion(index.path().section(QLatin1Char('/'), 2, 2));
    }
    static const QRegularExpression cudaPattern(QStringLiteral("^\\d+\\.\\d+$"));
    if (cuda != QStringLiteral("cpu") && !cudaPattern.match(cuda).hasMatch()) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("PyTorch CUDA 版本格式无效"));
    }

    QJsonArray requiredFields;
    const QJsonObject profile = request.value(QStringLiteral("profile")).toObject();
    if (profile.isEmpty()) {
        requiredFields.append(QStringLiteral("profile"));
    }
    QString candidateRoot = textValue(request, QStringLiteral("candidateRoot"));
    if (candidateRoot.isEmpty()) {
        requiredFields.append(QStringLiteral("candidateRoot"));
    }
    QString seedPython = textValue(request, QStringLiteral("seedPython"));
    if (seedPython.isEmpty() && !profile.isEmpty()) {
        seedPython = textValue(profile, QStringLiteral("pythonPath"));
    }

    QJsonObject change{
        {QStringLiteral("action"), QStringLiteral("torch")},
        {QStringLiteral("packages"), stringArray(packages)},
        {QStringLiteral("indexUrl"), indexUrl},
        {QStringLiteral("expectedCuda"),
         cuda == QStringLiteral("cpu") ? QString() : cuda},
        {QStringLiteral("requireCuda"), cuda != QStringLiteral("cpu")},
    };
    QJsonObject candidateRequest{
        {QStringLiteral("change"), change},
    };
    if (!profile.isEmpty()) {
        candidateRequest.insert(QStringLiteral("profile"), profile);
    }
    if (!candidateRoot.isEmpty()) {
        candidateRequest.insert(QStringLiteral("candidateRoot"), candidateRoot);
    }
    if (!seedPython.isEmpty()) {
        candidateRequest.insert(QStringLiteral("seedPython"), seedPython);
    }
    forwardOptional(request, candidateRequest,
        {"network", "environment", "timeoutMs", "auditComfy", "wheelDirectory",
            "noIndex", "allowHttpIndex", "retry"});

    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("component"), QStringLiteral("torch")},
        {QStringLiteral("option"), option},
        {QStringLiteral("operation"), QStringLiteral("packages.candidate.prepare")},
        {QStringLiteral("candidateChange"), change},
        {QStringLiteral("candidateRequest"), candidateRequest},
        {QStringLiteral("requiredFields"), requiredFields},
        {QStringLiteral("canExecute"), requiredFields.isEmpty()},
        {QStringLiteral("message"),
         QStringLiteral("已生成 PyTorch 候选环境安装请求，提交前必须完成三包与 CUDA 张量校验")},
    };
}

QJsonObject packageInstallRequest(const QJsonObject& request)
{
    QString action = lowerAscii(textValue(request, QStringLiteral("action"),
        QStringLiteral("install")));
    if (action.isEmpty()) {
        action = QStringLiteral("install");
    }
    static const QStringList actions{
        QStringLiteral("install"), QStringLiteral("update"),
        QStringLiteral("uninstall"), QStringLiteral("requirements"),
        QStringLiteral("wheel"),
    };
    if (!actions.contains(action)) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("未知依赖操作"));
    }
    const QString package = textValue(request, QStringLiteral("package")).trimmed();
    QJsonObject change;
    if (action == QStringLiteral("requirements")) {
        QString requirementsPath = textValue(request, QStringLiteral("requirementsPath"));
        if (requirementsPath.isEmpty()) {
            requirementsPath = package;
        }
        if (requirementsPath.isEmpty()) {
            return failure(QStringLiteral("invalid_arguments"),
                QStringLiteral("requirements 操作需要 requirementsPath"));
        }
        change = QJsonObject{
            {QStringLiteral("action"), QStringLiteral("requirements")},
            {QStringLiteral("requirementsPath"), requirementsPath},
        };
    } else {
        if (package.isEmpty()) {
            return failure(QStringLiteral("invalid_arguments"),
                QStringLiteral("依赖操作需要 package"));
        }
        if (action != QStringLiteral("wheel")) {
            static const QRegularExpression packagePattern(
                QStringLiteral("^([A-Za-z0-9][A-Za-z0-9_.-]*)(?:==([A-Za-z0-9][A-Za-z0-9.!+_-]*))?$"));
            const QRegularExpressionMatch match = packagePattern.match(package);
            if (!match.hasMatch()) {
                return failure(QStringLiteral("invalid_arguments"),
                    QStringLiteral("请输入单个包名或 name==version，不支持命令参数"));
            }
            const QString normalized =
                match.captured(1).toLower().replace(QRegularExpression(QStringLiteral("[-_.]+")),
                    QStringLiteral("-"));
            static const QStringList protectedNames{
                QStringLiteral("pip"), QStringLiteral("setuptools"),
                QStringLiteral("wheel"), QStringLiteral("distribute"),
                QStringLiteral("ensurepip"), QStringLiteral("virtualenv"),
            };
            static const QStringList torchNames{
                QStringLiteral("torch"), QStringLiteral("torchvision"),
                QStringLiteral("torchaudio"),
            };
            if (protectedNames.contains(normalized)) {
                return failure(QStringLiteral("invalid_arguments"),
                    QStringLiteral("环境管理工具受到保护，不能从依赖项修改"));
            }
            if (torchNames.contains(normalized)) {
                return failure(QStringLiteral("invalid_arguments"),
                    QStringLiteral("PyTorch 配套包必须通过 PyTorch / CUDA 组合页管理"));
            }
            if ((action == QStringLiteral("update")
                    || action == QStringLiteral("uninstall"))
                && !match.captured(2).isEmpty()) {
                return failure(QStringLiteral("invalid_arguments"),
                    QStringLiteral("更新或卸载时只接受包名"));
            }
        }
        change = QJsonObject{
            {QStringLiteral("action"),
             action == QStringLiteral("wheel") ? QStringLiteral("install") : action},
            {QStringLiteral("packages"), QJsonArray{package}},
        };
    }

    QJsonArray requiredFields;
    const QJsonObject profile = request.value(QStringLiteral("profile")).toObject();
    if (profile.isEmpty()) {
        requiredFields.append(QStringLiteral("profile"));
    }
    const QString candidateRoot = textValue(request, QStringLiteral("candidateRoot"));
    if (candidateRoot.isEmpty()) {
        requiredFields.append(QStringLiteral("candidateRoot"));
    }
    QString seedPython = textValue(request, QStringLiteral("seedPython"));
    if (seedPython.isEmpty() && !profile.isEmpty()) {
        seedPython = textValue(profile, QStringLiteral("pythonPath"));
    }
    QJsonObject candidateRequest{
        {QStringLiteral("change"), change},
    };
    if (!profile.isEmpty()) {
        candidateRequest.insert(QStringLiteral("profile"), profile);
    }
    if (!candidateRoot.isEmpty()) {
        candidateRequest.insert(QStringLiteral("candidateRoot"), candidateRoot);
    }
    if (!seedPython.isEmpty()) {
        candidateRequest.insert(QStringLiteral("seedPython"), seedPython);
    }
    forwardOptional(request, candidateRequest,
        {"network", "environment", "timeoutMs", "auditComfy", "wheelDirectory",
            "noIndex", "allowHttpIndex", "retry"});

    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("component"), QStringLiteral("packages")},
        {QStringLiteral("action"), action},
        {QStringLiteral("operation"), QStringLiteral("packages.candidate.prepare")},
        {QStringLiteral("candidateChange"), change},
        {QStringLiteral("candidateRequest"), candidateRequest},
        {QStringLiteral("requiredFields"), requiredFields},
        {QStringLiteral("canExecute"), requiredFields.isEmpty()},
        {QStringLiteral("message"),
         QStringLiteral("已生成依赖候选环境请求，原环境将在提交前保持可用")},
    };
}

} // namespace

QStringList operations()
{
    return {
        QStringLiteral("components.detect"),
        QStringLiteral("components.options"),
        QStringLiteral("components.installRequest"),
    };
}

QJsonObject detect(const QJsonObject& request, ProgressCallback progress,
    CancelledCallback cancelled, LogCallback log)
{
    if (isCancelled(cancelled)) {
        return failure(QStringLiteral("cancelled"),
            QStringLiteral("组件检测已取消"), false);
    }
    const QJsonObject profile = request.value(QStringLiteral("profile")).toObject();
    QString pythonPath = textValue(request, QStringLiteral("pythonPath"));
    if (pythonPath.isEmpty()) {
        pythonPath = textValue(profile, QStringLiteral("pythonPath"));
    }
    if (pythonPath.trimmed().isEmpty()) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("当前环境没有配置 Python 解释器"), false);
    }
    QString comfyPath = textValue(request, QStringLiteral("comfyPath"));
    if (comfyPath.isEmpty()) {
        comfyPath = textValue(profile, QStringLiteral("comfyPath"));
    }
    QString gitPath = textValue(request, QStringLiteral("gitPath"));
    if (gitPath.isEmpty()) {
        gitPath = textValue(profile, QStringLiteral("gitPath"));
    }
    int timeoutMs = request.value(QStringLiteral("timeoutMs")).toInt(kDefaultProbeTimeoutMs);
    if (timeoutMs <= 0) {
        timeoutMs = kDefaultProbeTimeoutMs;
    }

    emitProgress(progress, QStringLiteral("detect"),
        QStringLiteral("正在检测 Python、Git 与 GPU 环境"));
    QJsonObject probeRequest{
        {QStringLiteral("pythonPath"), pythonPath},
        {QStringLiteral("probeSystemTools"), true},
        {QStringLiteral("timeoutMs"), timeoutMs},
    };
    if (!comfyPath.isEmpty() && QFileInfo(comfyPath).isDir()) {
        probeRequest.insert(QStringLiteral("workingDirectory"), comfyPath);
    }
    if (!gitPath.isEmpty()) {
        probeRequest.insert(QStringLiteral("gitPath"), gitPath);
    }
    forwardOptional(request, probeRequest, {"network", "environment"});
    const QJsonObject probe = cj::packages::invoke(
        QStringLiteral("packages.probe"), probeRequest, progress, cancelled, log);
    if (!probe.value(QStringLiteral("ok")).toBool()) {
        QJsonObject result = probe;
        result.insert(QStringLiteral("ok"), false);
        if (!result.contains(QStringLiteral("code"))) {
            result.insert(QStringLiteral("code"),
                result.value(QStringLiteral("cancelled")).toBool()
                    ? QStringLiteral("cancelled") : QStringLiteral("probe_failed"));
        }
        if (!result.contains(QStringLiteral("message"))) {
            result.insert(QStringLiteral("message"),
                result.value(QStringLiteral("error")).toString());
        }
        return result;
    }
    const QJsonObject pythonInfo = probe.value(QStringLiteral("python")).toObject();
    const QString executable = pythonInfo.value(QStringLiteral("executable")).toString();
    const QString version = pythonInfo.value(QStringLiteral("version")).toString();
    if (executable.trimmed().isEmpty()
        || QVersionNumber::fromString(version).isNull()) {
        return failure(QStringLiteral("invalid_data"),
            QStringLiteral("Python 主检测未返回有效解释器路径或版本"), false);
    }
    if (isCancelled(cancelled)) {
        return failure(QStringLiteral("cancelled"),
            QStringLiteral("组件检测已取消"), false);
    }

    QStringList warnings =
        stringList(probe.value(QStringLiteral("warnings")));

    QJsonArray packagesArray;
    QJsonObject listRequest{
        {QStringLiteral("pythonPath"), executable},
        {QStringLiteral("timeoutMs"), timeoutMs},
    };
    if (!comfyPath.isEmpty() && QFileInfo(comfyPath).isDir()) {
        listRequest.insert(QStringLiteral("workingDirectory"), comfyPath);
    }
    forwardOptional(request, listRequest, {"network", "environment"});
    const QJsonObject list = cj::packages::invoke(
        QStringLiteral("packages.list"), listRequest, progress, cancelled, log);
    if (list.value(QStringLiteral("ok")).toBool()) {
        std::vector<std::pair<QString, QString>> packages;
        for (const QJsonValue& value : list.value(QStringLiteral("packages")).toArray()) {
            const QJsonObject item = value.toObject();
            const QString name = item.value(QStringLiteral("name")).toString();
            if (!name.isEmpty()) {
                packages.emplace_back(name, item.value(QStringLiteral("version")).toString());
            }
        }
        std::sort(packages.begin(), packages.end(),
            [](const auto& left, const auto& right) {
                return left.first.toLower() < right.first.toLower();
            });
        for (const auto& package : packages) {
            packagesArray.append(QJsonObject{
                {QStringLiteral("name"), package.first},
                {QStringLiteral("version"), package.second},
            });
        }
    } else if (!list.value(QStringLiteral("cancelled")).toBool()) {
        warnings.append(QStringLiteral("Python packages: ")
            + list.value(QStringLiteral("message")).toString());
    }
    if (isCancelled(cancelled)) {
        return failure(QStringLiteral("cancelled"),
            QStringLiteral("组件检测已取消"), false);
    }

    QStringList gpuNames;
    QStringList gpuCaps;
    QString gpuWarning;
    const bool smiCaps = probeNvidiaComputeCapabilities(
        cancelled, &gpuNames, &gpuCaps, &gpuWarning);
    if (isCancelled(cancelled)) {
        return failure(QStringLiteral("cancelled"),
            QStringLiteral("组件检测已取消"), false);
    }
    if (!smiCaps && gpuCaps.isEmpty()) {
        const QStringList torchCaps = stringList(pythonInfo.value(QStringLiteral("caps")));
        const QStringList torchNames = stringList(pythonInfo.value(QStringLiteral("gpuNames")));
        if (!torchCaps.isEmpty()) {
            gpuCaps = torchCaps;
            gpuNames = torchNames;
            warnings.append(QStringLiteral(
                "GPU 计算能力来自 PyTorch CUDA 运行时（nvidia-smi 不可用或未返回计算能力）"));
        } else if (!gpuWarning.isEmpty()) {
            warnings.append(gpuWarning);
        }
    } else if (!gpuWarning.isEmpty()) {
        warnings.append(gpuWarning);
    }

    const QString cudaRuntime = pythonInfo.value(QStringLiteral("cudaRuntime")).toString();
    const bool cudaAvailable = pythonInfo.value(QStringLiteral("cudaAvailable")).toBool();
    QJsonObject result{
        {QStringLiteral("ok"), true},
        {QStringLiteral("pythonPath"), executable},
        {QStringLiteral("pythonVersion"), version},
        {QStringLiteral("basePythonPath"),
         pythonInfo.value(QStringLiteral("baseExecutable")).toString()},
        {QStringLiteral("pythonTag"),
         pythonInfo.value(QStringLiteral("pythonTag")).toString()},
        {QStringLiteral("platform"),
         pythonInfo.value(QStringLiteral("platform")).toString()},
        {QStringLiteral("isVenv"),
         pythonInfo.value(QStringLiteral("venv")).toBool()},
        {QStringLiteral("torchVersion"),
         pythonInfo.value(QStringLiteral("torchVersion")).toString()},
        {QStringLiteral("torchVisionVersion"),
         pythonInfo.value(QStringLiteral("torchvisionVersion")).toString()},
        {QStringLiteral("torchAudioVersion"),
         pythonInfo.value(QStringLiteral("torchaudioVersion")).toString()},
        {QStringLiteral("cudaRuntime"), cudaRuntime},
        {QStringLiteral("cudaAvailable"), cudaAvailable},
        {QStringLiteral("packages"), packagesArray},
        {QStringLiteral("gitPath"), probe.value(QStringLiteral("gitPath")).toString()},
        {QStringLiteral("gitVersion"), probe.value(QStringLiteral("gitVersion")).toString()},
        {QStringLiteral("driverVersion"),
         probe.value(QStringLiteral("driverVersion")).toString()},
        {QStringLiteral("driverCuda"),
         probe.value(QStringLiteral("driverCuda")).toString()},
        {QStringLiteral("gpuNames"), stringArray(gpuNames)},
        {QStringLiteral("gpuComputeCapabilities"), stringArray(gpuCaps)},
        {QStringLiteral("caps"), stringArray(gpuCaps)},
        {QStringLiteral("toolkitVersion"),
         probe.value(QStringLiteral("toolkitVersion")).toString()},
        {QStringLiteral("warnings"), stringArray(warnings)},
    };
    return result;
}

QJsonObject options(const QJsonObject& request, ProgressCallback progress,
    CancelledCallback cancelled, LogCallback log)
{
    Q_UNUSED(log)
    if (isCancelled(cancelled)) {
        return catalogFailure(QStringLiteral("cancelled"),
            QStringLiteral("组件目录刷新已取消"), false);
    }
    QString component = lowerAscii(textValue(request, QStringLiteral("component")));
    if (component == QStringLiteral("pytorch") || component == QStringLiteral("cuda")) {
        component = QStringLiteral("torch");
    }
    if (component.isEmpty()) {
        return catalogFailure(QStringLiteral("invalid_arguments"),
            QStringLiteral("component is required"), false);
    }
    if (component != QStringLiteral("python")
        && component != QStringLiteral("git")
        && component != QStringLiteral("torch")) {
        return catalogFailure(QStringLiteral("invalid_arguments"),
            QStringLiteral("未知组件：") + component, false);
    }

    QJsonObject detection = request.value(QStringLiteral("detection")).toObject();
    const bool explicitDetection = !detection.isEmpty();
    if (!explicitDetection) {
        detection = request;
    }
    const QString platform = textValue(detection, QStringLiteral("platform"));
    if (!explicitDetection && platform.isEmpty()) {
        return catalogFailure(QStringLiteral("invalid_arguments"),
            QStringLiteral("detection is required"), false);
    }

    int timeoutMs = request.value(QStringLiteral("timeoutMs")).toInt(kDefaultCatalogTimeoutMs);
    if (timeoutMs <= 0) {
        timeoutMs = kDefaultCatalogTimeoutMs;
    }
    QJsonObject network = request.value(QStringLiteral("network")).toObject();
    if (!network.contains(QStringLiteral("proxyAddress"))) {
        const QString proxy = textValue(request, QStringLiteral("proxyAddress"));
        if (!proxy.isEmpty()) {
            network.insert(QStringLiteral("proxyAddress"), proxy);
        }
    }

    if (component == QStringLiteral("python")) {
        return pythonOptionsResponse(detection, request, network, timeoutMs,
            cancelled, progress);
    }
    if (component == QStringLiteral("git")) {
        return gitOptionsResponse(detection, request, network, timeoutMs,
            cancelled, progress);
    }
    return torchOptionsResponse(detection, request, network, timeoutMs,
        cancelled, progress);
}

QJsonObject options(const QString& component, const QJsonObject& detection,
    const QJsonObject& request, ProgressCallback progress,
    CancelledCallback cancelled, LogCallback log)
{
    QJsonObject merged = request;
    merged.insert(QStringLiteral("component"), component);
    merged.insert(QStringLiteral("detection"), detection);
    return options(merged, std::move(progress), std::move(cancelled), std::move(log));
}

QJsonObject installRequest(const QJsonObject& request, ProgressCallback progress,
    CancelledCallback cancelled, LogCallback log)
{
    Q_UNUSED(progress)
    Q_UNUSED(log)
    if (isCancelled(cancelled)) {
        return failure(QStringLiteral("cancelled"),
            QStringLiteral("组件安装请求生成已取消"), false);
    }
    QString component = lowerAscii(textValue(request, QStringLiteral("component")));
    if (component == QStringLiteral("pytorch") || component == QStringLiteral("cuda")) {
        component = QStringLiteral("torch");
    }
    if (component == QStringLiteral("package")) {
        component = QStringLiteral("packages");
    }
    if (component.isEmpty() && !textValue(request, QStringLiteral("action")).isEmpty()
        && !textValue(request, QStringLiteral("package")).isEmpty()) {
        component = QStringLiteral("packages");
    }
    if (component.isEmpty()) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("component is required"), false);
    }
    if (component == QStringLiteral("packages")) {
        return packageInstallRequest(request);
    }
    if (component != QStringLiteral("python")
        && component != QStringLiteral("git")
        && component != QStringLiteral("torch")) {
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("未知组件：") + component, false);
    }

    QString optionError;
    const QJsonObject option = optionFromRequest(request, &optionError);
    if (!optionError.isEmpty()) {
        return failure(QStringLiteral("option_not_found"), optionError, false);
    }
    if (component == QStringLiteral("python")) {
        return pythonInstallRequest(option, request);
    }
    if (component == QStringLiteral("git")) {
        return gitInstallRequest(option, request);
    }
    return torchInstallRequest(option, request);
}

} // namespace cj::component_catalog
