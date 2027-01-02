#include "network_transport.hpp"

#include <QCoreApplication>
#include <QThread>
#include <QJsonArray>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSslSocket>
#include <QTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QHostAddress>
#include <QRegularExpression>

#include <algorithm>
#include <atomic>
#include <limits>
#include <memory>
#include <mutex>

namespace cj::network {
namespace {

constexpr qint64 kBufferSize = 128 * 1024;

bool isCancelled(const Cancelled& cancelled)
{
    return cancelled && cancelled();
}

int timerMilliseconds(std::chrono::milliseconds duration)
{
    if (duration.count() <= 0)
        return 1;
    return static_cast<int>(std::min<qint64>(duration.count(), std::numeric_limits<int>::max()));
}

QString safeMessage(ErrorKind kind)
{
    switch (kind) {
    case ErrorKind::InvalidInput: return QStringLiteral("Invalid download request.");
    case ErrorKind::ProxyConfiguration: return QStringLiteral("Proxy configuration is invalid.");
    case ErrorKind::Network: return QStringLiteral("Network request failed.");
    case ErrorKind::Timeout: return QStringLiteral("Network request timed out.");
    case ErrorKind::Tls: return QStringLiteral("TLS negotiation failed.");
    case ErrorKind::Http: return QStringLiteral("The source did not provide the requested file.");
    case ErrorKind::Protocol: return QStringLiteral("The server returned an invalid or incomplete response.");
    case ErrorKind::Integrity: return QStringLiteral("SHA-256 verification failed.");
    case ErrorKind::Io: return QStringLiteral("A local file operation failed.");
    case ErrorKind::Cancelled: return QStringLiteral("Download cancelled.");
    case ErrorKind::RetryExhausted: return QStringLiteral("Download attempts were exhausted.");
    case ErrorKind::None: return {};
    }
    return QStringLiteral("Download failed.");
}

bool parseContentRange(const QByteArray& value, qint64* first, qint64* last, qint64* total)
{
    const auto trimmed = value.trimmed();
    if (trimmed.left(6).compare("bytes ", Qt::CaseInsensitive) != 0)
        return false;
    const auto range = trimmed.mid(6).split('/');
    if (range.size() != 2 || range.at(1) == "*")
        return false;
    const auto bounds = range.at(0).split('-');
    if (bounds.size() != 2)
        return false;
    bool firstOk = false;
    bool lastOk = false;
    bool totalOk = false;
    *first = bounds.at(0).toLongLong(&firstOk);
    *last = bounds.at(1).toLongLong(&lastOk);
    *total = range.at(1).toLongLong(&totalOk);
    return firstOk && lastOk && totalOk && *first >= 0 && *last >= *first && *total > *last;
}

bool writeAll(QIODevice& file, const char* data, qint64 size)
{
    qint64 offset = 0;
    while (offset < size) {
        const qint64 written = file.write(data + offset, size - offset);
        if (written <= 0)
            return false;
        offset += written;
    }
    return true;
}

bool hashFile(const QString& path, QByteArray* digest, const Cancelled& cancelled)
{
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
        return false;

    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!input.atEnd()) {
        if (isCancelled(cancelled))
            return false;
        const QByteArray chunk = input.read(kBufferSize);
        if (chunk.isEmpty() && input.error() != QFileDevice::NoError)
            return false;
        if (!chunk.isEmpty())
            hash.addData(chunk);
    }
    if (input.error() != QFileDevice::NoError)
        return false;
    *digest = hash.result().toHex();
    return true;
}

bool commitPart(const QString& partPath, const QString& destination, const Cancelled& cancelled)
{
    QFile input(partPath);
    if (!input.open(QIODevice::ReadOnly))
        return false;

    QSaveFile output(destination);
    output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly))
        return false;

    while (!input.atEnd()) {
        if (isCancelled(cancelled))
            return false;
        const QByteArray chunk = input.read(kBufferSize);
        if (chunk.isEmpty() && input.error() != QFileDevice::NoError) {
            output.cancelWriting();
            return false;
        }
        if (!chunk.isEmpty() && !writeAll(output, chunk.constData(), chunk.size())) {
            output.cancelWriting();
            return false;
        }
    }
    if (input.error() != QFileDevice::NoError || !output.flush()) {
        output.cancelWriting();
        return false;
    }
    input.close();
    if (isCancelled(cancelled))
        return false;
    return output.commit();
}

bool sourceIsSafe(const QUrl& source)
{
    return source.isValid() && !source.isRelative()
        && (source.scheme().compare(QStringLiteral("http"), Qt::CaseInsensitive) == 0
            || source.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0)
        && !source.host().isEmpty() && source.userInfo().isEmpty();
}

bool responseUrlIsSafe(const QUrl& url)
{
    return url.isValid() && !url.isRelative()
        && (url.scheme().compare(QStringLiteral("http"), Qt::CaseInsensitive) == 0
            || url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0)
        && !url.host().isEmpty() && url.userInfo().isEmpty();
}

bool hasRetryableHttpStatus(int status)
{
    return status == 408 || status == 429 || status >= 500;
}

bool hasRetryableNetworkError(QNetworkReply::NetworkError error)
{
    switch (error) {
    case QNetworkReply::ConnectionRefusedError:
    case QNetworkReply::RemoteHostClosedError:
    case QNetworkReply::HostNotFoundError:
    case QNetworkReply::TimeoutError:
    case QNetworkReply::TemporaryNetworkFailureError:
    case QNetworkReply::NetworkSessionFailedError:
    case QNetworkReply::ProxyConnectionRefusedError:
    case QNetworkReply::ProxyConnectionClosedError:
    case QNetworkReply::ProxyNotFoundError:
    case QNetworkReply::ProxyTimeoutError:
    case QNetworkReply::ProxyAuthenticationRequiredError:
        return true;
    default:
        return false;
    }
}

bool validDestination(const QString& destination, QString* absolutePath)
{
    if (destination.trimmed().isEmpty())
        return false;
    const QFileInfo info(destination);
    *absolutePath = info.absoluteFilePath();
    return !absolutePath->isEmpty() && !info.fileName().isEmpty();
}

QUrl resourceIdentity(const QUrl& url)
{
    auto identity = url.adjusted(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment);
    identity.setScheme(identity.scheme().toLower());
    identity.setHost(identity.host().toLower());
    return identity;
}

QString sourceKey(const QUrl& source)
{
    auto normalized = source.adjusted(QUrl::RemoveFragment);
    normalized.setScheme(normalized.scheme().toLower());
    normalized.setHost(normalized.host().toLower());
    const QByteArray bytes = normalized.toString(QUrl::FullyEncoded).toUtf8();
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

struct PartialMetadata {
    QString sourceKey;
    std::optional<qint64> totalBytes;
    QByteArray validator;
    QByteArray expectedSha256;
    QUrl resourceUrl;
    bool hasResourceUrl = false;

    bool resumable() const
    {
        return !sourceKey.isEmpty() && !validator.isEmpty() && totalBytes.has_value()
            && *totalBytes > 0 && hasResourceUrl && resourceUrl.isValid();
    }
};

QJsonObject metadataToJson(const PartialMetadata& metadata)
{
    QJsonObject object{
        {QStringLiteral("version"), 1},
        {QStringLiteral("source"), metadata.sourceKey},
        {QStringLiteral("totalBytes"), *metadata.totalBytes},
        {QStringLiteral("validator"), QString::fromLatin1(metadata.validator.toBase64())},
        {QStringLiteral("expectedSha256"), QString::fromLatin1(metadata.expectedSha256.toLower())},
        {QStringLiteral("resourceUrl"), metadata.resourceUrl.toString(QUrl::FullyEncoded)},
    };
    return object;
}

bool metadataFromJson(const QByteArray& bytes, PartialMetadata* metadata)
{
    const auto object = QJsonDocument::fromJson(bytes).object();
    if (object.value(QStringLiteral("version")).toInt() != 1)
        return false;
    const auto source = object.value(QStringLiteral("source")).toString().toLatin1();
    const auto total = object.value(QStringLiteral("totalBytes"));
    const auto validator = QByteArray::fromBase64(object.value(QStringLiteral("validator")).toString().toLatin1());
    const auto digest = object.value(QStringLiteral("expectedSha256")).toString().toLatin1().toLower();
    const auto resourceUrl = QUrl::fromEncoded(
        object.value(QStringLiteral("resourceUrl")).toString().toLatin1(), QUrl::StrictMode);
    const bool sourceValid = source.size() == 64
        && std::all_of(source.cbegin(), source.cend(), [](char value) {
            return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
        });
    const bool digestValid = digest.isEmpty()
        || (digest.size() == 64 && std::all_of(digest.cbegin(), digest.cend(), [](char value) {
            return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
        }));
    if (!sourceValid || !digestValid || !total.isDouble() || total.toInteger(-1) <= 0
        || validator.isEmpty() || resourceUrl.isEmpty() || !responseUrlIsSafe(resourceUrl)
        || !resourceUrl.query().isEmpty() || !resourceUrl.fragment().isEmpty())
        return false;
    metadata->sourceKey = QString::fromLatin1(source);
    metadata->totalBytes = total.toInteger();
    metadata->validator = validator;
    metadata->expectedSha256 = digest;
    metadata->resourceUrl = resourceUrl;
    metadata->hasResourceUrl = true;
    return true;
}

bool writeMetadata(const QString& path, const PartialMetadata& metadata, const Cancelled& cancelled)
{
    if (!metadata.resumable())
        return false;
    const QByteArray bytes = QJsonDocument(metadataToJson(metadata)).toJson(QJsonDocument::Compact);
    QSaveFile output(path);
    output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size()
        || !output.flush() || isCancelled(cancelled) || !output.commit())
        return false;
    return true;
}

