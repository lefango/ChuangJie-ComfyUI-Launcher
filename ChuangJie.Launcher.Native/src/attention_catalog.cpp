#include "attention_catalog.hpp"

#include "network_transport.hpp"

#include <QByteArray>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPair>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QXmlStreamReader>

#include <algorithm>
#include <chrono>
#include <exception>
#include <optional>
#include <tuple>
#include <utility>

namespace cj::native {
namespace {

constexpr auto kReadme = "https://raw.githubusercontent.com/woct0rdho/triton-windows/refs/heads/readme/README.md";
constexpr qsizetype kMaxResponseBytes = 8 * 1024 * 1024;
constexpr int kDefaultTimeoutMs = 120'000;
constexpr int kMaxTimeoutMs = 1'800'000;
constexpr int kHttpAttempts = 5;
constexpr int kAttemptTimeoutMs = 120'000;

struct CatalogError final : std::exception {
    CatalogError(QString errorCode, QString errorMessage, bool errorRetryable = false)
        : code(std::move(errorCode))
        , message(std::move(errorMessage))
        , retryable(errorRetryable)
    {
    }
    const char* what() const noexcept override { return "attention catalog error"; }

    QString code;
    QString message;
    bool retryable = false;
};

[[noreturn]] void fail(const QString& code, const QString& message, bool retryable = false)
{
    throw CatalogError(code, message, retryable);
}

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;
};

int compareSemVer(const SemVer& left, const SemVer& right)
{
    if (left.major != right.major) {
        return left.major < right.major ? -1 : 1;
    }
    if (left.minor != right.minor) {
        return left.minor < right.minor ? -1 : 1;
    }
    if (left.patch != right.patch) {
        return left.patch < right.patch ? -1 : 1;
    }
    return 0;
}

bool parseSemVer(const QString& text, SemVer* value)
{
    static const QRegularExpression expression(QStringLiteral(R"(^(\d+)\.(\d+)\.(\d+)$)"));
    const auto match = expression.match(text);
    if (!match.hasMatch()) {
        return false;
    }
    bool okMajor = false;
    bool okMinor = false;
    bool okPatch = false;
    const int major = match.captured(1).toInt(&okMajor);
    const int minor = match.captured(2).toInt(&okMinor);
    const int patch = match.captured(3).toInt(&okPatch);
    if (!okMajor || !okMinor || !okPatch) {
        return false;
    }
    *value = SemVer{major, minor, patch};
    return true;
}

bool parseMajorMinor(const QString& text, int* major, int* minor)
{
    static const QRegularExpression expression(QStringLiteral(R"(^(\d+)\.(\d+)$)"));
    const auto match = expression.match(text);
    if (!match.hasMatch()) {
        return false;
    }
    bool okMajor = false;
    bool okMinor = false;
    const int parsedMajor = match.captured(1).toInt(&okMajor);
    const int parsedMinor = match.captured(2).toInt(&okMinor);
    if (!okMajor || !okMinor) {
        return false;
    }
    *major = parsedMajor;
    *minor = parsedMinor;
    return true;
}

bool parseCudaRuntime(const QString& text, SemVer* value)
{
    static const QRegularExpression expression(
        QStringLiteral(R"(^(\d+)\.(\d+)(?:\.(\d+))?(?:\.(\d+))?$)"));
    const auto match = expression.match(text);
    if (!match.hasMatch()) {
        return false;
    }
    bool okMajor = false;
    bool okMinor = false;
    bool okPatch = true;
    const int major = match.captured(1).toInt(&okMajor);
    const int minor = match.captured(2).toInt(&okMinor);
    const int patch = match.captured(3).isEmpty() ? 0 : match.captured(3).toInt(&okPatch);
    if (!okMajor || !okMinor || !okPatch) {
        return false;
    }
    *value = SemVer{major, minor, patch};
    return true;
}

bool validSha256(const QString& value)
{
    static const QRegularExpression expression(QStringLiteral(R"(^[a-fA-F0-9]{64}$)"));
    return expression.match(value).hasMatch();
}

bool isCancelled(const AttentionCatalogCancelled& cancelled)
{
    if (!cancelled) {
        return false;
    }
    try {
        return cancelled();
    } catch (...) {
        return true;
    }
}

void emitProgress(const AttentionCatalogProgress& progress, const QString& stage, const QString& message)
{
    if (!progress) {
        return;
    }
    try {
        progress(QJsonObject{
            {QStringLiteral("stage"), stage},
            {QStringLiteral("message"), message},
        });
    } catch (...) {
    }
}

class Deadline final {
public:
    explicit Deadline(int timeoutMs)
        : m_end(std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs))
    {
    }

    int remainingMs() const
    {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            m_end - std::chrono::steady_clock::now()).count();
        if (remaining <= 0) {
            return 0;
        }
        return static_cast<int>(std::min<long long>(remaining, kMaxTimeoutMs));
    }

    bool expired() const { return remainingMs() <= 0; }

private:
    std::chrono::steady_clock::time_point m_end;
};

enum class WaitOutcome {
    Completed,
    Cancelled,
    Timeout,
};

WaitOutcome waitInterruptible(int delayMs, const Deadline& deadline, const AttentionCatalogCancelled& cancelled)
{
    const auto until = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(std::min(delayMs, deadline.remainingMs()));
    while (true) {
        if (isCancelled(cancelled)) {
            return WaitOutcome::Cancelled;
        }
        if (deadline.expired()) {
            return WaitOutcome::Timeout;
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            until - std::chrono::steady_clock::now()).count();
        if (left <= 0) {
            return WaitOutcome::Completed;
        }
        QThread::msleep(static_cast<unsigned long>(std::min<long long>(left, 25)));
    }
}

QString decodeHtmlEntities(const QString& input)
{
    static const QRegularExpression entityExpression(
        QStringLiteral(R"(&(#x[0-9A-Fa-f]+|#[0-9]+|[A-Za-z]+);)"));
    QString output;
    output.reserve(input.size());
    qsizetype last = 0;
    auto iterator = entityExpression.globalMatch(input);
    while (iterator.hasNext()) {
        const auto match = iterator.next();
        output += input.mid(last, match.capturedStart() - last);
        const QString body = match.captured(1);
        bool decoded = false;
        uint32_t codePoint = 0;
        if (body.startsWith(QStringLiteral("#x"), Qt::CaseInsensitive)) {
            bool ok = false;
            codePoint = body.mid(2).toUInt(&ok, 16);
            decoded = ok;
        } else if (body.startsWith(QLatin1Char('#'))) {
            bool ok = false;
            codePoint = body.mid(1).toUInt(&ok, 10);
            decoded = ok;
        }
        if (decoded) {
            if (codePoint > 0 && codePoint <= 0x10FFFFu) {
                const char32_t value = static_cast<char32_t>(codePoint);
                output += QString::fromUcs4(&value, 1);
            } else {
                output += match.captured(0);
            }
        } else if (body == QStringLiteral("amp")) {
            output += QLatin1Char('&');
        } else if (body == QStringLiteral("lt")) {
            output += QLatin1Char('<');
        } else if (body == QStringLiteral("gt")) {
            output += QLatin1Char('>');
        } else if (body == QStringLiteral("quot")) {
            output += QLatin1Char('"');
        } else if (body == QStringLiteral("apos") || body == QStringLiteral("#39")) {
            output += QLatin1Char('\'');
        } else {
            output += match.captured(0);
        }
        last = match.capturedEnd();
    }
    output += input.mid(last);
    return output;
}

