#include "cj/business/tela/tela_service.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>

#include <algorithm>

namespace cj::tela {

namespace {

QMap<QString, QString> responseHeaders(QNetworkReply* reply)
{
    QMap<QString, QString> result;
    for (const QNetworkReply::RawHeaderPair& pair : reply->rawHeaderPairs())
        result.insert(QString::fromLatin1(pair.first).toLower(),
            QString::fromUtf8(pair.second));
    return result;
}

QString bodyErrorMessage(const QByteArray& body)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error == QJsonParseError::NoError) {
        const QVariant scalar = document.toVariant();
        if (scalar.metaType().id() == QMetaType::QString)
            return scalar.toString();
        if (document.isObject()) {
            QJsonValue value = document.object();
            const QJsonObject object = document.object();
            if (object.value(QStringLiteral("error")).isObject())
                value = object.value(QStringLiteral("error"));
            if (value.isObject()) {
                const QString message = value.toObject().value(QStringLiteral("message")).toString();
                if (!message.isEmpty())
                    return message;
            }
        }
    }
    return QString::fromUtf8(body).trimmed();
}

QString normalizeEndpoint(const QUrl& endpoint)
{
    QString value = endpoint.toString(QUrl::FullyEncoded);
    if (!value.endsWith(QLatin1Char('/')))
        value += QLatin1Char('/');
    return value;
}

} // namespace

TelaHttpResult TelaHttpPort::download(const TelaHttpRequest& request,
    const QString& destination, qint64 maxBytes, TelaCancelled cancelled)
{
    TelaHttpResult result = this->request(request, std::move(cancelled));
    if (!result.networkOk())
        return result;
    if (maxBytes > 0 && result.body.size() > maxBytes) {
        result.error = QStringLiteral("Tela 下载内容超过允许大小。");
        return result;
    }
    QFile file(destination);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        result.error = QStringLiteral("无法写入 Tela 下载文件。");
        return result;
    }
    if (file.write(result.body) != result.body.size()) {
        result.error = QStringLiteral("无法完整写入 Tela 下载文件。");
        file.close();
        QFile::remove(destination);
        return result;
    }
    file.close();
    result.body.clear();
    return result;
}

struct QtTelaHttpPort::Impl {
    QNetworkAccessManager manager;

    TelaHttpResult execute(const TelaHttpRequest& request, const QString& destination,
        qint64 maxBytes, TelaCancelled cancelled)
    {
        TelaHttpResult result;
        if (!request.url.isValid() || request.url.isEmpty()) {
            result.error = QStringLiteral("Tela HTTP 地址无效。");
            return result;
        }
        result.effectiveUrl = request.url;
        QNetworkRequest networkRequest(request.url);
        networkRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
            QNetworkRequest::NoLessSafeRedirectPolicy);
        networkRequest.setMaximumRedirectsAllowed(5);
        networkRequest.setRawHeader("User-Agent", "ChuangJie-Launcher-Tela/1.0");
        for (auto it = request.headers.cbegin(); it != request.headers.cend(); ++it)
            networkRequest.setRawHeader(it.key().toUtf8(), it.value().toUtf8());

        QNetworkReply* reply = nullptr;
        const QByteArray method = request.method.toUpper();
        if (method == QByteArrayLiteral("GET"))
            reply = manager.get(networkRequest);
        else if (method == QByteArrayLiteral("HEAD"))
            reply = manager.head(networkRequest);
        else if (method == QByteArrayLiteral("DELETE"))
            reply = manager.deleteResource(networkRequest);
        else
            reply = manager.sendCustomRequest(networkRequest, method, request.body);