bool readMetadata(const QString& path, PartialMetadata* metadata)
{
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly) || input.size() > 64 * 1024)
        return false;
    return metadataFromJson(input.readAll(), metadata);
}

void removeFile(const QString& path)
{
    if (QFileInfo::exists(path))
        QFile::remove(path);
}

bool strongEtag(const QByteArray& etag)
{
    return etag.size() >= 2 && etag.startsWith('"') && etag.endsWith('"');
}

QByteArray responseValidator(QNetworkReply* reply)
{
    const QByteArray etag = reply->rawHeader("ETag").trimmed();
    if (strongEtag(etag))
        return QByteArray("etag:") + etag;

    const QByteArray modified = reply->rawHeader("Last-Modified").trimmed();
    if (!modified.isEmpty())
        return QByteArray("last-modified:") + modified;
    return {};
}

bool validatorMatches(QNetworkReply* reply, const QByteArray& validator)
{
    if (validator.startsWith("etag:")) {
        const QByteArray response = reply->rawHeader("ETag").trimmed();
        return !response.isEmpty() && QByteArray("etag:") + response == validator;
    }
    if (validator.startsWith("last-modified:")) {
        const QByteArray response = reply->rawHeader("Last-Modified").trimmed();
        return !response.isEmpty() && QByteArray("last-modified:") + response == validator;
    }
    return false;
}

QByteArray ifRangeValue(const QByteArray& validator)
{
    const qsizetype separator = validator.indexOf(':');
    return separator >= 0 ? validator.mid(separator + 1) : QByteArray();
}

bool prepareResponseUrl(const QUrl& responseUrl,
    const PartialMetadata* metadata, QUrl* identity)
{
    if (!responseUrlIsSafe(responseUrl))
        return false;
    const QUrl stable = resourceIdentity(responseUrl);
    if (metadata && metadata->hasResourceUrl) {
        if (stable != metadata->resourceUrl)
            return false;
        *identity = stable;
        return true;
    }
    *identity = stable;
    return true;
}