struct HttpResult {
    bool ok = false;
    int status = 0;
    QUrl finalUrl;
    QByteArray body;
    QString code;
    QString message;
    bool retryable = false;
    bool cancelled = false;
    bool timedOut = false;
};

struct HttpAttempt {
    int status = 0;
    QUrl finalUrl;
    QByteArray body;
    bool transportError = false;
    bool timedOut = false;
    bool cancelled = false;
    bool bodyTooLarge = false;
    QString errorText;
};

HttpAttempt performGet(QNetworkAccessManager& manager, const QUrl& url, int timeoutMs,
    const AttentionCatalogCancelled& cancelled)
{
    HttpAttempt result;
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
        QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(5);
    request.setTransferTimeout(std::max(1, timeoutMs));
    request.setHeader(QNetworkRequest::UserAgentHeader,
        QStringLiteral("ChuangJie-Launcher/SageAttentionCatalog"));
    request.setRawHeader("Accept", "application/json, text/plain, */*");

    QNetworkReply* reply = manager.get(request);
    reply->setReadBufferSize(kMaxResponseBytes + 1);

    QEventLoop loop;
    QTimer totalTimer;
    QTimer cancelTimer;
    totalTimer.setSingleShot(true);
    cancelTimer.setInterval(25);
    bool tooLarge = false;

    const auto appendBody = [&](const QByteArray& data) {
        const qsizetype remaining = kMaxResponseBytes - result.body.size();
        if (remaining <= 0) {
            tooLarge = true;
            reply->abort();
            loop.quit();
            return;
        }
        if (data.size() > remaining) {
            result.body.append(data.left(remaining));
            tooLarge = true;
            reply->abort();
            loop.quit();
            return;
        }
        result.body.append(data);
    };

    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        appendBody(reply->readAll());
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&totalTimer, &QTimer::timeout, &loop, [&] {
        result.timedOut = true;
        reply->abort();
        loop.quit();
    });
    QObject::connect(&cancelTimer, &QTimer::timeout, &loop, [&] {
        if (isCancelled(cancelled)) {
            result.cancelled = true;
            reply->abort();
            loop.quit();
        }
    });
    totalTimer.start(std::max(1, timeoutMs));
    cancelTimer.start();
    if (!reply->isFinished()) {
        loop.exec();
    }
    totalTimer.stop();
    cancelTimer.stop();
    QObject::disconnect(reply, nullptr, nullptr, nullptr);
    if (!reply->isFinished()) {
        reply->abort();
    }
    if (!tooLarge) {
        const QByteArray tail = reply->readAll();
        const qsizetype remaining = kMaxResponseBytes - result.body.size();
        if (remaining > 0) {
            result.body.append(tail.left(remaining));
        }
    }
    result.bodyTooLarge = tooLarge;
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.finalUrl = reply->url();
    if (!result.timedOut && !result.cancelled && !tooLarge) {
        const QNetworkReply::NetworkError error = reply->error();
        if ((result.status == 0 && error != QNetworkReply::NoError)
            || (error != QNetworkReply::NoError && result.status < 400)) {
            result.transportError = true;
            result.errorText = reply->errorString();
        }
    }
    delete reply;
    return result;
}

class HttpClient final {
public:
    HttpClient(const QNetworkProxy& proxy, const Deadline& deadline,
        const AttentionCatalogCancelled& cancelled, const AttentionCatalogProgress& progress)
        : m_deadline(deadline)
        , m_cancelled(cancelled)
        , m_progress(progress)
    {
        if (proxy.type() != QNetworkProxy::DefaultProxy) {
            m_manager.setProxy(proxy);
        }
    }