        std::unique_ptr<QFile> file;
        if (!destination.isEmpty()) {
            file = std::make_unique<QFile>(destination);
            if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                result.error = QStringLiteral("无法创建 Tela 下载文件。");
                delete reply;
                return result;
            }
        }

        QEventLoop loop;
        QTimer timeout;
        QTimer cancelPoll;
        bool timedOut = false;
        bool wasCancelled = false;
        bool tooLarge = false;
        qint64 received = 0;
        timeout.setSingleShot(true);
        timeout.setInterval(std::max(1, request.timeoutMs));
        cancelPoll.setInterval(100);
        QObject::connect(&timeout, &QTimer::timeout, &loop, [&]() {
            timedOut = true;
            reply->abort();
        });
        QObject::connect(&cancelPoll, &QTimer::timeout, &loop, [&]() {
            if (cancelled && cancelled()) {
                wasCancelled = true;
                reply->abort();
            }
        });
        QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&]() {
            const QByteArray chunk = reply->readAll();
            if (chunk.isEmpty())
                return;
            received += chunk.size();
            if (maxBytes > 0 && received > maxBytes) {
                tooLarge = true;
                reply->abort();
                return;
            }
            if (file) {
                if (file->write(chunk) != chunk.size()) {
                    result.error = QStringLiteral("无法完整写入 Tela 下载文件。");
                    reply->abort();
                }
            } else {
                result.body.append(chunk);
            }
        });
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        timeout.start();
        cancelPoll.start();
        loop.exec();
        timeout.stop();
        cancelPoll.stop();

        const QByteArray remaining = reply->readAll();
        if (!remaining.isEmpty() && !tooLarge && result.error.isEmpty()) {
            received += remaining.size();
            if (maxBytes > 0 && received > maxBytes) {
                tooLarge = true;
            } else if (file) {
                if (file->write(remaining) != remaining.size())
                    result.error = QStringLiteral("无法完整写入 Tela 下载文件。");
            } else {
                result.body.append(remaining);
            }
        }
        result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        result.effectiveUrl = reply->url();
        result.headers = responseHeaders(reply);
        result.timedOut = timedOut;
        result.cancelled = wasCancelled;
        if (timedOut) {
            result.error = QStringLiteral("Tela 网络请求超时。");
        } else if (wasCancelled) {
            result.error = QStringLiteral("Tela 网络请求已取消。");
        } else if (tooLarge) {
            result.error = QStringLiteral("Tela 响应超过允许大小。");
        } else if (reply->error() != QNetworkReply::NoError && result.status == 0) {
            result.error = reply->errorString();
        }
        if (file) {
            if (file->flush() != true)
                result.error = QStringLiteral("无法刷新 Tela 下载文件。");
            file->close();
        }
        if (!result.error.isEmpty() && !destination.isEmpty())
            QFile::remove(destination);
        delete reply;
        return result;
    }
};

QtTelaHttpPort::QtTelaHttpPort()
    : impl_(std::make_unique<Impl>())
{
}

QtTelaHttpPort::~QtTelaHttpPort() = default;

TelaHttpResult QtTelaHttpPort::request(const TelaHttpRequest& request, TelaCancelled cancelled)
{
    return impl_->execute(request, {}, request.maxResponseBytes, std::move(cancelled));
}

TelaHttpResult QtTelaHttpPort::download(const TelaHttpRequest& request,
    const QString& destination, qint64 maxBytes, TelaCancelled cancelled)
{
    const QString parent = QFileInfo(destination).absolutePath();
    if (!QDir().mkpath(parent)) {
        TelaHttpResult result;
        result.error = QStringLiteral("无法创建 Tela 下载目录。");
        return result;
    }
    return impl_->execute(request, destination, maxBytes, std::move(cancelled));
}

struct QtTelaDownloadPort::Impl {
    QNetworkAccessManager manager;
};

QtTelaDownloadPort::QtTelaDownloadPort()
    : impl_(std::make_unique<Impl>())
{
}

QtTelaDownloadPort::~QtTelaDownloadPort() = default;