struct TransferState {
    QString partPath;
    QString metadataPath;
    PartialMetadata metadata;
    QUrl responseIdentity;
    std::optional<qint64> responseTotal;
};

} // namespace
DownloadResult DownloadService::download(
    const QVector<QUrl>& sources,
    const QString& destination,
    const QByteArray& expectedSha256,
    const QNetworkProxy& proxy,
    const DownloadPolicy& policy,
    DownloadProgress progress,
    Cancelled cancelled)
{
    DownloadResult result;
    auto fail = [&](ErrorKind kind) {
        result.error = kind;
        result.message = safeMessage(kind);
        return result;
    };

    if (isCancelled(cancelled))
        return fail(ErrorKind::Cancelled);
    if (sources.isEmpty() || policy.attemptsPerSource < 1 || policy.maxTotalAttempts < 1
        || policy.idleTimeout.count() <= 0 || policy.retryDelay.count() < 0
        || policy.minimumBytesPerSecond < 0 || policy.slowSpeedWindow.count() <= 0
        || policy.maxRetryDelay.count() < 0 || policy.maxConsecutiveTlsFailures < 1)
        return fail(ErrorKind::InvalidInput);
    if (!expectedSha256.isEmpty()
        && (expectedSha256.size() != 64
            || !std::all_of(expectedSha256.cbegin(), expectedSha256.cend(), [](char value) {
                return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f')
                    || (value >= 'A' && value <= 'F');
            })))
        return fail(ErrorKind::InvalidInput);
    if (proxy.type() == QNetworkProxy::HttpProxy
        && proxy.hostName().isEmpty())
        return fail(ErrorKind::ProxyConfiguration);
    if (QCoreApplication::instance() == nullptr)
        return fail(ErrorKind::InvalidInput);

    QVector<QUrl> candidates;
    for (const auto& source : sources) {
        if (!sourceIsSafe(source))
            return fail(ErrorKind::InvalidInput);
        if (!candidates.contains(source))
            candidates.append(source);
    }
    if (candidates.isEmpty())
        return fail(ErrorKind::InvalidInput);

    QString fullDestination;
    if (!validDestination(destination, &fullDestination))
        return fail(ErrorKind::InvalidInput);
    const QFileInfo destinationInfo(fullDestination);
    if (!QDir().mkpath(destinationInfo.absolutePath()))
        return fail(ErrorKind::Io);

    const QString partPath = fullDestination + QStringLiteral(".part");
    const QString metadataPath = fullDestination + QStringLiteral(".part.json");
    const QString lockPath = fullDestination + QStringLiteral(".part.lock");
    QLockFile downloadLock(lockPath);
    if (!downloadLock.tryLock(0)) {
        result.error = ErrorKind::Io;
        result.message = QStringLiteral("Another download is already writing this destination.");
        return result;
    }
    const auto unlock = qScopeGuard([&] { downloadLock.unlock(); });

    QFile part(partPath);
    TransferState state{partPath, metadataPath, {}, {}, {}};
    bool keepPartialOnExit = false;
    const auto partialCleanup = qScopeGuard([&] {
        if (!keepPartialOnExit) {
            removeFile(partPath);
            removeFile(metadataPath);
        }
    });
    if (QFileInfo::exists(partPath) && QFileInfo::exists(metadataPath)
        && readMetadata(metadataPath, &state.metadata)) {
        const qint64 existingSize = QFileInfo(partPath).size();
        const bool sourceMatches = candidates.size() == 1
            && state.metadata.sourceKey == sourceKey(candidates.first());
        const bool digestMatches = state.metadata.expectedSha256.isEmpty()
            || state.metadata.expectedSha256 == expectedSha256.toLower();
        const bool sizeValid = existingSize > 0 && state.metadata.totalBytes
            && existingSize < *state.metadata.totalBytes;
        if (!sourceMatches || !digestMatches || !sizeValid || !state.metadata.resumable()) {
            removeFile(partPath);
            removeFile(metadataPath);
            state.metadata = {};
        }
    } else if (QFileInfo::exists(partPath) || QFileInfo::exists(metadataPath)) {
        removeFile(partPath);
        removeFile(metadataPath);
        state.metadata = {};
    }

    QNetworkAccessManager manager;
    manager.setProxy(proxy);

    int consecutiveTlsFailures = 0;
    int totalAttempts = 0;
    int previousSourceIndex = -1;
    ErrorKind lastError = ErrorKind::Network;
    bool integrityFailure = false;

    const auto waitBeforeRetry = [&](int attemptNumber) {
        const auto multiplier = std::min(attemptNumber, 15);
        const auto rawDelay = policy.retryDelay * multiplier;
        const auto delay = std::min(rawDelay, policy.maxRetryDelay);
        if (delay.count() <= 0)
            return !isCancelled(cancelled);

        QEventLoop waitLoop;
        QTimer delayTimer;
        QTimer cancellationTimer;
        delayTimer.setSingleShot(true);
        cancellationTimer.setInterval(25);
        QObject::connect(&delayTimer, &QTimer::timeout, &waitLoop, &QEventLoop::quit);
        QObject::connect(&cancellationTimer, &QTimer::timeout, &waitLoop, [&] {
            if (isCancelled(cancelled))
                waitLoop.quit();
        });
        cancellationTimer.start();
        delayTimer.start(timerMilliseconds(delay));
        waitLoop.exec();
        cancellationTimer.stop();
        return !isCancelled(cancelled) && !delayTimer.isActive();
    };

    int round = 0;
    while (true) {
        bool roundTransient = false;
        for (int sourceIndex = 0; sourceIndex < candidates.size(); ++sourceIndex) {
            const QUrl source = candidates.at(sourceIndex);
            if (sourceIndex != previousSourceIndex) {
                if (previousSourceIndex >= 0 && totalAttempts > 0) {
                    removeFile(partPath);
                    removeFile(metadataPath);
                    state = TransferState{partPath, metadataPath, {}, {}, {}};
                }
                previousSourceIndex = sourceIndex;
            }

            bool retrySameSource = false;
            for (int sourceAttempt = 0; sourceAttempt < policy.attemptsPerSource; ++sourceAttempt) {
                if (isCancelled(cancelled))
                    return fail(ErrorKind::Cancelled);
                if (totalAttempts >= policy.maxTotalAttempts)
                    return fail(integrityFailure ? ErrorKind::Integrity : ErrorKind::RetryExhausted);
                ++totalAttempts;
                result.attempts = totalAttempts;
                result.sourceIndex = sourceIndex;

                qint64 offset = QFileInfo::exists(partPath) ? QFileInfo(partPath).size() : 0;
                const bool canResume = offset > 0 && state.metadata.resumable()
                    && state.metadata.sourceKey == sourceKey(source)
                    && (state.metadata.expectedSha256.isEmpty()
                        || state.metadata.expectedSha256 == expectedSha256.toLower())
                    && state.metadata.totalBytes && offset < *state.metadata.totalBytes;
                if (!canResume) {
                    removeFile(partPath);
                    removeFile(metadataPath);
                    state = TransferState{partPath, metadataPath, {}, {}, {}};
                    offset = 0;
                }
                if (part.isOpen())
                    part.close();

                QNetworkRequest request(source);
                request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                    QNetworkRequest::NoLessSafeRedirectPolicy);
                request.setMaximumRedirectsAllowed(10);
                request.setRawHeader("Accept-Encoding", "identity");
                if (offset > 0) {
                    request.setRawHeader("Range", "bytes=" + QByteArray::number(offset) + "-");
                    request.setRawHeader("If-Range", ifRangeValue(state.metadata.validator));
                }

                QNetworkReply* reply = manager.get(request);
                reply->setReadBufferSize(kBufferSize);
                QEventLoop loop;
                QTimer idleTimer;
                QTimer cancellationTimer;
                idleTimer.setSingleShot(true);
                cancellationTimer.setInterval(25);
                bool timedOut = false;
                bool wasCancelled = false;
                bool ioFailure = false;
                bool invalidResponse = false;
                bool slowSpeedTriggered = false;
                bool headersPrepared = false;
                int status = 0;
                qint64 received = offset;
                std::optional<qint64> responseTotal;
                QUrl responseIdentity;
                QElapsedTimer speedWindow;
                qint64 speedWindowBytes = 0;

                const auto resetIdleTimer = [&] {
                    idleTimer.start(timerMilliseconds(policy.idleTimeout));
                };
                const auto prepareHeaders = [&] {
                    if (headersPrepared)
                        return;
                    const QVariant statusValue = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
                    if (!statusValue.isValid())
                        return;
                    status = statusValue.toInt();
                    if (status >= 300 && status < 400)
                        return;
                    headersPrepared = true;

                    const QUrl responseUrl = reply->url().adjusted(QUrl::RemoveFragment);
                    if (status == 200 || status == 206) {
                        if (!prepareResponseUrl(responseUrl, &state.metadata, &responseIdentity)) {
                            invalidResponse = true;
                            reply->abort();
                            return;
                        }
                    }
                    if (status == 200) {
                        const bool lengthKnown = reply->hasRawHeader("Content-Length");
                        qint64 responseLength = -1;
                        if (lengthKnown) {
                            bool lengthOk = false;
                            responseLength = reply->rawHeader("Content-Length").trimmed().toLongLong(&lengthOk);
                            if (!lengthOk || responseLength < 0) {
                                invalidResponse = true;
                                reply->abort();
                                return;
                            }
                        }
                        removeFile(metadataPath);
                        state.metadata = {};
                        if (!part.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                            ioFailure = true;
                            reply->abort();
                            return;
                        }
                        received = 0;
                        state.responseIdentity = responseIdentity;
                        state.responseTotal.reset();
                        if (lengthKnown)
                            responseTotal = responseLength;
                        state.responseTotal = responseTotal;
                        const QByteArray responseTag = responseValidator(reply);
                        state.metadata.sourceKey = sourceKey(source);
                        state.metadata.totalBytes = responseTotal;
                        state.metadata.validator = responseTag;
                        state.metadata.expectedSha256 = expectedSha256.toLower();
                        state.metadata.resourceUrl = responseIdentity;
                        state.metadata.hasResourceUrl = responseIdentity.isValid();
                        if (state.metadata.resumable())
                            writeMetadata(metadataPath, state.metadata, cancelled);
                    } else if (status == 206) {
                        qint64 first = -1;
                        qint64 last = -1;
                        qint64 total = -1;
                        if (!parseContentRange(reply->rawHeader("Content-Range"), &first, &last, &total)
                            || offset == 0 || first != offset || last != total - 1
                            || !validatorMatches(reply, state.metadata.validator)
                            || !state.metadata.totalBytes || *state.metadata.totalBytes != total
                            || !responseIdentity.isValid() || responseIdentity != state.metadata.resourceUrl) {
                            invalidResponse = true;
                            reply->abort();
                            return;
                        }
                        const QVariant segmentLength = reply->header(QNetworkRequest::ContentLengthHeader);
                        if (segmentLength.isValid() && segmentLength.toLongLong() != last - first + 1) {
                            invalidResponse = true;
                            reply->abort();
                            return;
                        }
                        responseTotal = total;
                        state.responseTotal = total;
                    }
                    if (status != 200 && status != 206) {
                        state.metadata = {};
                        state.responseIdentity = {};
                        state.responseTotal.reset();
                        removeFile(metadataPath);
                    }
                    if ((status == 200 || status == 206) && !part.isOpen()) {
                        const auto mode = offset > 0 && status == 206
                            ? QIODevice::WriteOnly | QIODevice::Append
                            : QIODevice::WriteOnly | QIODevice::Truncate;
                        if (!part.open(mode)) {
                            ioFailure = true;
                            reply->abort();
                            return;
                        }
                    }
                    resetIdleTimer();
                };
                const auto drainBody = [&] {
                    prepareHeaders();
                    if (!headersPrepared || (status != 200 && status != 206) || ioFailure || invalidResponse)
                        return;
                    const QByteArray data = reply->readAll();
                    if (data.isEmpty())
                        return;
                    if (!writeAll(part, data.constData(), data.size())) {
                        ioFailure = true;
                        reply->abort();
                        return;
                    }
                    received += data.size();
                    resetIdleTimer();
                    if (sourceIndex + 1 < candidates.size() && policy.minimumBytesPerSecond > 0) {
                        if (!speedWindow.isValid()) speedWindow.start();
                        speedWindowBytes += data.size();
                        if (speedWindow.elapsed() >= policy.slowSpeedWindow.count()) {
                            const double rate = speedWindowBytes * 1000.0 / speedWindow.elapsed();
                            if (rate < policy.minimumBytesPerSecond) {
                                slowSpeedTriggered = true;
                                reply->abort();
                                return;
                            }
                            speedWindow.restart();
                            speedWindowBytes = 0;
                        }
                    }
                    if (progress)
                        progress(received, responseTotal);
                };

                QObject::connect(reply, &QNetworkReply::metaDataChanged, &loop, [&] {
                    prepareHeaders();
                });
                QObject::connect(reply, &QIODevice::readyRead, &loop, [&] {
                    drainBody();
                });
                QObject::connect(reply, &QNetworkReply::finished, &loop, [&] {
                    drainBody();
                    loop.quit();
                });
                QObject::connect(&idleTimer, &QTimer::timeout, &loop, [&] {
                    timedOut = true;
                    reply->abort();
                });
                QObject::connect(&cancellationTimer, &QTimer::timeout, &loop, [&] {
                    if (isCancelled(cancelled)) {
                        wasCancelled = true;
                        reply->abort();
                    }
                });
                resetIdleTimer();
                cancellationTimer.start();
                if (!reply->isFinished())
                    loop.exec();
                else
                    drainBody();
                idleTimer.stop();
                cancellationTimer.stop();
                if (part.isOpen()) {
                    if (!part.flush())
                        ioFailure = true;
                    part.close();
                }

                const auto replyError = reply->error();
                if (replyError != QNetworkReply::SslHandshakeFailedError)
                    consecutiveTlsFailures = 0;
                const auto finalUrl = reply->url();
                reply->deleteLater();

                if (wasCancelled || isCancelled(cancelled)) {
                    keepPartialOnExit = state.metadata.resumable()
                        && QFileInfo::exists(partPath) && QFileInfo(partPath).size() > 0;
                    return fail(ErrorKind::Cancelled);
                }
                if (ioFailure)
                    return fail(ErrorKind::Io);
                if (slowSpeedTriggered) {
                    lastError = ErrorKind::Network;
                    retrySameSource = false;
                    roundTransient = true;
                } else if (invalidResponse) {
                    lastError = ErrorKind::Protocol;
                    removeFile(partPath);
                    removeFile(metadataPath);
                    state = TransferState{partPath, metadataPath, {}, {}, {}};
                    retrySameSource = true;
                } else if (timedOut) {
                    lastError = ErrorKind::Timeout;
                    retrySameSource = true;
                    if (offset > 0 && !state.metadata.resumable()) {
                        removeFile(partPath);
                        removeFile(metadataPath);
                        state = TransferState{partPath, metadataPath, {}, {}, {}};
                    }
                } else if (status >= 200 && status < 300 && replyError == QNetworkReply::NoError
                    && responseUrlIsSafe(finalUrl)
                    && (source.scheme() != QStringLiteral("https") || finalUrl.scheme() == QStringLiteral("https"))) {
                    if (status != 200 && status != 206) {
                        lastError = ErrorKind::Protocol;
                        retrySameSource = true;
                    } else if (responseTotal.has_value() && received != *responseTotal) {
                        lastError = ErrorKind::Protocol;
                        retrySameSource = true;
                    } else if (part.isOpen() && !part.flush()) {
                        return fail(ErrorKind::Io);
                    } else if (part.isOpen()) {
                        part.close();
                    }
                    if (lastError == ErrorKind::Protocol && retrySameSource) {
                        // The body ended early. Keep the validated partial file so
                        // the next attempt can resume from the received offset.
                    } else if (!part.open(QIODevice::ReadOnly)) {
                        return fail(ErrorKind::Io);
                    } else {
                        const qint64 finalSize = part.size();
                        part.close();
                        if (responseTotal.has_value() && finalSize != *responseTotal) {
                            lastError = ErrorKind::Protocol;
                            retrySameSource = true;
                        } else {
                            QByteArray actualHash;
                            if (!expectedSha256.isEmpty()) {
                                if (!hashFile(part.fileName(), &actualHash, cancelled))
                                    return fail(isCancelled(cancelled) ? ErrorKind::Cancelled : ErrorKind::Io);
                                if (actualHash.compare(expectedSha256.toLower(), Qt::CaseInsensitive) != 0) {
                                    integrityFailure = true;
                                    lastError = ErrorKind::Integrity;
                                    removeFile(partPath);
                                    removeFile(metadataPath);
                                    state = TransferState{partPath, metadataPath, {}, {}, {}};
                                    break;
                                }
                            }
                            if (isCancelled(cancelled))
                                return fail(ErrorKind::Cancelled);
                            if (!commitPart(part.fileName(), fullDestination, cancelled))
                                return fail(isCancelled(cancelled) ? ErrorKind::Cancelled : ErrorKind::Io);
                            removeFile(metadataPath);
                            removeFile(partPath);
                            result.error = ErrorKind::None;
                            result.message.clear();
                            result.sourceIndex = sourceIndex;
                            result.bytes = finalSize;
                            result.totalBytes = responseTotal;
                            return result;
                        }
                    }
                } else if (status == 416 && offset > 0) {
                    lastError = ErrorKind::Protocol;
                    removeFile(partPath);
                    removeFile(metadataPath);
                    state = TransferState{partPath, metadataPath, {}, {}, {}};
                    retrySameSource = true;
                } else if (status != 0 && !(status >= 200 && status < 300 && replyError != QNetworkReply::NoError)) {
                    if (status == 200 || status == 206)
                        removeFile(metadataPath);
                    state.metadata = {};
                    state.responseIdentity = {};
                    state.responseTotal.reset();
                    if (hasRetryableHttpStatus(status)) {
                        lastError = ErrorKind::Http;
                        retrySameSource = true;
                    } else {
                        lastError = ErrorKind::Http;
                        retrySameSource = false;
                    }
                } else if (replyError == QNetworkReply::SslHandshakeFailedError) {
                    lastError = ErrorKind::Tls;
                    ++consecutiveTlsFailures;
                    if (consecutiveTlsFailures >= policy.maxConsecutiveTlsFailures)
                        return fail(ErrorKind::Tls);
                    retrySameSource = true;
                } else if (hasRetryableNetworkError(replyError)) {
                    lastError = replyError == QNetworkReply::TimeoutError
                        || replyError == QNetworkReply::ProxyTimeoutError
                        ? ErrorKind::Timeout : ErrorKind::Network;
                    retrySameSource = true;
                    if (offset > 0 && !state.metadata.resumable()) {
                        removeFile(partPath);
                        removeFile(metadataPath);
                        state = TransferState{partPath, metadataPath, {}, {}, {}};
                    }
                } else {
                    lastError = ErrorKind::Network;
                    retrySameSource = false;
                }

                if (retrySameSource && offset > 0 && !state.metadata.resumable()) {
                    removeFile(partPath);
                    removeFile(metadataPath);
                    state = TransferState{partPath, metadataPath, {}, {}, {}};
                }
                if (!retrySameSource && !state.metadata.resumable()) {
                    removeFile(partPath);
                    removeFile(metadataPath);
                }
                if (!retrySameSource)
                    break;
                if (sourceAttempt + 1 >= policy.attemptsPerSource
                    || totalAttempts >= policy.maxTotalAttempts)
                    break;
                if (!waitBeforeRetry(sourceAttempt + 1))
                    return fail(ErrorKind::Cancelled);
            }
            if (retrySameSource)
                roundTransient = true;
        }

        if (!roundTransient) {
            if (integrityFailure)
                return fail(ErrorKind::Integrity);
            if (totalAttempts >= policy.maxTotalAttempts && lastError != ErrorKind::Http)
                return fail(ErrorKind::RetryExhausted);
            return fail(lastError == ErrorKind::None ? ErrorKind::Http : lastError);
        }

        if (totalAttempts >= policy.maxTotalAttempts)
            return fail(integrityFailure ? ErrorKind::Integrity : ErrorKind::RetryExhausted);
        if (!waitBeforeRetry(++round))
            return fail(ErrorKind::Cancelled);
    }
}