    HttpResult get(const QUrl& url, const QString& stage, int maxAttempts = kHttpAttempts)
    {
        HttpResult result;
        if (!url.isValid() || url.scheme() != QStringLiteral("https") || url.host().isEmpty()
            || !url.userInfo().isEmpty()) {
            result.code = QStringLiteral("catalog_invalid");
            result.message = QStringLiteral("官方目录地址无效");
            return result;
        }
        bool lastTimedOut = false;
        int lastHttpStatus = 0;
        QString lastTransportError;
        for (int attempt = 1; attempt <= maxAttempts; ++attempt) {
            if (isCancelled(m_cancelled)) {
                result.cancelled = true;
                result.code = QStringLiteral("cancelled");
                result.message = QStringLiteral("已取消");
                return result;
            }
            if (m_deadline.expired()) {
                result.timedOut = true;
                result.code = QStringLiteral("timeout");
                result.message = QStringLiteral("官方目录请求超时");
                result.retryable = true;
                return result;
            }
            emitProgress(m_progress, stage, QStringLiteral("读取 %1").arg(url.host()));
            const int attemptTimeout = std::min(m_deadline.remainingMs(), kAttemptTimeoutMs);
            if (attemptTimeout <= 0) {
                result.timedOut = true;
                result.code = QStringLiteral("timeout");
                result.message = QStringLiteral("官方目录请求超时");
                result.retryable = true;
                return result;
            }
            HttpAttempt current = performGet(m_manager, url, attemptTimeout, m_cancelled);
            if (current.cancelled) {
                result.cancelled = true;
                result.code = QStringLiteral("cancelled");
                result.message = QStringLiteral("已取消");
                return result;
            }
            if (current.timedOut) {
                lastTimedOut = true;
                if (m_deadline.expired()) {
                    result.timedOut = true;
                    result.code = QStringLiteral("timeout");
                    result.message = QStringLiteral("官方目录请求超时");
                    result.retryable = true;
                    return result;
                }
            } else if (current.bodyTooLarge) {
                result.code = QStringLiteral("catalog_invalid");
                result.message = QStringLiteral("官方目录响应超过大小限制");
                return result;
            } else if (current.status >= 200 && current.status < 300 && !current.transportError) {
                result.ok = true;
                result.status = current.status;
                result.finalUrl = current.finalUrl;
                result.body = current.body;
                return result;
            } else if (current.transportError) {
                lastTimedOut = false;
                lastTransportError = current.errorText;
            } else {
                result.status = current.status;
                result.finalUrl = current.finalUrl;
                if (current.status == 408 || current.status >= 500) {
                    lastTimedOut = false;
                    lastHttpStatus = current.status;
                } else {
                    result.code = QStringLiteral("http_error");
                    result.message = QStringLiteral("官方目录请求失败（HTTP %1）").arg(current.status);
                    result.retryable = current.status == 429;
                    return result;
                }
            }
            if (attempt < maxAttempts) {
                const int delay = std::min(attempt * 2000, 30'000);
                const WaitOutcome waited = waitInterruptible(delay, m_deadline, m_cancelled);
                if (waited == WaitOutcome::Cancelled) {
                    result.cancelled = true;
                    result.code = QStringLiteral("cancelled");
                    result.message = QStringLiteral("已取消");
                    return result;
                }
                if (waited == WaitOutcome::Timeout) {
                    result.timedOut = true;
                    result.code = QStringLiteral("timeout");
                    result.message = QStringLiteral("官方目录请求超时");
                    result.retryable = true;
                    return result;
                }
            }
        }
        if (lastTimedOut) {
            result.timedOut = true;
            result.code = QStringLiteral("timeout");
            result.message = QStringLiteral("官方目录请求超时");
            result.retryable = true;
            return result;
        }
        if (lastHttpStatus > 0) {
            result.code = QStringLiteral("http_error");
            result.message = QStringLiteral("官方目录请求失败（HTTP %1）").arg(lastHttpStatus);
            result.retryable = true;
            return result;
        }
        result.code = QStringLiteral("network_failed");
        result.message = QStringLiteral("官方目录网络请求连续失败");
        if (!lastTransportError.isEmpty()) {
            result.message += QStringLiteral("：") + lastTransportError.left(200);
        }
        result.retryable = true;
        return result;
    }

    HttpResult getOrThrow(const QUrl& url, const QString& stage, int maxAttempts = kHttpAttempts)
    {
        HttpResult result = get(url, stage, maxAttempts);
        if (result.ok) {
            return result;
        }
        if (result.cancelled) {
            fail(QStringLiteral("cancelled"), QStringLiteral("已取消"));
        }
        if (result.timedOut) {
            fail(QStringLiteral("timeout"), QStringLiteral("官方目录请求超时"), true);
        }
        fail(result.code.isEmpty() ? QStringLiteral("network_failed") : result.code,
            result.message, result.retryable);
    }

private:
    QNetworkAccessManager m_manager;
    const Deadline& m_deadline;
    const AttentionCatalogCancelled& m_cancelled;
    const AttentionCatalogProgress& m_progress;
};

QJsonObject parseJsonObject(const QByteArray& body, const QString& context)
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        fail(QStringLiteral("catalog_invalid"), context + QStringLiteral("格式无效"));
    }
    return document.object();
}

QString requireString(const QJsonObject& object, const QString& key, const QString& context)
{
    const QJsonValue value = object.value(key);
    if (!value.isString()) {
        fail(QStringLiteral("catalog_invalid"), context + QStringLiteral("缺少字符串字段 ") + key);
    }
    return value.toString();
}

bool requireBool(const QJsonObject& object, const QString& key, const QString& context)
{
    const QJsonValue value = object.value(key);
    if (!value.isBool()) {
        fail(QStringLiteral("catalog_invalid"), context + QStringLiteral("缺少布尔字段 ") + key);
    }
    return value.toBool();
}

QJsonArray requireArray(const QJsonObject& object, const QString& key, const QString& context)
{
    const QJsonValue value = object.value(key);
    if (!value.isArray()) {
        fail(QStringLiteral("catalog_invalid"), context + QStringLiteral("缺少数组字段 ") + key);
    }
    return value.toArray();
}

void checkTag(const QString& tag)
{
    static const QRegularExpression expression(QStringLiteral(R"(^v\d+\.\d+\.\d+-windows\.post\d+$)"));
    if (!expression.match(tag).hasMatch()) {
        fail(QStringLiteral("catalog_invalid"), QStringLiteral("未知 SageAttention Windows 正式发行标签格式"));
    }
}

bool isSageDownloadUrl(const QString& url, const QString& tag, const QString& name)
{
    const QUrl uri(url);
    if (!uri.isValid() || uri.scheme() != QStringLiteral("https")
        || uri.host() != QStringLiteral("github.com") || !uri.userInfo().isEmpty()) {
        return false;
    }
    if ((uri.hasQuery() && !uri.query().isEmpty()) || !uri.fragment().isEmpty()) {
        return false;
    }
    const QString decodedPath = QUrl::fromPercentEncoding(uri.path(QUrl::FullyEncoded).toUtf8());
    return decodedPath == QStringLiteral("/woct0rdho/SageAttention/releases/download/") + tag + QLatin1Char('/') + name;
}

void checkSageDownloadUrl(const QString& url, const QString& tag, const QString& name)
{
    if (!isSageDownloadUrl(url, tag, name)) {
        fail(QStringLiteral("catalog_invalid"), QStringLiteral("SageAttention 下载地址不是该官方 release 的对应附件"));
    }
}

bool isOfficialPypiUrl(const QString& url, const QString& name)
{
    const QUrl uri(url);
    if (!uri.isValid() || uri.scheme() != QStringLiteral("https")
        || uri.host() != QStringLiteral("files.pythonhosted.org") || !uri.userInfo().isEmpty()) {
        return false;
    }
    if ((uri.hasQuery() && !uri.query().isEmpty()) || !uri.fragment().isEmpty()) {
        return false;
    }
    const QString decodedLast = QUrl::fromPercentEncoding(
        uri.path(QUrl::FullyEncoded).section(QLatin1Char('/'), -1).toUtf8());
    return decodedLast == name;
}

std::optional<QPair<int, int>> parseCompatibility(const QString& readme, const SemVer& torch)
{
    static const QRegularExpression headerExpression(
        QStringLiteral(R"(^\|\s*PyTorch\s*\|\s*Triton\s*\|$)"));
    static const QRegularExpression rowExpression(
        QStringLiteral(R"(^\|\s*(\d+\.\d+)\s*\|\s*(\d+\.\d+)\s*\|$)"));
    bool inTable = false;
    bool foundHeader = false;
    std::optional<QPair<int, int>> result;
    const QStringList lines = readme.split(QLatin1Char('\n'));
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (headerExpression.match(line).hasMatch()) {
            inTable = true;
            foundHeader = true;
            continue;
        }
        if (!inTable) {
            continue;
        }
        if (!line.startsWith(QLatin1Char('|'))) {
            inTable = false;
            continue;
        }
        const auto row = rowExpression.match(line);
        if (!row.hasMatch()) {
            continue;
        }
        int rowTorchMajor = 0;
        int rowTorchMinor = 0;
        int rowTritonMajor = 0;
        int rowTritonMinor = 0;
        if (!parseMajorMinor(row.captured(1), &rowTorchMajor, &rowTorchMinor)
            || !parseMajorMinor(row.captured(2), &rowTritonMajor, &rowTritonMinor)) {
            continue;
        }
        if (rowTorchMajor != torch.major || rowTorchMinor != torch.minor) {
            continue;
        }
        const QPair<int, int> triton{rowTritonMajor, rowTritonMinor};
        if (result && *result != triton) {
            fail(QStringLiteral("catalog_invalid"), QStringLiteral("Triton Windows 兼容表存在冲突"));
        }
        result = triton;
    }
    if (!foundHeader) {
        fail(QStringLiteral("catalog_invalid"),
            QStringLiteral("官方 Windows readme 分支缺少 PyTorch→Triton 兼容表，不能猜测版本"));
    }
    return result;
}