TelaDownloadResult QtTelaDownloadPort::download(const QUrl& source, const QString& destination,
    const QByteArray& expectedSha256, std::optional<qint64> expectedSize,
    TelaDownloadProgress progress, TelaCancelled cancelled)
{
    TelaDownloadResult result;
    if (!source.isValid() || (source.scheme() != QStringLiteral("http")
                                 && source.scheme() != QStringLiteral("https"))) {
        result.error = QStringLiteral("Tela 下载地址必须是 HTTP 或 HTTPS。");
        return result;
    }
    const QString parent = QFileInfo(destination).absolutePath();
    if (!QDir().mkpath(parent)) {
        result.error = QStringLiteral("无法创建 Tela 下载目录。");
        return result;
    }
    QFile file(destination);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        result.error = QStringLiteral("无法创建 Tela 下载文件。");
        return result;
    }
    QNetworkRequest request(source);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
        QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(5);
    request.setRawHeader("User-Agent", "ChuangJie-Launcher-Tela/1.0");
    QNetworkReply* reply = impl_->manager.get(request);
    QEventLoop loop;
    QTimer timeout;
    QTimer cancelPoll;
    bool timedOut = false;
    bool wasCancelled = false;
    bool writeFailed = false;
    qint64 received = 0;
    const std::optional<qint64> total = reply->hasRawHeader("Content-Length")
        ? std::optional<qint64>(reply->rawHeader("Content-Length").toLongLong())
        : std::nullopt;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    timeout.setSingleShot(true);
    timeout.setInterval(10 * 60 * 1000);
    cancelPoll.setInterval(100);
    QObject::connect(&timeout, &QTimer::timeout, &loop, [&]() {
        timedOut = true;
        reply->abort();
    });
    QObject::connect(&cancelPoll, &QTimer::timeout, &loop, [&]() {
        if (cancelled && cancelled()) {
            wasCancelled = true;
            reply->abort();
        }
    });
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&]() {
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty())
            return;
        if (file.write(chunk) != chunk.size()) {
            writeFailed = true;
            reply->abort();
            return;
        }
        hash.addData(chunk);
        received += chunk.size();
        if (progress)
            progress(received, total);
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timeout.start();
    cancelPoll.start();
    loop.exec();
    timeout.stop();
    cancelPoll.stop();
    const QByteArray remaining = reply->readAll();
    if (!remaining.isEmpty() && !writeFailed) {
        if (file.write(remaining) != remaining.size()) {
            writeFailed = true;
        } else {
            hash.addData(remaining);
            received += remaining.size();
            if (progress)
                progress(received, total);
        }
    }
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError networkError = reply->error();
    const QString networkMessage = reply->errorString();
    delete reply;
    file.close();
    if (timedOut) {
        result.error = QStringLiteral("Tela 组件下载超时。");
    } else if (wasCancelled) {
        result.error = QStringLiteral("Tela 组件下载已取消。");
    } else if (writeFailed) {
        result.error = QStringLiteral("无法完整写入 Tela 组件文件。");
    } else if (networkError != QNetworkReply::NoError || status < 200 || status >= 300) {
        result.error = status > 0 ? QStringLiteral("Tela 组件下载返回 HTTP %1。").arg(status)
                                  : networkMessage;
    } else if (expectedSize.has_value() && received != *expectedSize) {
        result.error = QStringLiteral("Tela 组件下载大小与 Release 元数据不一致。");
    }
    if (result.error.isEmpty() && !expectedSha256.isEmpty()) {
        result.sha256 = hash.result().toHex();
        if (result.sha256.compare(expectedSha256, Qt::CaseInsensitive) != 0)
            result.error = QStringLiteral("Tela 组件 SHA-256 校验失败。");
    } else if (result.error.isEmpty()) {
        result.sha256 = hash.result().toHex();
    }
    if (!result.error.isEmpty())
        QFile::remove(destination);
    result.bytes = received;
    result.ok = result.error.isEmpty();
    return result;
}

TelaClient::TelaClient(TelaHttpPort& http, QUrl endpoint, QByteArray apiKey)
    : http_(http)
    , endpoint_(QUrl(normalizeEndpoint(endpoint)))
    , apiKey_(std::move(apiKey))
{
}

QString TelaClient::sanitize(const QString& value) const
{
    QString result = value;
    if (!apiKey_.isEmpty())
        result.replace(QString::fromUtf8(apiKey_), QStringLiteral("***"));
    if (result.size() > 2000)
        result = result.left(2000) + QStringLiteral("…");
    return result;
}

TelaError TelaClient::validateJobId(const QString& id)
{
    if (id.isEmpty() || id.size() > 160)
        return failure(QStringLiteral("invalid_job_id"), QStringLiteral("Tela 任务 ID 无效。"));
    for (const QChar ch : id) {
        if (!ch.isLetterOrNumber() && ch != QLatin1Char('_') && ch != QLatin1Char('-'))
            return failure(QStringLiteral("invalid_job_id"), QStringLiteral("Tela 任务 ID 无效。"));
        if (ch.unicode() > 127)
            return failure(QStringLiteral("invalid_job_id"), QStringLiteral("Tela 任务 ID 无效。"));
    }
    return {};
}

QString TelaClient::urlFor(const QString& path) const
{
    QUrl relative(path);
    return endpoint_.resolved(relative).toString(QUrl::FullyEncoded);
}

TelaHttpResult TelaClient::get(const QString& path, int timeoutMs, qint64 maxBytes,
    TelaCancelled cancelled) const
{
    TelaHttpRequest request;
    request.url = QUrl(urlFor(path));
    request.timeoutMs = timeoutMs;
    request.maxResponseBytes = maxBytes;
    request.headers.insert(QStringLiteral("Accept"), QStringLiteral("application/json"));
    if (!apiKey_.isEmpty())
        request.headers.insert(QStringLiteral("Authorization"),
            QStringLiteral("Bearer ") + QString::fromUtf8(apiKey_));
    return http_.request(request, std::move(cancelled));
}