namespace route_detail {

constexpr auto kGitHub = "https://github.com";
constexpr auto kPython = "https://www.python.org/ftp/python";
constexpr auto kPyPi = "https://pypi.org/simple";
constexpr auto kHuggingFace = "https://huggingface.co";
constexpr auto kPyTorch = "https://download.pytorch.org/whl";
constexpr qint64 kWheelSampleBytes = 64 * 1024;
constexpr qint64 kIndexLimit = 512 * 1024;

QString text(const QUrl& url)
{
    return url.toString(QUrl::FullyEncoded);
}

bool isLoopbackHost(const QString& host)
{
    const auto lower = host.toLower();
    if (lower == QStringLiteral("localhost") || lower.endsWith(QStringLiteral(".localhost")))
        return true;
    QHostAddress address;
    return address.setAddress(host) && address.isLoopback();
}

bool safeHttpsUrl(const QUrl& url)
{
    if (!url.isValid() || url.isRelative() || url.scheme() != QStringLiteral("https")
        || url.host().isEmpty() || !url.userInfo().isEmpty() || !url.query().isEmpty()
        || !url.fragment().isEmpty() || isLoopbackHost(url.host()))
        return false;
    const auto encoded = text(url);
    return encoded.size() <= 512 && !encoded.contains(QRegularExpression(QStringLiteral("\\s")))
        && !encoded.contains(QLatin1Char('\\'));
}

QString officialUrl(const QString& channel)
{
    if (channel == QStringLiteral("python")) return QString::fromLatin1(kPython);
    if (channel == QStringLiteral("pip")) return QString::fromLatin1(kPyPi);
    if (channel == QStringLiteral("models")) return QString::fromLatin1(kHuggingFace);
    if (channel == QStringLiteral("torch") || channel == QStringLiteral("cuda"))
        return QString::fromLatin1(kPyTorch);
    return QString::fromLatin1(kGitHub);
}

Source officialSource(const QString& channel)
{
    return {QStringLiteral("official"), QStringLiteral("官方源"), QUrl(officialUrl(channel))};
}

QVector<Source> optionsFor(const QString& channel, const QString& choice, const QString& configuredUrl)
{
    QVector<Source> result;
    const QString customValue = safeHttpsUrl(QUrl(choice)) ? choice : configuredUrl;
    const QUrl custom = QUrl(customValue).adjusted(QUrl::StripTrailingSlash);
    if (safeHttpsUrl(custom)
        && text(custom).compare(officialUrl(channel), Qt::CaseInsensitive) != 0)
        result.append({QStringLiteral("custom"), QStringLiteral("自定义地址"), custom});

    result += MirrorRouter::catalog(channel);
    result.append(officialSource(channel));
    QVector<Source> unique;
    for (const auto& source : result) {
        if (std::none_of(unique.cbegin(), unique.cend(), [&](const Source& existing) {
                return text(existing.url).compare(text(source.url), Qt::CaseInsensitive) == 0;
            }))
            unique.append(source);
    }
    return unique;
}

bool isGitChannel(const QString& channel)
{
    return channel == QStringLiteral("git") || channel == QStringLiteral("plugins")
        || channel == QStringLiteral("kernel");
}

struct FetchResult {
    int status = 0;
    QUrl finalUrl;
    QByteArray body;
    bool timedOut = false;
    bool cancelled = false;
};

FetchResult fetch(QNetworkAccessManager& manager, const QNetworkRequest& request,
    qint64 limit, std::chrono::milliseconds timeout, const Cancelled& cancelled)
{
    FetchResult result;
    auto req = request;
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setMaximumRedirectsAllowed(5);
    const int timeoutMs = static_cast<int>(std::clamp<qint64>(
        timeout.count(), 1, std::numeric_limits<int>::max()));
    req.setTransferTimeout(timeoutMs);

    auto* reply = manager.get(req);
    reply->setReadBufferSize(limit + 1);
    QEventLoop loop;
    QTimer totalTimer;
    QTimer cancellationTimer;
    totalTimer.setSingleShot(true);
    cancellationTimer.setInterval(25);
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        auto data = reply->readAll();
        const auto remaining = limit - result.body.size();
        if (remaining <= 0) {
            reply->abort();
            return;
        }
        if (data.size() > remaining) {
            data.truncate(static_cast<qsizetype>(remaining));
            result.body.append(data);
            reply->abort();
            return;
        }
        result.body.append(data);
        if (result.body.size() >= limit && !reply->isFinished())
            reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&totalTimer, &QTimer::timeout, &loop, [&] {
        result.timedOut = true;
        reply->abort();
    });
    QObject::connect(&cancellationTimer, &QTimer::timeout, &loop, [&] {
        if (cancelled && cancelled()) {
            result.cancelled = true;
            reply->abort();
        }
    });
    totalTimer.start(timeoutMs);
    cancellationTimer.start();
    if (!reply->isFinished())
        loop.exec();
    totalTimer.stop();
    cancellationTimer.stop();
    const auto trailing = reply->readAll();
    const auto remaining = limit - result.body.size();
    if (remaining > 0)
        result.body.append(trailing.left(static_cast<qsizetype>(remaining)));
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.finalUrl = reply->url();
    reply->deleteLater();
    return result;
}