QPair<int, int> torchMetadataMinor(const SemVer& torch, HttpClient& http)
{
    const QString version = QStringLiteral("%1.%2.%3").arg(torch.major).arg(torch.minor).arg(torch.patch);
    const QUrl url(QStringLiteral("https://pypi.org/pypi/torch/%1/json").arg(version));
    const HttpResult response = http.getOrThrow(url, QStringLiteral("torch-metadata"));
    const QJsonObject root = parseJsonObject(response.body, QStringLiteral("官方 PyPI Torch 元数据"));
    const QJsonValue infoValue = root.value(QStringLiteral("info"));
    if (!infoValue.isObject()) {
        fail(QStringLiteral("catalog_incomplete"),
            QStringLiteral("官方 PyPI Torch 元数据缺少 info"), true);
    }
    const QJsonObject info = infoValue.toObject();
    if (!info.value(QStringLiteral("version")).isString()
        || info.value(QStringLiteral("version")).toString() != version) {
        fail(QStringLiteral("catalog_incomplete"),
            QStringLiteral("官方 PyPI Torch 元数据版本缺失或与当前实际 PyTorch 不一致"), true);
    }
    const QJsonValue requirementsValue = info.value(QStringLiteral("requires_dist"));
    if (!requirementsValue.isArray()) {
        fail(QStringLiteral("catalog_incomplete"),
            QStringLiteral("官方 PyPI Torch 没有明确的 Triton 依赖，拒绝推算版本"), true);
    }
    static const QRegularExpression tritonNameExpression(
        QStringLiteral(R"(^triton(?=\s|[=~<>!(]|$))"));
    static const QRegularExpression pinExpression(
        QStringLiteral(R"(^triton\s*(?:\(\s*)?(==|~=)\s*(\d+\.\d+\.\d+)\s*\)?$)"));
    QStringList requirements;
    for (const QJsonValue& value : requirementsValue.toArray()) {
        if (!value.isString()) {
            fail(QStringLiteral("catalog_incomplete"),
                QStringLiteral("官方 PyPI Torch 依赖元数据无效"), true);
        }
        const QString requirement = value.toString().split(QLatin1Char(';')).first().trimmed();
        if (tritonNameExpression.match(requirement).hasMatch()) {
            requirements.append(requirement);
        }
    }
    if (requirements.size() != 1) {
        fail(QStringLiteral("catalog_incomplete"),
            QStringLiteral("官方 PyPI Torch Triton 依赖缺失或存在多个条件分支，不能确定唯一系列"), true);
    }
    const auto pin = pinExpression.match(requirements.first());
    SemVer required;
    if (!pin.hasMatch() || !parseSemVer(pin.captured(2), &required)) {
        fail(QStringLiteral("catalog_incomplete"),
            QStringLiteral("官方 PyPI Torch Triton 依赖不是唯一的 ==x.y.z 或 ~=x.y.z，拒绝猜测版本"), true);
    }
    return {required.major, required.minor};
}

bool allowsPython(const QString& spec, int pythonMinor)
{
    if (spec.trimmed().isEmpty()) {
        return true;
    }
    static const QRegularExpression clauseExpression(
        QStringLiteral(R"(^(>=|<=|==|!=|>|<)\s*(\d+\.\d+(?:\.\d+)?)$)"));
    const auto clauses = spec.split(QLatin1Char(','));
    for (const QString& rawClause : clauses) {
        const auto match = clauseExpression.match(rawClause.trimmed());
        if (!match.hasMatch()) {
            return false;
        }
        const QStringList parts = match.captured(2).split(QLatin1Char('.'));
        bool okMajor = false;
        bool okMinor = false;
        bool okPatch = true;
        const int boundMajor = parts[0].toInt(&okMajor);
        const int boundMinor = parts[1].toInt(&okMinor);
        const int boundPatch = parts.size() >= 3 ? parts[2].toInt(&okPatch) : 0;
        if (!okMajor || !okMinor || !okPatch) {
            return false;
        }
        const std::tuple<int, int, int> actual{3, pythonMinor, 0};
        const std::tuple<int, int, int> bound{boundMajor, boundMinor, boundPatch};
        const int comparison = actual < bound ? -1 : (actual > bound ? 1 : 0);
        const QString operation = match.captured(1);
        bool passes = false;
        if (operation == QStringLiteral(">=")) {
            passes = comparison >= 0;
        } else if (operation == QStringLiteral("<=")) {
            passes = comparison <= 0;
        } else if (operation == QStringLiteral(">")) {
            passes = comparison > 0;
        } else if (operation == QStringLiteral("<")) {
            passes = comparison < 0;
        } else if (operation == QStringLiteral("==")) {
            passes = comparison == 0;
        } else if (operation == QStringLiteral("!=")) {
            passes = comparison != 0;
        }
        if (!passes) {
            return false;
        }
    }
    return true;
}

struct Asset {
    QString name;
    QString url;
    std::optional<QString> hash;
};

struct Release {
    QString tag;
    QList<Asset> assets;
};

bool matchesSageWheel(const QString& name, const QString& tag, const QString& pythonTag,
    const SemVer& torch, int cudaMajor)
{
    static const QRegularExpression tagExpression(
        QStringLiteral(R"(^v(\d+\.\d+\.\d+)-windows\.post(\d+)$)"));
    const auto tagMatch = tagExpression.match(tag);
    if (!tagMatch.hasMatch()) {
        return false;
    }
    if (!name.startsWith(QStringLiteral("sageattention-") + tagMatch.captured(1) + QLatin1Char('+'))) {
        return false;
    }
    if (!name.contains(QStringLiteral(".post") + tagMatch.captured(2) + QStringLiteral("-cp"))) {
        return false;
    }
    static const QRegularExpression wheelExpression(QStringLiteral(
        R"(^sageattention-\d+\.\d+\.\d+\+cu(\d{2,3})torch(\d+\.\d+\.\d+)(andhigher)?\.post\d+-cp(3\d{2})-abi3-win_amd64\.whl$)"));
    const auto wheel = wheelExpression.match(name);
    if (!wheel.hasMatch()) {
        return false;
    }
    const QString cudaDigits = wheel.captured(1);
    if (cudaDigits.left(cudaDigits.size() - 1).toInt() != cudaMajor) {
        return false;
    }
    const int wheelPythonMinor = wheel.captured(4).mid(1).toInt();
    const int requestedPythonMinor = pythonTag.mid(3).toInt();
    if (wheelPythonMinor > requestedPythonMinor) {
        return false;
    }
    SemVer floor;
    if (!parseSemVer(wheel.captured(2), &floor)) {
        return false;
    }
    if (wheel.captured(3) == QStringLiteral("andhigher")) {
        const SemVer minimum{2, 10, 0};
        return compareSemVer(floor, minimum) >= 0 && compareSemVer(torch, floor) >= 0;
    }
    return compareSemVer(torch, floor) == 0;
}