TelaHttpResult TelaClient::post(const QString& path, const QByteArray& body, int timeoutMs,
    qint64 maxBytes, TelaCancelled cancelled) const
{
    TelaHttpRequest request;
    request.method = QByteArrayLiteral("POST");
    request.url = QUrl(urlFor(path));
    request.body = body;
    request.timeoutMs = timeoutMs;
    request.maxResponseBytes = maxBytes;
    request.headers.insert(QStringLiteral("Accept"), QStringLiteral("application/json"));
    request.headers.insert(QStringLiteral("Content-Type"), QStringLiteral("application/json"));
    if (!apiKey_.isEmpty())
        request.headers.insert(QStringLiteral("Authorization"),
            QStringLiteral("Bearer ") + QString::fromUtf8(apiKey_));
    return http_.request(request, std::move(cancelled));
}

TelaHttpResult TelaClient::remove(const QString& path, int timeoutMs,
    TelaCancelled cancelled) const
{
    TelaHttpRequest request;
    request.method = QByteArrayLiteral("DELETE");
    request.url = QUrl(urlFor(path));
    request.timeoutMs = timeoutMs;
    request.maxResponseBytes = 1024 * 1024;
    request.headers.insert(QStringLiteral("Accept"), QStringLiteral("application/json"));
    if (!apiKey_.isEmpty())
        request.headers.insert(QStringLiteral("Authorization"),
            QStringLiteral("Bearer ") + QString::fromUtf8(apiKey_));
    return http_.request(request, std::move(cancelled));
}

TelaError TelaClient::ensureSuccess(const TelaHttpResult& response, const QString& action) const
{
    if (!response.networkOk()) {
        if (response.cancelled)
            return failure(QStringLiteral("cancelled"), action + QStringLiteral("已取消。"));
        if (response.timedOut)
            return failure(QStringLiteral("timeout"), action + QStringLiteral("超时。"));
        return failure(QStringLiteral("network_error"),
            action + QStringLiteral("失败：") + sanitize(response.error));
    }
    if (response.status >= 200 && response.status < 300)
        return {};
    const QString detail = sanitize(bodyErrorMessage(response.body));
    QString code = QStringLiteral("http_error");
    if (response.status == 401 || response.status == 403)
        code = QStringLiteral("unauthorized");
    else if (response.status == 404)
        code = QStringLiteral("not_found");
    else if (response.status >= 500)
        code = QStringLiteral("server_error");
    return failure(code, QStringLiteral("%1（HTTP %2）：%3")
                              .arg(action)
                              .arg(response.status)
                              .arg(detail));
}