bool success(const FetchResult& reply)
{
    return reply.status >= 200 && reply.status < 300;
}

bool safeFinalUrl(const QUrl& requestedUrl, const QUrl& finalUrl, bool injected)
{
    if (!finalUrl.isValid() || finalUrl.host().isEmpty() || !finalUrl.userInfo().isEmpty())
        return false;
    if (injected)
        return finalUrl.host().compare(requestedUrl.host(), Qt::CaseInsensitive) == 0
            && (finalUrl.scheme() == QStringLiteral("http") || finalUrl.scheme() == QStringLiteral("https"));
    return finalUrl.scheme() == QStringLiteral("https") && !isLoopbackHost(finalUrl.host());
}

QString probeTarget(const Source& source, const QString& channel)
{
    QString root = text(source.url);
    while (root.endsWith(QLatin1Char('/')))
        root.chop(1);
    if (officialUrl(channel) == QString::fromLatin1(kGitHub)
        && source.key != QStringLiteral("official")
        && !(channel == QStringLiteral("kernel") && source.key == QStringLiteral("jihulab")))
        root += QStringLiteral("/") + QString::fromLatin1(kGitHub);

    const auto tail =
        channel == QStringLiteral("python")
            ? QStringLiteral("/3.13.11/python-3.13.11-amd64.exe")
        : channel == QStringLiteral("pip")
            ? QStringLiteral("/packaging/")
        : channel == QStringLiteral("models")
            ? QStringLiteral("/hf-internal-testing/tiny-random-bert/resolve/main/config.json")
        : channel == QStringLiteral("torch") || channel == QStringLiteral("cuda")
            ? QStringLiteral("/cu130") + (source.key == QStringLiteral("ali")
                ? QStringLiteral("/") : QStringLiteral("/torch/"))
        : channel == QStringLiteral("files")
            ? QStringLiteral("/git-for-windows/git/releases/download/v2.39.2.windows.1/MinGit-2.39.2-64-bit.zip")
        : channel == QStringLiteral("launcher")
            ? QStringLiteral("/lefango/ChuangJie-ComfyUI-Launcher/releases/download/v0.7.1/ChuangJie-ComfyUI-Launcher-0.7.1-win-x64-Setup.exe")
        : channel == QStringLiteral("kernel") && source.key == QStringLiteral("jihulab")
            ? QStringLiteral(".git/info/refs?service=git-upload-pack")
        : channel == QStringLiteral("kernel")
            ? QStringLiteral("/Comfy-Org/ComfyUI.git/info/refs?service=git-upload-pack")
        : QStringLiteral("/lefango/ComfyUI-ChuangJie.git/info/refs?service=git-upload-pack");
    return root + tail;
}

QString unescapeHtml(QString value)
{
    value.replace(QStringLiteral("&amp;"), QStringLiteral("&"), Qt::CaseInsensitive);
    value.replace(QStringLiteral("&quot;"), QStringLiteral("\""), Qt::CaseInsensitive);
    value.replace(QStringLiteral("&#39;"), QStringLiteral("'"), Qt::CaseInsensitive);
    value.replace(QStringLiteral("&lt;"), QStringLiteral("<"), Qt::CaseInsensitive);
    value.replace(QStringLiteral("&gt;"), QStringLiteral(">"), Qt::CaseInsensitive);
    return value;
}

std::optional<QUrl> findWheel(const FetchResult& page, bool pypi, const QString& sourceHost)
{
    static const QRegularExpression links(QStringLiteral("href\\s*=\\s*[\"']([^\"']+)[\"']"),
        QRegularExpression::CaseInsensitiveOption);
    auto matches = links.globalMatch(QString::fromUtf8(page.body));
    while (matches.hasNext()) {
        const auto href = unescapeHtml(matches.next().captured(1));
        const QUrl url = page.finalUrl.resolved(QUrl(href));
        if (!url.isValid() || url.scheme() != QStringLiteral("https")
            || !url.userInfo().isEmpty() || isLoopbackHost(url.host()))
            continue;
        const auto host = url.host().toLower();
        const bool pypiCdn = pypi && sourceHost.compare(QStringLiteral("pypi.org"), Qt::CaseInsensitive) == 0
            && host == QStringLiteral("files.pythonhosted.org");
        const bool torchCdn = !pypi
            && sourceHost.compare(QStringLiteral("download.pytorch.org"), Qt::CaseInsensitive) == 0
            && host == QStringLiteral("download-r2.pytorch.org");
        if (host.compare(sourceHost, Qt::CaseInsensitive) != 0 && !pypiCdn && !torchCdn)
            continue;
        const auto filename = url.fileName();
        const bool wanted = pypi
            ? filename.compare(QStringLiteral("packaging-25.0-py3-none-any.whl"), Qt::CaseInsensitive) == 0
            : filename.startsWith(QStringLiteral("torch-"), Qt::CaseInsensitive)
                && filename.endsWith(QStringLiteral("-win_amd64.whl"), Qt::CaseInsensitive);
        if (wanted)
            return url;
    }
    return std::nullopt;
}

QString optionValue(const QStringList& args, const QString& option)
{
    for (qsizetype i = 0; i < args.size(); ++i) {
        if (args.at(i) == option && i + 1 < args.size())
            return args.at(i + 1);
        const auto prefix = option + QLatin1Char('=');
        if (args.at(i).startsWith(prefix))
            return args.at(i).mid(prefix.size());
    }
    return {};
}

bool hasOption(const QStringList& args, const QString& option)
{
    return std::any_of(args.cbegin(), args.cend(), [&](const QString& item) {
        return item == option || item.startsWith(option + QLatin1Char('='));
    });
}

bool isTorchIndex(const QString& value)
{
    const QUrl url(value);
    const auto host = url.host().toLower();
    return url.isValid() && url.scheme() == QStringLiteral("https")
        && (host == QStringLiteral("pytorch.org") || host.endsWith(QStringLiteral(".pytorch.org")));
}

} // namespace route_detail

bool MirrorRouter::parseProxy(const QString& address, QNetworkProxy* proxy, QString* safeError)
{
    const auto fail = [&] {
        if (safeError)
            *safeError = QStringLiteral("Proxy configuration is invalid.");
        return false;
    };
    if (!proxy)
        return fail();
    const auto value = address.trimmed();
    if (value.isEmpty()) {
        *proxy = QNetworkProxy(QNetworkProxy::DefaultProxy);
        if (safeError)
            safeError->clear();
        return true;
    }
    const QUrl url(value, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty()
        || (!url.path().isEmpty() && url.path() != QStringLiteral("/"))
        || !url.query().isEmpty() || !url.fragment().isEmpty())
        return fail();

    QNetworkProxy::ProxyType type;
    int defaultPort;
    if (url.scheme() == QStringLiteral("http")) {
        type = QNetworkProxy::HttpProxy;
        defaultPort = 80;
    } else if (url.scheme() == QStringLiteral("socks5")) {
        type = QNetworkProxy::Socks5Proxy;
        defaultPort = 1080;
    } else {
        return fail();
    }
    const int port = url.port(defaultPort);
    if (port < 1 || port > 65535)
        return fail();
    *proxy = QNetworkProxy(type, url.host(), static_cast<quint16>(port), url.userName(), url.password());
    if (safeError)
        safeError->clear();
    return true;
}

bool MirrorRouter::isValidCustomMirror(const QUrl& url)
{
    return route_detail::safeHttpsUrl(url);
}

QVector<Source> MirrorRouter::sources(const QString& channel, const QString& choice)
{
    return route_detail::optionsFor(channel, choice, {});
}