QList<Asset> fetchWebAssets(HttpClient& http, const QString& tag)
{
    const HttpResult response = http.getOrThrow(
        QUrl(QStringLiteral("https://github.com/woct0rdho/SageAttention/releases/expanded_assets/") + tag),
        QStringLiteral("release-assets"));
    const QString html = QString::fromUtf8(response.body);
    static const QRegularExpression anchorExpression(QStringLiteral(R"(<a\s)"));
    if (!anchorExpression.match(html).hasMatch()) {
        fail(QStringLiteral("catalog_invalid"), QStringLiteral("GitHub expanded_assets 页面格式无效"));
    }
    static const QRegularExpression hrefExpression(QStringLiteral(R"(href\s*=\s*["']([^"']+)["'])"));
    static const QRegularExpression clipboardExpression(QStringLiteral(R"(<clipboard-copy\b[^>]*>)"));
    static const QRegularExpression labelExpression(QStringLiteral(R"(aria-label=["']([^"']*)["'])"));
    static const QRegularExpression valueExpression(
        QStringLiteral(R"(\bvalue=["']sha256:([a-fA-F0-9]{64})["'])"));

    QList<Asset> assets;
    QSet<QString> seen;
    auto linkIterator = hrefExpression.globalMatch(html);
    while (linkIterator.hasNext()) {
        const auto link = linkIterator.next();
        const QString href = decodeHtmlEntities(link.captured(1));
        const QUrl uri = QUrl(QStringLiteral("https://github.com")).resolved(QUrl(href));
        if (!uri.isValid()) {
            continue;
        }
        const QString name = QUrl::fromPercentEncoding(
            uri.path(QUrl::FullyEncoded).section(QLatin1Char('/'), -1).toUtf8());
        if (!name.endsWith(QStringLiteral("-win_amd64.whl"))) {
            continue;
        }
        checkSageDownloadUrl(uri.toString(), tag, name);
        std::optional<QString> hash;
        auto clipboardIterator = clipboardExpression.globalMatch(html);
        while (clipboardIterator.hasNext()) {
            const QString tagText = clipboardIterator.next().captured(0);
            const auto label = labelExpression.match(tagText);
            if (!label.hasMatch()) {
                continue;
            }
            if (decodeHtmlEntities(label.captured(1))
                != QStringLiteral("Copy to clipboard digest for ") + name) {
                continue;
            }
            const auto value = valueExpression.match(tagText);
            if (!value.hasMatch()) {
                fail(QStringLiteral("catalog_invalid"), QStringLiteral("GitHub wheel 摘要格式无效"));
            }
            const QString digest = value.captured(1);
            if (hash && hash->compare(digest, Qt::CaseInsensitive) != 0) {
                fail(QStringLiteral("catalog_invalid"), QStringLiteral("GitHub wheel 摘要冲突"));
            }
            hash = digest;
        }
        if (!seen.contains(name)) {
            seen.insert(name);
            assets.append(Asset{name, uri.toString(QUrl::FullyEncoded), hash});
        }
    }
    return assets;
}

Release fetchWebRelease(HttpClient& http, const AttentionCatalogProgress& progress)
{
    emitProgress(progress, QStringLiteral("release"), QStringLiteral("读取 SageAttention 官方 Atom 与发行页"));
    const HttpResult atomResponse = http.getOrThrow(
        QUrl(QStringLiteral("https://github.com/woct0rdho/SageAttention/releases.atom")),
        QStringLiteral("release-atom"));

    QStringList entryLinks;
    bool sawRoot = false;
    bool atomValid = false;
    {
        QXmlStreamReader xml(atomResponse.body);
        int depth = 0;
        int entryDepth = -1;
        while (!xml.atEnd()) {
            const auto token = xml.readNext();
            if (token == QXmlStreamReader::StartElement) {
                const QString name = xml.name().toString();
                const QString ns = xml.namespaceUri().toString();
                if (depth == 0) {
                    sawRoot = true;
                    if (name != QStringLiteral("feed")
                        || ns != QStringLiteral("http://www.w3.org/2005/Atom")) {
                        break;
                    }
                } else if (depth == 1 && name == QStringLiteral("entry")
                    && ns == QStringLiteral("http://www.w3.org/2005/Atom")) {
                    entryDepth = depth;
                } else if (entryDepth >= 0 && depth == entryDepth + 1
                    && name == QStringLiteral("link")
                    && ns == QStringLiteral("http://www.w3.org/2005/Atom")) {
                    const QString href = xml.attributes().value(QLatin1String("href")).toString();
                    if (!href.isEmpty()) {
                        entryLinks.append(href);
                    }
                }
                ++depth;
            } else if (token == QXmlStreamReader::EndElement) {
                --depth;
                if (entryDepth >= 0 && depth == entryDepth) {
                    entryDepth = -1;
                }
            }
        }
        atomValid = sawRoot && !xml.hasError();
    }
    if (!atomValid) {
        fail(QStringLiteral("catalog_invalid"), QStringLiteral("GitHub Atom 格式无效"));
    }

    const HttpResult latestResponse = http.getOrThrow(
        QUrl(QStringLiteral("https://github.com/woct0rdho/SageAttention/releases/latest")),
        QStringLiteral("release-latest"));
    const QUrl finalUrl = latestResponse.finalUrl;
    if (!finalUrl.isValid() || finalUrl.scheme() != QStringLiteral("https")
        || finalUrl.host() != QStringLiteral("github.com") || !finalUrl.userInfo().isEmpty()
        || !finalUrl.path(QUrl::FullyEncoded).startsWith(
            QStringLiteral("/woct0rdho/SageAttention/releases/tag/"))) {
        fail(QStringLiteral("catalog_invalid"),
            QStringLiteral("无法从 GitHub latest 官方重定向确认正式版标签"));
    }
    const QString decodedPath = QUrl::fromPercentEncoding(
        finalUrl.path(QUrl::FullyEncoded).toUtf8());
    const QString tag = decodedPath.section(QLatin1Char('/'), -1);
    checkTag(tag);
    if (!entryLinks.contains(QStringLiteral("https://github.com/woct0rdho/SageAttention/releases/tag/") + tag)) {
        fail(QStringLiteral("catalog_invalid"),
            QStringLiteral("latest 正式标签与官方 Atom 目录不一致，拒绝猜测"));
    }
    const QString html = QString::fromUtf8(latestResponse.body);
    static const QRegularExpression preReleaseExpression(QStringLiteral(R"(>\s*Pre-release\s*<)"));
    if (preReleaseExpression.match(html).hasMatch()) {
        fail(QStringLiteral("catalog_invalid"), QStringLiteral("官方发行页标记为预发布"));
    }
    return Release{tag, fetchWebAssets(http, tag)};
}

