#pragma once

#include <QJsonObject>
#include <QNetworkProxy>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

#include <chrono>
#include <functional>
#include <optional>

namespace cj::network {

// C ABI operations used by the managed download adapter. download() is
// synchronous so its caller owns the invocation lifetime. The progress and
// cancellation operations can run concurrently from another ABI call.
QJsonObject download(const QJsonObject& request);
QJsonObject downloadProgress(const QJsonObject& request);
QJsonObject cancelDownload(const QJsonObject& request);

struct Source {
    QString key;
    QString name;
    QUrl url;
};

enum class ErrorKind { None, InvalidInput, ProxyConfiguration, Network, Timeout, Tls, Http, Protocol, Integrity, Io, Cancelled, RetryExhausted };

struct DownloadPolicy {
    int attemptsPerSource = 3;
    int maxTotalAttempts = 12;
    std::chrono::milliseconds idleTimeout{120'000};
    std::chrono::milliseconds retryDelay{2'000};
    std::chrono::milliseconds maxRetryDelay{30'000};
    int maxConsecutiveTlsFailures = 5;
    qint64 minimumBytesPerSecond = 16 * 1024;
    std::chrono::milliseconds slowSpeedWindow{20'000};
};

struct DownloadResult {
    ErrorKind error = ErrorKind::None;
    QString message;
    int sourceIndex = -1;
    int attempts = 0;
    qint64 bytes = 0;
    std::optional<qint64> totalBytes;
    bool succeeded() const { return error == ErrorKind::None; }
};

using Cancelled = std::function<bool()>;
using DownloadProgress = std::function<void(qint64, std::optional<qint64>)>;

class DownloadService final {
public:
    static DownloadResult download(
        const QVector<QUrl>& sources,
        const QString& destination,
        const QByteArray& expectedSha256 = {},
        const QNetworkProxy& proxy = QNetworkProxy(QNetworkProxy::DefaultProxy),
        const DownloadPolicy& policy = {},
        DownloadProgress progress = {},
        Cancelled cancelled = {});
};

struct ProbeResult { Source source; std::optional<qint64> latencyMs; };

struct RoutePolicy {
    QString channel;
    QString choice = QStringLiteral("auto");
    QString configuredUrl;
    bool enabled = false;
};

struct RetryPolicy {
    int maxAttempts = 3;
    std::chrono::milliseconds initialDelay{2'000};
    std::chrono::milliseconds maxDelay{30'000};
};

struct CommandRoutePlan {
    QVector<Source> indexSources;
    QVector<Source> wheelSources;
    bool pip = false;
    bool git = false;
    bool preserveExplicitIndex = false;
    RetryPolicy retry;
};

class MirrorRouter final {
public:
    static bool parseProxy(const QString& address, QNetworkProxy* proxy, QString* safeError = nullptr);
    static bool isValidCustomMirror(const QUrl& url);
    static QVector<Source> catalog(const QString& channel);
    static QVector<Source> sources(const QString& channel, const QString& choice);
    static QJsonObject configuredChoices(const QJsonObject& network);
    static QVector<Source> rank(const QString& channel, const QString& choice,
        const QString& configuredUrl, const QVector<ProbeResult>& results);
    // This seam changes only the URL fetched by a probe, never a ranked source.
    static ProbeResult probe(const QString& channel, const Source& source, const QUrl& probeEndpoint = {},
        const QNetworkProxy& proxy = QNetworkProxy(QNetworkProxy::DefaultProxy),
        std::chrono::milliseconds timeout = std::chrono::seconds(6), Cancelled cancelled = {});
};

class DownloadMirrors final {
public:
    static QVector<QUrl> candidates(const QUrl& source, const QString& channel,
        bool configuredMirrors, const QString& choice = QStringLiteral("auto"),
        const QString& configuredUrl = {}, bool hasExpectedSha256 = false,
        const QVector<ProbeResult>& results = {});
};

class NetworkCommandRunner final {
public:
    // Produces routing/retry inputs only. The host adapter launches pip/Git.
    static CommandRoutePlan plan(const QString& executable, const QStringList& arguments,
        const RoutePolicy& pypi, const RoutePolicy& git, const RoutePolicy& torch = {});
    static bool isTransportFailure(const QString& diagnostic);
};

} // namespace cj::network