QJsonObject MirrorRouter::configuredChoices(const QJsonObject& network)
{
    const QJsonValue saved = network.value(QStringLiteral("Mirrors"));
    if (saved.isObject())
        return saved.toObject();
    if (network.value(QStringLiteral("mirrors")).isObject())
        return network.value(QStringLiteral("mirrors")).toObject();

    // Older launchers only stored the individual addresses. Read them without
    // modifying the settings file until the user saves a mirror preference.
    QJsonObject choices;
    const auto inherit = [&](const QString& channel, QString key) {
        QJsonValue value = network.value(key);
        if (value.isUndefined()) {
            key[0] = key.front().toLower();
            value = network.value(key);
        }
        const QUrl url = QUrl(value.toString(), QUrl::StrictMode).adjusted(QUrl::StripTrailingSlash);
        if (isValidCustomMirror(url) && url != route_detail::officialSource(channel).url)
            choices.insert(channel, url.toString(QUrl::FullyEncoded));
    };
    inherit(QStringLiteral("pip"), QStringLiteral("PipIndexUrl"));
    inherit(QStringLiteral("models"), QStringLiteral("HuggingFaceEndpoint"));
    for (const auto& channel : {QStringLiteral("git"), QStringLiteral("plugins"), QStringLiteral("kernel")})
        inherit(channel, QStringLiteral("GitMirrorPrefix"));
    return choices;
}

QVector<Source> MirrorRouter::catalog(const QString& channel)
{
    const auto source = [](const char* key, const char* name, const char* url) {
        return Source{QString::fromLatin1(key), QString::fromUtf8(name), QUrl(QString::fromLatin1(url))};
    };
    if (channel == QStringLiteral("torch") || channel == QStringLiteral("cuda"))
        return {source("nju", "南京大学", "https://mirrors.nju.edu.cn/pytorch/whl"),
            source("ali", "阿里云", "https://mirrors.aliyun.com/pytorch-wheels")};
    if (channel == QStringLiteral("models"))
        return {source("hf", "HF-Mirror", "https://hf-mirror.com")};
    if (channel == QStringLiteral("python"))
        return {source("huawei", "华为云", "https://mirrors.huaweicloud.com/python"),
            source("npm", "npmmirror", "https://registry.npmmirror.com/-/binary/python")};
    if (channel == QStringLiteral("pip"))
        return {source("tsinghua", "清华 PyPI", "https://pypi.tuna.tsinghua.edu.cn/simple"),
            source("ali", "阿里云 PyPI", "https://mirrors.aliyun.com/pypi/simple"),
            source("ustc", "中科大", "https://mirrors.ustc.edu.cn/pypi/simple"),
            source("huawei", "华为云", "https://repo.huaweicloud.com/repository/pypi/simple"),
            source("tencent", "腾讯云", "https://mirrors.cloud.tencent.com/pypi/simple")};
    if (channel == QStringLiteral("kernel"))
        return {source("jihulab", "ComfyUI 同步镜像", "https://jihulab.com/hanamizuki/comfyui"),
            source("proxy", "GH-Proxy", "https://gh-proxy.com")};
    if (channel.isEmpty() || channel == QStringLiteral("git") || channel == QStringLiteral("files")
        || channel == QStringLiteral("plugins") || channel == QStringLiteral("launcher"))
        return {source("proxy", "GH-Proxy", "https://gh-proxy.com"),
            source("fast", "GHFast", "https://ghfast.top")};
    return {};
}

QVector<Source> MirrorRouter::rank(const QString& channel, const QString& choice,
    const QString& configuredUrl, const QVector<ProbeResult>& results)
{
    const auto options = route_detail::optionsFor(channel, choice, configuredUrl);
    if (options.isEmpty())
        return {};
    if (choice == QStringLiteral("official"))
        return {options.back()};

    if (choice != QStringLiteral("auto")) {
        QVector<Source> result = options;
        const QUrl selectedUrl = (route_detail::safeHttpsUrl(QUrl(choice)) ? QUrl(choice) : QUrl(configuredUrl))
            .adjusted(QUrl::StripTrailingSlash);
        const auto selected = std::find_if(result.begin(), result.end(), [&](const Source& source) {
            return source.key == choice || (source.key == QStringLiteral("custom")
                && route_detail::text(source.url).compare(route_detail::text(selectedUrl), Qt::CaseInsensitive) == 0);
        });
        if (selected != result.end()) {
            std::rotate(result.begin(), selected, selected + 1);
            return result;
        }
    }

    QHash<QString, std::optional<qint64>> latency;
    for (const auto& sample : results)
        latency.insert(sample.source.key, sample.latencyMs);
    const bool compareOfficial = route_detail::isGitChannel(channel)
        || channel == QStringLiteral("pip") || channel == QStringLiteral("torch")
        || channel == QStringLiteral("cuda");
    QVector<Source> ranked;
    for (const auto& source : options) {
        if (!compareOfficial && source.key == QStringLiteral("official"))
            continue;
        if (channel == QStringLiteral("pip") && source.key == QStringLiteral("tsinghua"))
            continue;
        const auto ms = latency.value(source.key);
        if (ms && *ms >= 0)
            ranked.append(source);
    }
    std::stable_sort(ranked.begin(), ranked.end(), [&](const Source& left, const Source& right) {
        const auto a = latency.value(left.key).value_or(std::numeric_limits<qint64>::max());
        const auto b = latency.value(right.key).value_or(std::numeric_limits<qint64>::max());
        if (a != b)
            return a < b;
        return left.key == QStringLiteral("official") && right.key != QStringLiteral("official");
    });

    QVector<Source> ordered = ranked;
    ordered.append(options.back());
    const bool hasMirror = std::any_of(ranked.cbegin(), ranked.cend(), [](const Source& source) {
        return source.key != QStringLiteral("official");
    });
    if (route_detail::isGitChannel(channel))
        ordered += options;
    if (!hasMirror) {
        for (const auto& source : options) {
            if ((channel == QStringLiteral("pip") && source.key == QStringLiteral("ali"))
                || ((channel == QStringLiteral("torch") || channel == QStringLiteral("cuda"))
                    && source.key != QStringLiteral("official")))
                ordered.append(source);
        }
    }

    QVector<Source> unique;
    for (const auto& source : ordered) {
        if (std::none_of(unique.cbegin(), unique.cend(), [&](const Source& other) {
                return route_detail::text(source.url).compare(route_detail::text(other.url), Qt::CaseInsensitive) == 0;
            }))
            unique.append(source);
    }
    return unique;
}

ProbeResult MirrorRouter::probe(const QString& requestedChannel, const Source& source, const QUrl& probeEndpoint,
    const QNetworkProxy& proxy, std::chrono::milliseconds timeout, Cancelled cancelled)
{
    ProbeResult result{source, std::nullopt};
    if (QCoreApplication::instance() == nullptr || timeout.count() <= 0
        || !source.url.isValid() || source.url.host().isEmpty() || source.url.userInfo().size()
        || (source.url.scheme() != QStringLiteral("https") && source.url.scheme() != QStringLiteral("http"))
        || (cancelled && cancelled()))
        return result;

    const auto channel = requestedChannel.isEmpty() ? QStringLiteral("git") : requestedChannel;
    const bool injected = probeEndpoint.isValid() && !probeEndpoint.isRelative()
        && !probeEndpoint.host().isEmpty();
    const QUrl target = injected ? probeEndpoint : QUrl(route_detail::probeTarget(source, channel));
    if (!target.isValid() || target.host().isEmpty()
        || (target.scheme() != QStringLiteral("https") && !(injected && target.scheme() == QStringLiteral("http"))))
        return result;

    QNetworkAccessManager manager;
    manager.setProxy(proxy);
    QNetworkRequest request(target);
    request.setRawHeader("User-Agent", "ChuangJie-Launcher/0.9.4");
    if (route_detail::isGitChannel(channel))
        request.setRawHeader("Git-Protocol", "version=2");
    const bool binary = target.path().endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)
        || target.path().endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive);
    if (binary)
        request.setRawHeader("Range", "bytes=0-65535");

    QElapsedTimer elapsed;
    elapsed.start();
    const bool index = channel == QStringLiteral("pip") || channel == QStringLiteral("torch")
        || channel == QStringLiteral("cuda");
    const auto page = route_detail::fetch(manager, request,
        index ? route_detail::kIndexLimit : route_detail::kWheelSampleBytes, timeout, cancelled);
    if (page.cancelled || page.timedOut || !route_detail::success(page)
        || !route_detail::safeFinalUrl(target, page.finalUrl, injected))
        return result;

    QByteArray sample = page.body;
    if (injected) {
        // The injected endpoint is a fixture seam and does not change the ranked source.
    } else if (index) {
        const auto wheel = route_detail::findWheel(page,
            channel == QStringLiteral("pip"), source.url.host());
        if (!wheel)
            return result;
        QNetworkRequest wheelRequest(*wheel);
        wheelRequest.setRawHeader("User-Agent", "ChuangJie-Launcher/0.9.4");
        wheelRequest.setRawHeader("Range", "bytes=0-65535");
        const auto downloaded = route_detail::fetch(manager, wheelRequest,
            route_detail::kWheelSampleBytes, timeout, cancelled);
        if (downloaded.cancelled || downloaded.timedOut || !route_detail::success(downloaded)
            || !route_detail::safeFinalUrl(*wheel, downloaded.finalUrl, false)
            || downloaded.body.size() < 4 || downloaded.body.left(4) != QByteArray("PK\x03\x04", 4))
            return result;
    } else if (route_detail::isGitChannel(channel)) {
        const auto body = QString::fromLatin1(sample);
        if (!page.finalUrl.path().contains(QStringLiteral("info/refs"))
            || (!body.startsWith(QStringLiteral("001e# service=git-upload-pack"))
                && !body.startsWith(QStringLiteral("000eversion 2\n"))))
            return result;
    } else if (binary) {
        const bool zip = target.path().endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive);
        if (zip ? !sample.startsWith("PK") : !sample.startsWith("MZ"))
            return result;
    } else if (channel == QStringLiteral("models") && !sample.contains("model_type")) {
        return result;
    }

    if (cancelled && cancelled())
        return result;
    result.latencyMs = std::max<qint64>(1, elapsed.elapsed());
    return result;
}