Release fetchLatestRelease(HttpClient& http, const AttentionCatalogProgress& progress)
{
    emitProgress(progress, QStringLiteral("release"), QStringLiteral("读取 SageAttention 官方发行目录"));
    const HttpResult response = http.get(
        QUrl(QStringLiteral("https://api.github.com/repos/woct0rdho/SageAttention/releases/latest")),
        QStringLiteral("release"));
    if (response.cancelled) {
        fail(QStringLiteral("cancelled"), QStringLiteral("已取消"));
    }
    if (response.timedOut) {
        fail(QStringLiteral("timeout"), QStringLiteral("官方发行目录请求超时"), true);
    }
    if (!response.ok) {
        if (response.status == 403 || response.status == 429) {
            return fetchWebRelease(http, progress);
        }
        fail(response.code.isEmpty() ? QStringLiteral("network_failed") : response.code,
            response.message, response.retryable);
    }
    const QJsonObject root = parseJsonObject(response.body, QStringLiteral("GitHub latest 发行"));
    const bool preRelease = requireBool(root, QStringLiteral("prerelease"), QStringLiteral("GitHub latest 发行"));
    const bool draft = requireBool(root, QStringLiteral("draft"), QStringLiteral("GitHub latest 发行"));
    if (preRelease || draft) {
        fail(QStringLiteral("catalog_invalid"), QStringLiteral("GitHub latest 返回预发布或草稿，拒绝安装"));
    }
    const QString tag = requireString(root, QStringLiteral("tag_name"), QStringLiteral("GitHub latest 发行"));
    checkTag(tag);
    const QJsonArray assetsArray = requireArray(root, QStringLiteral("assets"), QStringLiteral("GitHub latest 发行"));
    QList<Asset> assets;
    for (const QJsonValue& value : assetsArray) {
        if (!value.isObject()) {
            fail(QStringLiteral("catalog_invalid"), QStringLiteral("GitHub latest 发行附件格式无效"));
        }
        const QJsonObject item = value.toObject();
        const QString name = requireString(item, QStringLiteral("name"), QStringLiteral("GitHub 附件"));
        if (!name.endsWith(QStringLiteral("-win_amd64.whl"))) {
            continue;
        }
        const QString url = requireString(item, QStringLiteral("browser_download_url"), QStringLiteral("GitHub 附件"));
        checkSageDownloadUrl(url, tag, name);
        std::optional<QString> hash;
        const QJsonValue digestValue = item.value(QStringLiteral("digest"));
        if (!digestValue.isUndefined() && !digestValue.isNull()) {
            if (!digestValue.isString()) {
                fail(QStringLiteral("catalog_invalid"), QStringLiteral("GitHub 官方附件 digest 不是有效 SHA-256"));
            }
            const QString digest = digestValue.toString();
            if (!digest.isEmpty()) {
                if (!digest.startsWith(QStringLiteral("sha256:")) || !validSha256(digest.mid(7))) {
                    fail(QStringLiteral("catalog_invalid"), QStringLiteral("GitHub 官方附件 digest 不是有效 SHA-256"));
                }
                hash = digest.mid(7);
            }
        }
        assets.append(Asset{name, url, hash});
    }
    return Release{tag, assets};
}

AttentionWheel fetchTritonWheel(HttpClient& http, const AttentionCatalogProgress& progress,
    const QString& pythonTag, int pythonMinor, int tritonMajor, int tritonMinor)
{
    emitProgress(progress, QStringLiteral("triton"), QStringLiteral("读取 PyPI Triton 官方目录"));
    const HttpResult response = http.getOrThrow(
        QUrl(QStringLiteral("https://pypi.org/pypi/triton-windows/json")),
        QStringLiteral("triton"));
    const QJsonObject root = parseJsonObject(response.body, QStringLiteral("PyPI Triton 目录"));
    const QJsonValue releasesValue = root.value(QStringLiteral("releases"));
    if (!releasesValue.isObject()) {
        fail(QStringLiteral("catalog_invalid"), QStringLiteral("PyPI Triton 目录缺少 releases"));
    }

    struct ReleaseEntry {
        QString name;
        SemVer version;
        int post = 0;
        QJsonArray files;
    };
    static const QRegularExpression versionExpression(
        QStringLiteral(R"(^(\d+\.\d+\.\d+)(?:\.post(\d+))?$)"));
    QList<ReleaseEntry> versions;
    const QJsonObject releases = releasesValue.toObject();
    for (auto it = releases.constBegin(); it != releases.constEnd(); ++it) {
        const auto match = versionExpression.match(it.key());
        if (!match.hasMatch()) {
            continue;
        }
        SemVer version;
        if (!parseSemVer(match.captured(1), &version)) {
            continue;
        }
        if (version.major != tritonMajor || version.minor != tritonMinor) {
            continue;
        }
        if (!it.value().isArray()) {
            continue;
        }
        const int post = match.captured(2).isEmpty() ? 0 : match.captured(2).toInt();
        versions.append(ReleaseEntry{it.key(), version, post, it.value().toArray()});
    }
    std::sort(versions.begin(), versions.end(), [](const ReleaseEntry& left, const ReleaseEntry& right) {
        const int comparison = compareSemVer(left.version, right.version);
        if (comparison != 0) {
            return comparison > 0;
        }
        return left.post > right.post;
    });

    static const QRegularExpression wheelExpression(QStringLiteral(
        R"(^triton_windows-(\d+\.\d+\.\d+(?:\.post\d+)?)-(cp3\d{2})-(cp3\d{2}|abi3)-win_amd64\.whl$)"));
    for (const ReleaseEntry& version : versions) {
        for (const QJsonValue& fileValue : version.files) {
            if (!fileValue.isObject()) {
                continue;
            }
            const QJsonObject file = fileValue.toObject();
            const QString packageType = requireString(file, QStringLiteral("packagetype"),
                QStringLiteral("PyPI Triton wheel"));
            if (packageType != QStringLiteral("bdist_wheel")) {
                continue;
            }
            if (requireBool(file, QStringLiteral("yanked"), QStringLiteral("PyPI Triton wheel"))) {
                continue;
            }
            const QString name = requireString(file, QStringLiteral("filename"),
                QStringLiteral("PyPI Triton wheel"));
            const auto wheel = wheelExpression.match(name);
            if (!wheel.hasMatch() || wheel.captured(1) != version.name) {
                continue;
            }
            const QString wheelPythonTag = wheel.captured(2);
            const QString wheelAbiTag = wheel.captured(3);
            if (wheelAbiTag == QStringLiteral("abi3")) {
                if (wheelPythonTag.mid(3).toInt() > pythonMinor) {
                    continue;
                }
            } else if (wheelPythonTag != pythonTag || wheelAbiTag != pythonTag) {
                continue;
            }
            QString requiresPython;
            const QJsonValue requiresValue = file.value(QStringLiteral("requires_python"));
            if (!requiresValue.isUndefined() && !requiresValue.isNull()) {
                if (!requiresValue.isString()) {
                    fail(QStringLiteral("catalog_invalid"),
                        QStringLiteral("PyPI Triton wheel requires_python 无效"));
                }
                requiresPython = requiresValue.toString();
            }
            if (!allowsPython(requiresPython, pythonMinor)) {
                continue;
            }
            const QString url = requireString(file, QStringLiteral("url"),
                QStringLiteral("PyPI Triton wheel"));
            if (!isOfficialPypiUrl(url, name)) {
                fail(QStringLiteral("catalog_invalid"),
                    QStringLiteral("Triton wheel 不是官方 PyPI 对应下载地址"));
            }
            const QJsonValue digestsValue = file.value(QStringLiteral("digests"));
            if (!digestsValue.isObject()) {
                fail(QStringLiteral("catalog_invalid"),
                    QStringLiteral("PyPI Triton wheel 缺少有效 SHA-256"));
            }
            const QJsonValue shaValue = digestsValue.toObject().value(QStringLiteral("sha256"));
            if (!shaValue.isString() || !validSha256(shaValue.toString())) {
                fail(QStringLiteral("catalog_invalid"),
                    QStringLiteral("PyPI Triton wheel 缺少有效 SHA-256"));
            }
            return AttentionWheel{name, url, shaValue.toString().toLower()};
        }
    }
    fail(QStringLiteral("unsupported"),
        QStringLiteral("PyPI 没有适配 %1/Windows x64 的稳定 Triton %2.%3 wheel"
                       "（不接受源码包、其他平台、撤回或预发布版本）")
            .arg(pythonTag).arg(tritonMajor).arg(tritonMinor));
}