TelaError TelaClient::checkStatus(TelaCancelled cancelled, TelaServerStatus* status) const
{
    if (status == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 状态输出为空。"));
    const TelaHttpResult health = get(QStringLiteral("health"), 10'000, 1024 * 1024, cancelled);
    const TelaHttpResult ready = get(QStringLiteral("readyz"), 10'000, 1024 * 1024, cancelled);
    TelaServerStatus parsed;
    QString version;
    if (health.success()) {
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(health.body, &parseError);
        if (parseError.error == QJsonParseError::NoError && document.isObject())
            version = document.object().value(QStringLiteral("version")).toString();
    }
    parsed.healthy = health.success() && !version.isEmpty();
    parsed.ready = ready.success() && !version.isEmpty();
    if (!version.isEmpty())
        parsed.version = version;
    parsed.detail = sanitize(QString::fromUtf8(ready.body).trimmed().left(512));
    *status = parsed;
    return {};
}

TelaError TelaClient::listModels(TelaCancelled cancelled, QVector<TelaModelInfo>* models) const
{
    if (models == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 模型输出为空。"));
    const TelaHttpResult response = get(QStringLiteral("v1/models"), 20'000,
        4LL * 1024 * 1024, cancelled);
    if (auto error = ensureSuccess(response, QStringLiteral("读取 Tela 模型失败")); !error.ok)
        return error;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(response.body, &parseError);
    if (parseError.error != QJsonParseError::NoError)
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 模型响应不是有效 JSON。"));
    QJsonArray values;
    if (document.isObject()
        && document.object().value(QStringLiteral("data")).isArray()) {
        values = document.object().value(QStringLiteral("data")).toArray();
    } else if (document.isArray()) {
        values = document.array();
    } else {
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 模型响应缺少 data 数组。"));
    }
    QVector<TelaModelInfo> parsed;
    for (const QJsonValue& value : values) {
        if (!value.isObject())
            continue;
        const QJsonObject object = value.toObject();
        const QString id = object.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty())
            continue;
        TelaModelInfo model;
        model.id = id;
        model.name = object.value(QStringLiteral("name")).toString(id);
        model.family = object.value(QStringLiteral("family")).toString();
        const QJsonObject capabilities = object.value(QStringLiteral("capabilities")).toObject();
        for (auto it = capabilities.begin(); it != capabilities.end(); ++it) {
            if (it.value().toBool())
                model.capabilities.append(it.key());
        }
        model.isUpscaler = object.value(QStringLiteral("upscaler")).toBool();
        parsed.append(model);
    }
    *models = parsed;
    return {};
}

TelaError TelaClient::submitVideo(const TelaRenderRequest& request, TelaCancelled cancelled,
    TelaJobState* job) const
{
    if (job == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 任务输出为空。"));
    if (auto error = TelaRequestPolicy::validate(request); !error.ok)
        return error;
    const QByteArray body = QJsonDocument(TelaRequestPolicy::buildPayload(request))
                                .toJson(QJsonDocument::Compact);
    const TelaHttpResult response = post(QStringLiteral("v1/videos"), body, 30'000,
        4LL * 1024 * 1024, cancelled);
    if (auto error = ensureSuccess(response, QStringLiteral("Tela 视频任务提交失败")); !error.ok)
        return error;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(response.body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 任务响应不是有效 JSON。"));
    return parseJob(document.object(), {}, false, job);
}

TelaError TelaClient::getJob(const QString& id, TelaCancelled cancelled, TelaJobState* job) const
{
    if (job == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 任务输出为空。"));
    if (auto error = validateJobId(id); !error.ok)
        return error;
    const TelaHttpResult response = get(
        QStringLiteral("v1/videos/%1").arg(QString::fromUtf8(QUrl::toPercentEncoding(id))),
        20'000, 4LL * 1024 * 1024, cancelled);
    if (auto error = ensureSuccess(response, QStringLiteral("读取 Tela 视频任务失败")); !error.ok)
        return error;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(response.body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 任务响应不是有效 JSON。"));
    return parseJob(document.object(), id, true, job);
}

TelaError TelaClient::parseJob(const QJsonObject& object, const QString& fallbackId,
    bool requireProgress, TelaJobState* job) const
{
    TelaJobState parsed;
    parsed.id = object.value(QStringLiteral("id")).toString().trimmed();
    if (parsed.id.isEmpty() && !fallbackId.isEmpty())
        parsed.id = fallbackId;
    if (parsed.id.isEmpty())
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 响应缺少视频任务 ID。"));
    if (auto error = validateJobId(parsed.id); !error.ok)
        return error;
    if (!fallbackId.isEmpty() && parsed.id != fallbackId)
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 返回了另一项视频任务。"));
    if (object.value(QStringLiteral("progress")).isDouble()) {
        parsed.progress = object.value(QStringLiteral("progress")).toDouble();
    } else if (requireProgress) {
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 响应缺少视频任务进度。"));
    }
    if (parsed.progress < 0 || parsed.progress > 100)
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 视频任务进度超出 0 到 100。"));
    const QString status = object.value(QStringLiteral("status")).toString().toLower();
    if (status == QStringLiteral("queued") || status == QStringLiteral("pending"))
        parsed.status = TelaJobStatus::Queued;
    else if (status == QStringLiteral("in_progress") || status == QStringLiteral("processing")
        || status == QStringLiteral("running"))
        parsed.status = TelaJobStatus::InProgress;
    else if (status == QStringLiteral("completed") || status == QStringLiteral("succeeded")
        || status == QStringLiteral("success"))
        parsed.status = TelaJobStatus::Completed;
    else if (status == QStringLiteral("failed") || status == QStringLiteral("error"))
        parsed.status = TelaJobStatus::Failed;
    else if (status == QStringLiteral("cancelled") || status == QStringLiteral("canceled"))
        parsed.status = TelaJobStatus::Cancelled;
    else if (!requireProgress)
        parsed.status = TelaJobStatus::Queued;
    else
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 返回了未知的视频任务状态。"));

    parsed.previewAvailable = object.value(QStringLiteral("preview_available")).toBool();
    if (object.value(QStringLiteral("preview_seq")).isDouble())
        parsed.previewSequence = object.value(QStringLiteral("preview_seq")).toInt();
    parsed.prompt = object.value(QStringLiteral("prompt")).toString();
    if (object.value(QStringLiteral("elapsed_s")).isDouble())
        parsed.elapsedSeconds = object.value(QStringLiteral("elapsed_s")).toDouble();
    else if (object.value(QStringLiteral("elapsed_seconds")).isDouble())
        parsed.elapsedSeconds = object.value(QStringLiteral("elapsed_seconds")).toDouble();
    if (!object.value(QStringLiteral("error")).isNull()
        && !object.value(QStringLiteral("error")).isUndefined()) {
        const QJsonValue error = object.value(QStringLiteral("error"));
        const QString raw = error.isString() ? error.toString()
                                             : QString::fromUtf8(
                                                 QJsonDocument(QJsonObject{{QStringLiteral("error"), error}})
                                                     .toJson(QJsonDocument::Compact));
        const QString message = bodyErrorMessage(
            error.isString() ? raw.toUtf8()
                             : QJsonDocument(QJsonObject{{QStringLiteral("error"), error}})
                                   .toJson(QJsonDocument::Compact));
        parsed.error = sanitize(message.isEmpty() ? raw : message);
    }
    const QString encoded = QString::fromUtf8(QUrl::toPercentEncoding(parsed.id));
    parsed.previewUrl = endpoint_.resolved(
        QUrl(QStringLiteral("v1/videos/%1/preview").arg(encoded))).toString(QUrl::FullyEncoded);
    parsed.contentUrl = endpoint_.resolved(
        QUrl(QStringLiteral("v1/videos/%1/content").arg(encoded))).toString(QUrl::FullyEncoded);
    *job = parsed;
    return {};
}

TelaError TelaClient::downloadPreview(const QString& id, TelaCancelled cancelled,
    QByteArray* bytes) const
{
    if (bytes == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 预览输出为空。"));
    if (auto error = validateJobId(id); !error.ok)
        return error;
    const QString encoded = QString::fromUtf8(QUrl::toPercentEncoding(id));
    const TelaHttpResult response = get(
        QStringLiteral("v1/videos/%1/preview").arg(encoded), 10'000, 2 * 1024 * 1024,
        cancelled);
    if (response.status == 404) {
        bytes->clear();
        return {};
    }
    if (auto error = ensureSuccess(response, QStringLiteral("读取 Tela 视频预览失败")); !error.ok)
        return error;
    *bytes = response.body;
    return {};
}

TelaError TelaClient::downloadVideo(const QString& id, const QString& destination,
    qint64 maxBytes, TelaCancelled cancelled) const
{
    if (auto error = validateJobId(id); !error.ok)
        return error;
    const QString encoded = QString::fromUtf8(QUrl::toPercentEncoding(id));
    TelaHttpRequest request;
    request.url = QUrl(urlFor(QStringLiteral("v1/videos/%1/content").arg(encoded)));
    request.timeoutMs = 10 * 60 * 1000;
    request.maxResponseBytes = maxBytes;
    request.headers.insert(QStringLiteral("Accept"), QStringLiteral("video/mp4"));
    if (!apiKey_.isEmpty())
        request.headers.insert(QStringLiteral("Authorization"),
            QStringLiteral("Bearer ") + QString::fromUtf8(apiKey_));
    const TelaHttpResult response = http_.download(request, destination, maxBytes,
        std::move(cancelled));
    if (auto error = ensureSuccess(response, QStringLiteral("读取 Tela 视频输出失败")); !error.ok) {
        QFile::remove(destination);
        return error;
    }
    const QString contentType = response.headers.value(QStringLiteral("content-type")).toLower();
    if (!contentType.startsWith(QStringLiteral("video/mp4"))) {
        QFile::remove(destination);
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 输出不是 MP4 视频。"));
    }
    if (QFileInfo(destination).size() <= 0) {
        QFile::remove(destination);
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 返回了空视频文件。"));
    }
    return {};
}

TelaError TelaClient::cancelJob(const QString& id, TelaCancelled cancelled) const
{
    if (auto error = validateJobId(id); !error.ok)
        return error;
    const QString encoded = QString::fromUtf8(QUrl::toPercentEncoding(id));
    const TelaHttpResult response = remove(
        QStringLiteral("v1/videos/%1").arg(encoded), 10'000, cancelled);
    if (response.status == 404)
        return {};
    return ensureSuccess(response, QStringLiteral("取消 Tela 视频任务失败"));
}

} // namespace cj::tela