QVector<QUrl> DownloadMirrors::candidates(const QUrl& source, const QString& channel,
    bool configuredMirrors, const QString& choice, const QString& configuredUrl,
    bool hasExpectedSha256, const QVector<ProbeResult>& results)
{
    if (!MirrorRouter::isValidCustomMirror(source) || !configuredMirrors || !hasExpectedSha256)
        return {source};

    const bool python = source.host().compare(QStringLiteral("www.python.org"), Qt::CaseInsensitive) == 0
        && source.path().startsWith(QStringLiteral("/ftp/python/"));
    const bool github = source.host().compare(QStringLiteral("github.com"), Qt::CaseInsensitive) == 0
        && source.path().contains(QStringLiteral("/releases/download/"));
    if (!python && !github)
        return {source};

    const auto routeChannel = python ? QStringLiteral("python")
        : (channel.isEmpty() ? QStringLiteral("files") : channel);
    const auto ranked = MirrorRouter::rank(routeChannel, choice, configuredUrl, results);
    const auto original = route_detail::text(source);
    QVector<QUrl> candidates;
    for (const auto& route : ranked) {
        QUrl candidate;
        if (route.key == QStringLiteral("official")) {
            candidate = source;
        } else {
            auto prefix = route.url.toString(QUrl::FullyEncoded);
            while (prefix.endsWith(QLatin1Char('/')))
                prefix.chop(1);
            const auto suffix = python
                ? original.mid(QString::fromLatin1(route_detail::kPython).size())
                : QStringLiteral("/") + original;
            candidate = QUrl(prefix + suffix);
        }
        if (MirrorRouter::isValidCustomMirror(candidate)
            && std::none_of(candidates.cbegin(), candidates.cend(), [&](const QUrl& existing) {
                return route_detail::text(existing).compare(route_detail::text(candidate), Qt::CaseInsensitive) == 0;
            }))
            candidates.append(candidate);
    }
    if (std::none_of(candidates.cbegin(), candidates.cend(), [&](const QUrl& candidate) {
            return route_detail::text(candidate).compare(original, Qt::CaseInsensitive) == 0;
        }))
        candidates.append(source);
    return candidates;
}

CommandRoutePlan NetworkCommandRunner::plan(const QString& executable, const QStringList& arguments,
    const RoutePolicy& pypi, const RoutePolicy& git, const RoutePolicy& torch)
{
    CommandRoutePlan result;
    result.pip = arguments.size() >= 3 && arguments.at(0) == QStringLiteral("-m")
        && arguments.at(1) == QStringLiteral("pip") && arguments.at(2) == QStringLiteral("install");
    result.git = QFileInfo(executable).completeBaseName().compare(QStringLiteral("git"), Qt::CaseInsensitive) == 0
        && std::any_of(arguments.cbegin(), arguments.cend(), [](const QString& value) {
            return value == QStringLiteral("clone") || value == QStringLiteral("fetch")
                || value == QStringLiteral("pull") || value == QStringLiteral("ls-remote");
        });
    if (!result.pip && !result.git)
        return result;
    result.retry = RetryPolicy{};

    if (result.git && git.enabled) {
        const auto channel = git.channel.isEmpty() ? QStringLiteral("git") : git.channel;
        result.indexSources = MirrorRouter::rank(channel, git.choice, git.configuredUrl, {});
    }
    if (!result.pip || route_detail::hasOption(arguments, QStringLiteral("--no-index")))
        return result;

    const auto explicitIndex = route_detail::optionValue(arguments, QStringLiteral("--index-url"));
    const bool explicitTorch = !explicitIndex.isEmpty() && route_detail::isTorchIndex(explicitIndex);
    result.preserveExplicitIndex = !explicitIndex.isEmpty() && !explicitTorch;
    if (pypi.enabled && !result.preserveExplicitIndex) {
        const auto configured = explicitIndex.isEmpty() ? pypi.configuredUrl : QString();
        const auto channel = pypi.channel.isEmpty() ? QStringLiteral("pip") : pypi.channel;
        result.indexSources = MirrorRouter::rank(channel, pypi.choice, configured, {});
    }
    if (explicitTorch && torch.enabled) {
        const auto channel = torch.channel.isEmpty() ? QStringLiteral("cuda") : torch.channel;
        result.wheelSources = MirrorRouter::rank(channel, torch.choice, torch.configuredUrl, {});
    }
    return result;
}

bool NetworkCommandRunner::isTransportFailure(const QString& diagnostic)
{
    static const QStringList markers = {
        QStringLiteral("connection reset"), QStringLiteral("connection was reset"), QStringLiteral("recv failure"),
        QStringLiteral("remote end hung up"), QStringLiteral("early eof"), QStringLiteral("unexpected eof"),
        QStringLiteral("timed out"), QStringLiteral("timeout"), QStringLiteral("could not resolve host"),
        QStringLiteral("failed to resolve"), QStringLiteral("name resolution"), QStringLiteral("getaddrinfo failed"),
        QStringLiteral("failed to establish a new connection"), QStringLiteral("connection aborted"),
        QStringLiteral("connection broken"), QStringLiteral("connection refused"), QStringLiteral("failed to connect"),
        QStringLiteral("network is unreachable"), QStringLiteral("network is down"), QStringLiteral("remote disconnected"),
        QStringLiteral("remotedisconnected"), QStringLiteral("incomplete read"), QStringLiteral("incompleteread"),
        QStringLiteral("chunkedencodingerror"), QStringLiteral("protocolerror"), QStringLiteral("sslerror"),
        QStringLiteral("ssl connection"), QStringLiteral("tls connection"), QStringLiteral("tls handshake"),
        QStringLiteral("unexpectedly closed"), QStringLiteral("http/2 stream"), QStringLiteral("http2 framing"),
        QStringLiteral("http code 408"), QStringLiteral("error: 429"), QStringLiteral("error: 500"),
        QStringLiteral("error: 502"), QStringLiteral("error: 503"), QStringLiteral("error: 504"),
        QStringLiteral("returned error: 5"), QStringLiteral("curl 18"), QStringLiteral("curl 28"),
        QStringLiteral("curl 35"), QStringLiteral("curl 52"), QStringLiteral("curl 55"), QStringLiteral("curl 56"),
        QStringLiteral("curl 92"), QStringLiteral("ssl_error_syscall"), QStringLiteral("winerror 10054"),
        QStringLiteral("too many 503"), QStringLiteral("too many 502"), QStringLiteral("too many 429"),
        QStringLiteral("proxyerror"), QStringLiteral("readtimeouterror"), QStringLiteral("connecttimeouterror"),
        QStringLiteral("operation too slow"), QStringLiteral("less than 1 bytes/sec"),
        QStringLiteral("less than 1 byte/sec"),
    };
    const auto lower = diagnostic.toLower();
    return std::any_of(markers.cbegin(), markers.cend(), [&](const QString& marker) {
        return lower.contains(marker);
    });
}

namespace {
struct AbiDownloadState {
    std::atomic_bool cancelRequested = false;
    std::mutex mutex;
    qint64 bytes = 0;
    std::optional<qint64> totalBytes;
};

std::mutex abiDownloadRegistryMutex;
std::timed_mutex abiDownloadExecutionMutex;
QHash<QString, std::shared_ptr<AbiDownloadState>> abiDownloads;

QJsonObject abiError(const QString& code, const QString& message)
{
    return {{QStringLiteral("ok"), false}, {QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
}

QString errorName(ErrorKind error)
{
    switch (error) {
    case ErrorKind::None: return QStringLiteral("none");
    case ErrorKind::InvalidInput: return QStringLiteral("invalid_input");
    case ErrorKind::ProxyConfiguration: return QStringLiteral("proxy_configuration");
    case ErrorKind::Network: return QStringLiteral("network");
    case ErrorKind::Timeout: return QStringLiteral("timeout");
    case ErrorKind::Tls: return QStringLiteral("tls");
    case ErrorKind::Http: return QStringLiteral("http");
    case ErrorKind::Protocol: return QStringLiteral("protocol");
    case ErrorKind::Integrity: return QStringLiteral("integrity");
    case ErrorKind::Io: return QStringLiteral("io");
    case ErrorKind::Cancelled: return QStringLiteral("cancelled");
    case ErrorKind::RetryExhausted: return QStringLiteral("retry_exhausted");
    }
    return QStringLiteral("network");
}

bool requiredInteger(const QJsonObject& request, const QString& name, int minimum, int* output)
{
    const QJsonValue value = request.value(name);
    if (!value.isDouble() || value.toInteger(-1) < minimum || value.toInteger(-1) > std::numeric_limits<int>::max())
        return false;
    *output = static_cast<int>(value.toInteger());
    return true;
}
}

QJsonObject download(const QJsonObject& request)
{
    const QJsonValue idValue = request.value(QStringLiteral("operationId"));
    const QJsonValue sourcesValue = request.value(QStringLiteral("sources"));
    const QJsonValue destinationValue = request.value(QStringLiteral("destination"));
    const QJsonValue hashValue = request.value(QStringLiteral("expectedSha256"));
    if (!idValue.isString() || idValue.toString().isEmpty() || !sourcesValue.isArray()
        || !destinationValue.isString()
        || (!hashValue.isUndefined() && !hashValue.isNull() && !hashValue.isString()))
        return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("download request fields are invalid"));

    QVector<QUrl> sources;
    const QJsonArray inputSources = sourcesValue.toArray();
    for (const QJsonValue& value : inputSources) {
        if (!value.isString()) return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("sources must contain URL strings"));
        sources.append(QUrl::fromEncoded(value.toString().toUtf8()));
    }