void validateWheels(const QList<AttentionWheel>& wheels)
{
    if (wheels.size() != 2) {
        fail(QStringLiteral("catalog_invalid"),
            QStringLiteral("目录必须提供精确匹配的 SageAttention 和 Triton 两个 wheel"));
    }
    QSet<QString> names;
    int sageCount = 0;
    int tritonCount = 0;
    for (const AttentionWheel& wheel : wheels) {
        const QString lowerName = wheel.name.toLower();
        if (names.contains(lowerName)) {
            fail(QStringLiteral("catalog_invalid"),
                QStringLiteral("目录必须提供精确匹配的 SageAttention 和 Triton 两个 wheel"));
        }
        names.insert(lowerName);
        if (wheel.name.startsWith(QStringLiteral("sageattention-"), Qt::CaseInsensitive)) {
            ++sageCount;
        } else if (wheel.name.startsWith(QStringLiteral("triton"), Qt::CaseInsensitive)) {
            ++tritonCount;
        }
        if (wheel.name.isEmpty() || wheel.name.contains(QLatin1Char('/'))
            || wheel.name.contains(QLatin1Char('\\')) || wheel.name.contains(QLatin1Char(':'))
            || !wheel.name.endsWith(QStringLiteral(".whl"), Qt::CaseInsensitive)) {
            fail(QStringLiteral("catalog_invalid"), QStringLiteral("wheel 名称无效"));
        }
        const QUrl url(wheel.url);
        if (!url.isValid() || url.scheme() != QStringLiteral("https") || !validSha256(wheel.sha256)) {
            fail(QStringLiteral("catalog_invalid"), QStringLiteral("wheel 地址或 SHA-256 无效"));
        }
    }
    if (sageCount != 1 || tritonCount != 1) {
        fail(QStringLiteral("catalog_invalid"),
            QStringLiteral("目录必须提供精确匹配的 SageAttention 和 Triton 两个 wheel"));
    }
}

bool isSupportedCapability(const QString& capability)
{
    static const QSet<QString> supported{
        QStringLiteral("7.5"),
        QStringLiteral("8.0"),
        QStringLiteral("8.6"),
        QStringLiteral("8.7"),
        QStringLiteral("8.9"),
        QStringLiteral("9.0"),
        QStringLiteral("12.0"),
    };
    return supported.contains(capability);
}

} // namespace

AttentionCatalogResult selectAttentionWheels(
    const AttentionCatalogRequest& request,
    AttentionCatalogCancelled cancelled,
    AttentionCatalogProgress progress)
{
    AttentionCatalogResult result;
    try {
        if (isCancelled(cancelled)) {
            fail(QStringLiteral("cancelled"), QStringLiteral("已取消"));
        }

        static const QRegularExpression pythonTagExpression(QStringLiteral(R"(^cp3\d{2}$)"));
        const auto pythonTagMatch = pythonTagExpression.match(request.pythonTag);
        if (!pythonTagMatch.hasMatch()) {
            fail(QStringLiteral("unsupported"),
                QStringLiteral("SageAttention Windows wheel 需要普通 CPython >=3.10（不接受未知或自由线程 ABI）"));
        }
        const int pythonMinor = request.pythonTag.mid(3).toInt();
        if (pythonMinor < 10) {
            fail(QStringLiteral("unsupported"),
                QStringLiteral("SageAttention Windows wheel 需要普通 CPython >=3.10（不接受未知或自由线程 ABI）"));
        }

        static const QRegularExpression torchVersionExpression(
            QStringLiteral(R"(^(\d+\.\d+\.\d+)(?:\+cu(\d{2,3}))?$)"));
        const auto torchMatch = torchVersionExpression.match(request.torchVersion);
        SemVer torch;
        SemVer cuda;
        if (!torchMatch.hasMatch() || !parseSemVer(torchMatch.captured(1), &torch)
            || !parseCudaRuntime(request.cudaRuntime, &cuda)
            || (cuda.major != 12 && cuda.major != 13)) {
            fail(QStringLiteral("unsupported"),
                QStringLiteral("需要已检测的正式 PyTorch 和 CUDA 12/13 配套运行时版本"));
        }
        if (!torchMatch.captured(2).isEmpty()) {
            const QString digits = torchMatch.captured(2);
            if (digits.left(digits.size() - 1).toInt() != cuda.major) {
                fail(QStringLiteral("unsupported"),
                    QStringLiteral("PyTorch 构建 CUDA 主版本与实测运行时不一致"));
            }
        }

        if (request.caps.isEmpty()) {
            fail(QStringLiteral("unsupported"),
                QStringLiteral("GPU 计算能力未知或 SageAttention 官方 Windows wheel 未包含所有显卡架构；不提供源码包替代"));
        }
        for (const QString& capability : request.caps) {
            if (!isSupportedCapability(capability)) {
                fail(QStringLiteral("unsupported"),
                    QStringLiteral("GPU 计算能力未知或 SageAttention 官方 Windows wheel 未包含所有显卡架构；不提供源码包替代"));
            }
        }
        const bool turing = request.caps.contains(QStringLiteral("7.5"));
        const bool blackwell = request.caps.contains(QStringLiteral("12.0"));
        if (blackwell && (compareSemVer(torch, SemVer{2, 7, 0}) < 0
                || compareSemVer(cuda, SemVer{12, 8, 0}) < 0)) {
            fail(QStringLiteral("unsupported"),
                QStringLiteral("Blackwell 需要 PyTorch >=2.7 和 CUDA >=12.8"));
        }

        const int timeoutMs = request.timeoutMs <= 0
            ? kDefaultTimeoutMs
            : std::min(request.timeoutMs, kMaxTimeoutMs);
        const Deadline deadline(timeoutMs);
        HttpClient http(request.proxy, deadline, cancelled, progress);

        emitProgress(progress, QStringLiteral("compatibility"), QStringLiteral("读取官方 Triton Windows 兼容表"));
        const HttpResult readmeResponse = http.getOrThrow(
            QUrl(QString::fromLatin1(kReadme)), QStringLiteral("compatibility"));
        const std::optional<QPair<int, int>> fromReadme = parseCompatibility(
            QString::fromUtf8(readmeResponse.body), torch);
        const QPair<int, int> tritonMinor = fromReadme
            ? *fromReadme
            : torchMetadataMinor(torch, http);
        const int tritonMajorNumber = tritonMinor.first;
        const int tritonMinorNumber = tritonMinor.second;
        const bool tritonAtLeast33 = tritonMajorNumber > 3
            || (tritonMajorNumber == 3 && tritonMinorNumber >= 3);
        if (turing && tritonAtLeast33) {
            fail(QStringLiteral("unsupported"),
                QStringLiteral("Turing 仅支持 Triton <=3.2，当前 PyTorch 官方映射不兼容；不会降级 PyTorch"));
        }
        if (blackwell && !tritonAtLeast33) {
            fail(QStringLiteral("unsupported"), QStringLiteral("Blackwell 需要 Triton >=3.3"));
        }

        const Release release = fetchLatestRelease(http, progress);
        QList<Asset> matching;
        for (const Asset& asset : release.assets) {
            if (matchesSageWheel(asset.name, release.tag, request.pythonTag, torch, cuda.major)) {
                matching.append(asset);
            }
        }
        std::sort(matching.begin(), matching.end(), [](const Asset& left, const Asset& right) {
            const bool leftAndHigher = left.name.contains(QStringLiteral("andhigher"));
            const bool rightAndHigher = right.name.contains(QStringLiteral("andhigher"));
            if (leftAndHigher != rightAndHigher) {
                return leftAndHigher;
            }
            return left.name < right.name;
        });
        if (matching.isEmpty()) {
            fail(QStringLiteral("unsupported"),
                QStringLiteral("SageAttention 最新正式发行没有匹配 Python、Torch、CUDA 主版本的 Windows wheel；不降级 PyTorch"));
        }
        Asset sage = matching.first();
        if (!sage.hash) {
            emitProgress(progress, QStringLiteral("release-assets"),
                QStringLiteral("读取 SageAttention 官方附件摘要"));
            const QList<Asset> verified = fetchWebAssets(http, release.tag);
            int matches = 0;
            Asset found;
            for (const Asset& asset : verified) {
                if (asset.name == sage.name && asset.url == sage.url) {
                    ++matches;
                    found = asset;
                }
            }
            if (matches != 1) {
                fail(QStringLiteral("catalog_incomplete"),
                    QStringLiteral("SageAttention 附件缺少官方 SHA-256"), true);
            }
            sage = found;
        }
        if (!sage.hash || !validSha256(*sage.hash)) {
            fail(QStringLiteral("catalog_invalid"), QStringLiteral("SageAttention 官方附件 SHA-256 无效"));
        }

        const AttentionWheel triton = fetchTritonWheel(
            http, progress, request.pythonTag, pythonMinor, tritonMajorNumber, tritonMinorNumber);
        const AttentionWheel sageWheel{sage.name, sage.url, sage.hash->toLower()};
        result.wheels = {sageWheel, triton};
        validateWheels(result.wheels);
        result.ok = true;
        result.message = QStringLiteral("已选择 SageAttention 与 Triton 官方 Windows x64 wheel");
        emitProgress(progress, QStringLiteral("selected"), result.message);
        return result;
    } catch (const CatalogError& error) {
        AttentionCatalogResult failure;
        failure.ok = false;
        failure.code = error.code;
        failure.message = error.message;
        failure.retryable = error.retryable;
        return failure;
    } catch (const std::exception& error) {
        AttentionCatalogResult failure;
        failure.ok = false;
        failure.code = QStringLiteral("internal_error");
        failure.message = QStringLiteral("SageAttention 目录选择失败：") + QString::fromUtf8(error.what());
        return failure;
    } catch (...) {
        AttentionCatalogResult failure;
        failure.ok = false;
        failure.code = QStringLiteral("internal_error");
        failure.message = QStringLiteral("SageAttention 目录选择失败");
        return failure;
    }
}

QJsonObject attentionWheelsToJson(const AttentionCatalogResult& result)
{
    QJsonArray wheels;
    for (const AttentionWheel& wheel : result.wheels) {
        wheels.append(QJsonObject{
            {QStringLiteral("name"), wheel.name},
            {QStringLiteral("url"), wheel.url},
            {QStringLiteral("sources"), QJsonArray{wheel.url}},
            {QStringLiteral("sha256"), wheel.sha256},
        });
    }
    return QJsonObject{
        {QStringLiteral("ok"), result.ok},
        {QStringLiteral("wheels"), wheels},
        {QStringLiteral("code"), result.code},
        {QStringLiteral("message"), result.message},
        {QStringLiteral("retryable"), result.retryable},
    };
}

QStringList attentionCatalogOperations()
{
    return {QStringLiteral("attention.catalog.wheels")};
}

} // namespace cj::native