    DownloadPolicy policy;
    int integer = 0;
    if (request.contains(QStringLiteral("attemptsPerSource"))) {
        if (!requiredInteger(request, QStringLiteral("attemptsPerSource"), 1, &integer))
            return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("attemptsPerSource is invalid"));
        policy.attemptsPerSource = integer;
    }
    if (request.contains(QStringLiteral("maxTotalAttempts"))) {
        if (!requiredInteger(request, QStringLiteral("maxTotalAttempts"), 1, &integer))
            return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("maxTotalAttempts is invalid"));
        policy.maxTotalAttempts = integer;
    } else {
        policy.maxTotalAttempts = std::numeric_limits<int>::max();
    }
    if (request.contains(QStringLiteral("idleTimeoutMs"))) {
        if (!requiredInteger(request, QStringLiteral("idleTimeoutMs"), 1, &integer))
            return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("idleTimeoutMs is invalid"));
        policy.idleTimeout = std::chrono::milliseconds(integer);
    }
    if (request.contains(QStringLiteral("retryDelayMs"))) {
        if (!requiredInteger(request, QStringLiteral("retryDelayMs"), 0, &integer))
            return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("retryDelayMs is invalid"));
        policy.retryDelay = std::chrono::milliseconds(integer);
    }
    if (request.contains(QStringLiteral("maxRetryDelayMs"))) {
        if (!requiredInteger(request, QStringLiteral("maxRetryDelayMs"), 0, &integer))
            return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("maxRetryDelayMs is invalid"));
        policy.maxRetryDelay = std::chrono::milliseconds(integer);
    }
    if (request.contains(QStringLiteral("maxConsecutiveTlsFailures"))) {
        if (!requiredInteger(request, QStringLiteral("maxConsecutiveTlsFailures"), 1, &integer))
            return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("maxConsecutiveTlsFailures is invalid"));
        policy.maxConsecutiveTlsFailures = integer;
    }
    if (request.contains(QStringLiteral("minimumBytesPerSecond"))) {
        const auto value = request.value(QStringLiteral("minimumBytesPerSecond"));
        if (!value.isDouble() || value.toInteger(-1) < 0)
            return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("minimumBytesPerSecond is invalid"));
        policy.minimumBytesPerSecond = value.toInteger();
    }
    if (request.contains(QStringLiteral("slowSpeedWindowMs"))) {
        if (!requiredInteger(request, QStringLiteral("slowSpeedWindowMs"), 1, &integer))
            return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("slowSpeedWindowMs is invalid"));
        policy.slowSpeedWindow = std::chrono::milliseconds(integer);
    }

    QNetworkProxy proxy(QNetworkProxy::DefaultProxy);
    const QJsonValue proxyValue = request.value(QStringLiteral("proxyAddress"));
    if (!proxyValue.isUndefined() && !proxyValue.isString())
        return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("proxyAddress must be a string"));
    if (!proxyValue.toString().trimmed().isEmpty()) {
        QString safeError;
        if (!MirrorRouter::parseProxy(proxyValue.toString(), &proxy, &safeError))
            return abiError(QStringLiteral("proxy_configuration"), safeError);
    }

    const QString operationId = idValue.toString();
    auto state = std::make_shared<AbiDownloadState>();
    {
        std::lock_guard lock(abiDownloadRegistryMutex);
        if (abiDownloads.contains(operationId))
            return abiError(QStringLiteral("operation_in_progress"), QStringLiteral("operationId is already running"));
        abiDownloads.insert(operationId, state);
    }
    const auto release = qScopeGuard([&] {
        std::lock_guard lock(abiDownloadRegistryMutex);
        abiDownloads.remove(operationId);
    });

    const auto cancelled = [state] { return state->cancelRequested.load(std::memory_order_relaxed); };
    DownloadResult result;
    {
        std::unique_lock executionLock(abiDownloadExecutionMutex, std::defer_lock);
        // The managed host borrows the process-wide Qt application during a transfer.
        while (!cancelled() && !executionLock.try_lock_for(std::chrono::milliseconds(40))) {
        }
        const auto runDownload = [&] {
            result = DownloadService::download(sources, destinationValue.toString(), hashValue.toString().toLatin1(), proxy, policy,
                [state](qint64 bytes, std::optional<qint64> total) {
                    std::lock_guard lock(state->mutex);
                    state->bytes = bytes;
                    state->totalBytes = total;
                }, cancelled);
        };
        if (cancelled()) {
            result.error = ErrorKind::Cancelled;
            result.message = QStringLiteral("Download cancelled.");
        } else if (QCoreApplication::instance() != nullptr
            && QCoreApplication::instance()->thread() != QThread::currentThread()) {
            return abiError(QStringLiteral("thread_affinity"), QStringLiteral("Native download must run on its Qt application thread"));
        } else if (QCoreApplication::instance() == nullptr) {
            int argc = 1;
            char applicationName[] = "ChuangJie.Launcher.Native";
            char* argv[] = {applicationName, nullptr};
            QCoreApplication application(argc, argv);
#if defined(_WIN32)
            const bool needsTls = std::any_of(sources.cbegin(), sources.cend(), [](const QUrl& source) {
                return source.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0;
            });
            if (needsTls && (!QSslSocket::availableBackends().contains(QStringLiteral("schannel"))
                || !QSslSocket::setActiveBackend(QStringLiteral("schannel")))) {
                return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("operationId"), operationId},
                    {QStringLiteral("succeeded"), false}, {QStringLiteral("errorKind"), QStringLiteral("tls_backend_unavailable")},
                    {QStringLiteral("message"), QStringLiteral("Windows TLS backend is unavailable.")},
                    {QStringLiteral("sourceIndex"), -1}, {QStringLiteral("attempts"), 0},
                    {QStringLiteral("bytes"), 0}, {QStringLiteral("totalBytes"), QJsonValue(QJsonValue::Null)}};
            }
#endif
            runDownload();
        } else {
            runDownload();
        }
    }

    QJsonObject response{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operationId"), operationId},
        {QStringLiteral("succeeded"), result.succeeded()},
        {QStringLiteral("errorKind"), errorName(result.error)},
        {QStringLiteral("message"), result.message},
        {QStringLiteral("sourceIndex"), result.sourceIndex},
        {QStringLiteral("attempts"), result.attempts},
        {QStringLiteral("bytes"), result.bytes},
        {QStringLiteral("totalBytes"), result.totalBytes ? QJsonValue(*result.totalBytes) : QJsonValue(QJsonValue::Null)},
    };
    return response;
}

QJsonObject downloadProgress(const QJsonObject& request)
{
    const QJsonValue idValue = request.value(QStringLiteral("operationId"));
    if (!idValue.isString() || idValue.toString().isEmpty())
        return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("operationId must be a non-empty string"));
    std::shared_ptr<AbiDownloadState> state;
    {
        std::lock_guard lock(abiDownloadRegistryMutex);
        state = abiDownloads.value(idValue.toString());
    }
    if (!state) return abiError(QStringLiteral("operation_not_found"), QStringLiteral("download operation is not running"));
    std::lock_guard lock(state->mutex);
    return {{QStringLiteral("ok"), true}, {QStringLiteral("operationId"), idValue.toString()},
        {QStringLiteral("bytes"), state->bytes},
        {QStringLiteral("totalBytes"), state->totalBytes ? QJsonValue(*state->totalBytes) : QJsonValue(QJsonValue::Null)}};
}

QJsonObject cancelDownload(const QJsonObject& request)
{
    const QJsonValue idValue = request.value(QStringLiteral("operationId"));
    if (!idValue.isString() || idValue.toString().isEmpty())
        return abiError(QStringLiteral("invalid_arguments"), QStringLiteral("operationId must be a non-empty string"));
    std::shared_ptr<AbiDownloadState> state;
    {
        std::lock_guard lock(abiDownloadRegistryMutex);
        state = abiDownloads.value(idValue.toString());
    }
    if (state) state->cancelRequested.store(true, std::memory_order_relaxed);
    return {{QStringLiteral("ok"), true}, {QStringLiteral("operationId"), idValue.toString()},
        {QStringLiteral("cancelRequested"), state != nullptr}};
}

} // namespace cj::network
