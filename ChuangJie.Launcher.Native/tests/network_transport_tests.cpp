#include "network_transport.hpp"
#include "http_fixture.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QNetworkProxy>
#include <QTemporaryDir>
#include <QTimer>

#include <atomic>
#include <algorithm>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace cj::network;
using cj::network::test::HttpFixture;
using cj::network::test::HttpReply;
using cj::network::test::HttpRequest;

namespace {

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

QByteArray sha256(const QByteArray& bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

QString destinationIn(const QTemporaryDir& directory, const QString& name = QStringLiteral("payload.bin"))
{
    return QDir(directory.path()).filePath(name);
}

void writeFile(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    require(file.open(QIODevice::WriteOnly), "could not create test file");
    require(file.write(bytes) == bytes.size(), "could not write test file");
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "could not open test file");
    return file.readAll();
}

bool hasPartFile(const QTemporaryDir& directory)
{
    return !QDir(directory.path()).entryList({QStringLiteral("*.part")}, QDir::Files).isEmpty();
}

DownloadPolicy quickPolicy(int attempts = 2)
{
    DownloadPolicy policy;
    policy.attemptsPerSource = attempts;
    policy.maxTotalAttempts = 6;
    policy.idleTimeout = std::chrono::seconds(2);
    policy.retryDelay = std::chrono::milliseconds(5);
    policy.maxRetryDelay = std::chrono::milliseconds(10);
    return policy;
}

void testProxyParsingAndValidation()
{
    QNetworkProxy proxy;
    QString error;
    require(MirrorRouter::parseProxy(QStringLiteral("http://alice:secret@127.0.0.1:8080"), &proxy, &error),
        "valid authenticated HTTP proxy was rejected");
    require(proxy.type() == QNetworkProxy::HttpProxy, "proxy type was not HTTP");
    require(proxy.hostName() == QStringLiteral("127.0.0.1") && proxy.port() == 8080,
        "proxy endpoint was parsed incorrectly");
    require(proxy.user() == QStringLiteral("alice") && proxy.password() == QStringLiteral("secret"),
        "proxy credentials were parsed incorrectly");
    require(!MirrorRouter::parseProxy(QStringLiteral("http://127.0.0.1:0"), &proxy, &error),
        "zero-port proxy was accepted");
    require(error.isEmpty() || !error.contains(QStringLiteral("secret")),
        "proxy parse error disclosed credentials");
}

void testInjectedMirrorProbeAndRanking()
{
    HttpFixture fixture([](const HttpRequest&) {
        HttpReply reply;
        reply.status = 204;
        reply.reason = "No Content";
        return reply;
    });
    const Source official{QStringLiteral("official"), QStringLiteral("Official"),
        QUrl(QStringLiteral("https://example.invalid/simple"))};
    const auto probe = MirrorRouter::probe(
        QStringLiteral("pip"), official, fixture.url(), QNetworkProxy(QNetworkProxy::NoProxy),
        std::chrono::milliseconds(500));
    require(probe.latencyMs.has_value(), "loopback probe did not report latency");
    require(probe.source.url == official.url, "probe endpoint replaced the formal source URL");
    require(fixture.requestCount() == 1, "probe did not issue one loopback request");

    const auto catalog = MirrorRouter::catalog(QStringLiteral("pip"));
    require(!catalog.isEmpty(), "pip mirror catalog is empty");
    const auto explicitRoutes = MirrorRouter::rank(QStringLiteral("pip"), QStringLiteral("official"), {},
        {ProbeResult{catalog.first(), 5}});
    require(!explicitRoutes.isEmpty(), "explicit official route did not return a candidate");
    require(explicitRoutes.first().key == QStringLiteral("official"),
        "explicit official selection was not honored");
}

void testHttpRequestsUseConfiguredProxy()
{
    const QByteArray payload("proxied payload");
    QByteArray requestMethod;
    QByteArray requestTarget;
    QByteArray requestHost;
    HttpFixture proxyServer([&](const HttpRequest& request) {
        requestMethod = request.method;
        requestTarget = request.target;
        requestHost = request.headers.value("host");
        HttpReply reply;
        reply.body = payload;
        return reply;
    });

    QNetworkProxy proxy;
    require(MirrorRouter::parseProxy(proxyServer.url().toString(), &proxy),
        "fixture proxy URL could not be parsed");
    QTemporaryDir directory;
    const auto result = DownloadService::download(
        {QUrl(QStringLiteral("http://origin.invalid/payload"))},
        destinationIn(directory), sha256(payload), proxy, quickPolicy());

    require(result.succeeded(), "download through local HTTP proxy failed");
    require(readFile(destinationIn(directory)) == payload, "proxy response body was incorrect");
    require(proxyServer.requestCount() == 1, "proxy did not receive one request");
    require(requestMethod == QByteArray("GET"), "proxy received the wrong method");
    require(requestTarget == QByteArray("http://origin.invalid/payload"),
        "proxy did not receive an absolute-form request target");
    require(requestHost == QByteArray("origin.invalid"), "proxy received the wrong Host header");
}

void testDownloadMirrorCandidateContracts()
{
    const QUrl source(QStringLiteral("https://github.com/example/project/releases/download/v1/package.zip"));
    const auto channel = QStringLiteral("files");
    const auto proxy = QStringLiteral("proxy");

    const auto explicitProxy = DownloadMirrors::candidates(source, channel, true, proxy, {}, true);
    require(!explicitProxy.isEmpty() && explicitProxy.first().host() == QStringLiteral("gh-proxy.com"),
        "explicit GitHub release mirror did not take priority");
    require(explicitProxy.contains(source), "explicit mirror candidates lost the original release URL");

    const auto withoutHash = DownloadMirrors::candidates(source, channel, true, proxy, {}, false);
    require(withoutHash == QVector<QUrl>{source}, "no-digest download did not keep only the original URL");

    const auto official = DownloadMirrors::candidates(source, channel, true, QStringLiteral("official"), {}, true);
    require(official == QVector<QUrl>{source}, "official route did not keep only the original URL");
}

void testNetworkCommandPlanPreservesPipInputs()
{
    RoutePolicy pip;
    pip.channel = QStringLiteral("pip");
    pip.enabled = true;
    RoutePolicy git;
    git.channel = QStringLiteral("git");
    git.enabled = true;
    const QStringList install = {QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("install")};

    const auto explicitIndex = NetworkCommandRunner::plan(QStringLiteral("python.exe"), install + QStringList{
        QStringLiteral("--index-url"), QStringLiteral("https://private.example/simple"),
        QStringLiteral("example-package")}, pip, git);
    require(explicitIndex.pip && explicitIndex.preserveExplicitIndex, "explicit index was not preserved");
    require(explicitIndex.indexSources.isEmpty(), "automatic mirror routes would replace the explicit pip index");

    const auto noIndex = NetworkCommandRunner::plan(
        QStringLiteral("python.exe"), install + QStringList{QStringLiteral("--no-index"), QStringLiteral("clone")}, pip, git);
    require(noIndex.pip && !noIndex.git && noIndex.indexSources.isEmpty(),
        "pip package name was treated as a Git operation or --no-index received automatic index routes");

    const auto gitClone = NetworkCommandRunner::plan(QStringLiteral("git.exe"),
        {QStringLiteral("clone"), QStringLiteral("https://github.com/example/project.git")}, pip, git);
    require(gitClone.git && !gitClone.pip && !gitClone.indexSources.isEmpty(), "Git clone route was not planned");
}

void testAutomaticMirrorPriorityAndOfficialFallback()
{
    const auto officialRoutes = MirrorRouter::rank(
        QStringLiteral("pip"), QStringLiteral("official"), QString(), {});
    require(!officialRoutes.isEmpty(), "explicit official route returned no source");
    const auto official = officialRoutes.first();

    const auto catalog = MirrorRouter::catalog(QStringLiteral("pip"));
    const auto ali = std::find_if(catalog.cbegin(), catalog.cend(), [](const Source& source) {
        return source.key == QStringLiteral("ali");
    });
    require(ali != catalog.cend(), "Aliyun pip mirror was missing from the catalog");

    HttpFixture slowEndpoint([](const HttpRequest&) {
        HttpReply reply;
        reply.status = 204;
        reply.reason = "No Content";
        reply.headerDelayMs = 70;
        return reply;
    });
    HttpFixture fastEndpoint([](const HttpRequest&) {
        HttpReply reply;
        reply.status = 204;
        reply.reason = "No Content";
        return reply;
    });

    const auto officialProbe = MirrorRouter::probe(
        QStringLiteral("pip"), official, slowEndpoint.url(), QNetworkProxy(QNetworkProxy::NoProxy),
        std::chrono::milliseconds(500));
    const auto aliProbe = MirrorRouter::probe(
        QStringLiteral("pip"), *ali, fastEndpoint.url(), QNetworkProxy(QNetworkProxy::NoProxy),
        std::chrono::milliseconds(500));
    require(officialProbe.latencyMs.has_value(), "official loopback probe failed");
    require(aliProbe.latencyMs.has_value(), "Aliyun loopback probe failed");
    require(officialProbe.source.url == official.url, "official probe changed its formal URL");
    require(aliProbe.source.url == ali->url, "Aliyun probe changed its formal URL");

    const auto automatic = MirrorRouter::rank(
        QStringLiteral("pip"), QStringLiteral("auto"), QString(), {officialProbe, aliProbe});
    const auto aliPosition = std::find_if(automatic.cbegin(), automatic.cend(), [](const Source& source) {
        return source.key == QStringLiteral("ali");
    });
    const auto officialPosition = std::find_if(automatic.cbegin(), automatic.cend(), [](const Source& source) {
        return source.key == QStringLiteral("official");
    });
    require(aliPosition != automatic.cend() && officialPosition != automatic.cend(),
        "automatic ranking omitted a healthy route");
    require(aliPosition < officialPosition, "automatic ranking ignored faster Aliyun probe");

    HttpFixture failedEndpoint([](const HttpRequest&) {
        HttpReply reply;
        reply.status = 503;
        reply.reason = "Service Unavailable";
        return reply;
    });
    const auto failedAliProbe = MirrorRouter::probe(
        QStringLiteral("pip"), *ali, failedEndpoint.url(), QNetworkProxy(QNetworkProxy::NoProxy),
        std::chrono::milliseconds(500));
    require(!failedAliProbe.latencyMs.has_value(), "503 mirror probe was reported healthy");
    const auto fallback = MirrorRouter::rank(
        QStringLiteral("pip"), QStringLiteral("auto"), QString(), {failedAliProbe});
    const auto fallbackOfficial = std::find_if(
        fallback.cbegin(), fallback.cend(), [](const Source& source) {
            return source.key == QStringLiteral("official");
        });
    require(fallbackOfficial != fallback.cend(), "official route was missing after mirror probe failure");
}

void testTransportFailureClassification()
{
    require(NetworkCommandRunner::isTransportFailure(QStringLiteral("connection reset by peer")),
        "connection reset was not classified as a transport failure");
    require(NetworkCommandRunner::isTransportFailure(QStringLiteral("TLS handshake timed out")),
        "TLS timeout was not classified as a transport failure");
    require(!NetworkCommandRunner::isTransportFailure(QStringLiteral("fatal: repository not found")),
        "permanent repository error was classified as transient");
}

void testHttp500And429Retries()
{
    for (const int retryStatus : {500, 429}) {
        int requestCount = 0;
        const QByteArray payload("recovered after HTTP retry");
        HttpFixture fixture([&](const HttpRequest&) {
            HttpReply reply;
            if (++requestCount == 1) {
                reply.status = retryStatus;
                reply.reason = retryStatus == 429 ? "Too Many Requests" : "Server Error";
            } else {
                reply.body = payload;
            }
            return reply;
        });

        QTemporaryDir directory;
        const auto result = DownloadService::download(
            {fixture.url()}, destinationIn(directory), {},
            QNetworkProxy(QNetworkProxy::NoProxy), quickPolicy(2));
        require(result.succeeded(), "retryable HTTP status did not recover");
        require(result.attempts == 2, "HTTP retry attempt count was incorrect");
        require(readFile(destinationIn(directory)) == payload, "HTTP retry returned the wrong body");
        require(fixture.requestCount() == 2, "HTTP retry request count was incorrect");
    }
}

void testCandidateFallbackAndAllFailurePreservesDestination()
{
    const QByteArray payload("mirror fallback payload");
    HttpFixture missingMirror([](const HttpRequest&) {
        HttpReply reply;
        reply.status = 404;
        reply.reason = "Not Found";
        return reply;
    });
    HttpFixture healthyMirror([payload](const HttpRequest&) {
        HttpReply reply;
        reply.body = payload;
        return reply;
    });

    QTemporaryDir successfulDirectory;
    const auto fallbackResult = DownloadService::download(
        {missingMirror.url(), healthyMirror.url()}, destinationIn(successfulDirectory),
        sha256(payload), QNetworkProxy(QNetworkProxy::NoProxy), quickPolicy(1));
    require(fallbackResult.succeeded(), "download did not fall back after candidate 404");
    require(fallbackResult.sourceIndex == 1, "download did not select the second mirror candidate");
    require(readFile(destinationIn(successfulDirectory)) == payload, "mirror fallback body was incorrect");
    require(missingMirror.requestCount() == 1 && healthyMirror.requestCount() == 1,
        "candidate fallback request counts were incorrect");

    HttpFixture unavailableMirror([](const HttpRequest&) {
        HttpReply reply;
        reply.status = 503;
        reply.reason = "Service Unavailable";
        return reply;
    });
    QTemporaryDir failureDirectory;
    const auto destination = destinationIn(failureDirectory);
    writeFile(destination, "keep old file");
    auto policy = quickPolicy(1);
    policy.maxTotalAttempts = 2;
    const auto failedResult = DownloadService::download(
        {missingMirror.url(), unavailableMirror.url()}, destination, {},
        QNetworkProxy(QNetworkProxy::NoProxy), policy);
    require(!failedResult.succeeded(), "download unexpectedly succeeded when all candidates failed");
    require(readFile(destination) == QByteArray("keep old file"),
        "all-candidate failure replaced the existing destination");
    require(!hasPartFile(failureDirectory), "all-candidate failure left a staging file");
}

void testValidHashDownloadAndAtomicReplacement()
{
    const QByteArray payload("verified local download payload");
    QTemporaryDir directory;
    require(directory.isValid(), "temporary directory unavailable");
    const auto destination = destinationIn(directory);
    writeFile(destination, "old contents");

    bool sawPartialDownload = false;
    bool oldFileVisibleWhileDownloadWasInProgress = true;
    HttpFixture fixture([payload](const HttpRequest&) {
        HttpReply reply;
        reply.body = payload;
        reply.bodyChunkSize = 2;
        reply.bodyChunkDelayMs = 15;
        reply.headers.insert("ETag", "\"version-1\"");
        return reply;
    });
    const auto result = DownloadService::download({fixture.url()}, destination, sha256(payload),
        QNetworkProxy(QNetworkProxy::NoProxy), quickPolicy(), [&](qint64 received, std::optional<qint64>) {
            if (received > 0 && received < payload.size()) {
                sawPartialDownload = true;
                QFile existing(destination);
                oldFileVisibleWhileDownloadWasInProgress = oldFileVisibleWhileDownloadWasInProgress
                    && existing.open(QIODevice::ReadOnly) && existing.readAll() == QByteArray("old contents");
            }
        });
    require(result.succeeded(), "valid SHA-256 download failed");
    require(result.bytes == payload.size(), "download byte count is wrong");
    require(readFile(destination) == payload, "downloaded content differs");
    require(sawPartialDownload && oldFileVisibleWhileDownloadWasInProgress,
        "existing destination was not preserved during a partial download");
    require(!hasPartFile(directory), "successful download left a staging file");
}

void testBadHashPreservesExistingFile()
{
    const QByteArray payload("untrusted bytes");
    HttpFixture fixture([payload](const HttpRequest&) {
        HttpReply reply;
        reply.body = payload;
        return reply;
    });
    QTemporaryDir directory;
    const auto destination = destinationIn(directory);
    writeFile(destination, "keep existing file");
    auto policy = quickPolicy(1);
    policy.maxTotalAttempts = 1;
    const auto result = DownloadService::download({fixture.url()}, destination, sha256("different bytes"),
        QNetworkProxy(QNetworkProxy::NoProxy), policy);
    if (result.error != ErrorKind::Integrity) {
        throw std::runtime_error("bad digest was not reported as integrity failure: "
            + result.message.toStdString());
    }
    require(readFile(destination) == QByteArray("keep existing file"), "bad digest replaced the existing file");
    require(!hasPartFile(directory), "hash failure left a staging file");
}

void testRangeAndIfRangeAfterInterruptedResponse()
{
    const QByteArray payload("range-resume");
    HttpFixture fixture([payload](const HttpRequest& request) {
        HttpReply reply;
        reply.headers.insert("ETag", "\"stable\"");
        if (request.headers.value("range").isEmpty()) {
            reply.body = payload;
            reply.closeAfterBodyBytes = 5;
            reply.headers.insert("Content-Length", QByteArray::number(payload.size()));
            return reply;
        }
        reply.status = 206;
        reply.reason = "Partial Content";
        reply.body = payload.mid(5);
        reply.headers.insert("Content-Range", "bytes 5-11/12");
        return reply;
    });
    QTemporaryDir directory;
    const auto result = DownloadService::download({fixture.url()}, destinationIn(directory), {},
        QNetworkProxy(QNetworkProxy::NoProxy), quickPolicy());
    require(result.succeeded(), "range-resumed download failed");
    require(readFile(destinationIn(directory)) == payload, "range resume duplicated or lost bytes");
    require(fixture.requestCount() == 2, "range resume had an unexpected request count");
    require(fixture.requests().at(1).headers.value("range") == "bytes=5-",
        "retry request did not send the expected Range header");
    require(fixture.requests().at(1).headers.value("if-range") == "\"stable\"",
        "retry request did not send the strong ETag in If-Range");
}

void testRedirectedRangeCannotContinueAcrossUrl()
{
    const QByteArray interruptedPayload("original-package-version");
    const QByteArray completePayload("replacement-package");
    const QByteArray etag("\"same-validator\"");
    int fullRequests = 0;
    HttpFixture fixture([&](const HttpRequest& request) {
        HttpReply reply;
        reply.headers.insert("ETag", etag);
        if (request.target == "/target") {
            reply.status = 206;
            reply.reason = "Partial Content";
            reply.body = QByteArray(interruptedPayload.size() - 5, 'z');
            reply.headers.insert("Content-Range",
                "bytes 5-" + QByteArray::number(interruptedPayload.size() - 1)
                    + "/" + QByteArray::number(interruptedPayload.size()));
        } else if (!request.headers.value("range").isEmpty()) {
            reply.status = 302;
            reply.reason = "Found";
            reply.headers.insert("Location", "/target");
        } else if (++fullRequests == 1) {
            reply.body = interruptedPayload;
            reply.closeAfterBodyBytes = 5;
        } else {
            reply.body = completePayload;
        }
        return reply;
    });

    QTemporaryDir directory;
    const auto destination = destinationIn(directory);
    writeFile(destination, "previous destination");
    const auto result = DownloadService::download({fixture.url("/start")}, destination, {},
        QNetworkProxy(QNetworkProxy::NoProxy), quickPolicy(3));
    require(result.succeeded() && result.attempts == 3, "download did not restart after redirect");
    require(readFile(destination) == completePayload, "redirected partial response was appended");
    require(fixture.requestCount() == 4, "redirect produced an unexpected request sequence");
    const auto& requests = fixture.requests();
    require(requests.at(0).target == "/start" && requests.at(0).headers.value("range").isEmpty(),
        "initial request was not a full download");
    require(requests.at(1).target == "/start" && requests.at(1).headers.value("range") == "bytes=5-"
            && requests.at(1).headers.value("if-range") == etag,
        "retry did not request a resume");
    require(requests.at(2).target == "/target" && requests.at(2).headers.value("range") == "bytes=5-",
        "redirected request did not reach the different resource with Range");
    require(requests.at(3).target == "/start" && requests.at(3).headers.value("range").isEmpty(),
        "retry after redirect kept the partial state");
    require(!hasPartFile(directory), "redirect recovery left a staging file");
}

void testRangeRequestWith200RestartsOutput()
{
    const QByteArray partial("partial-body");
    const QByteArray replacement("replacement-body");
    HttpFixture fixture([partial, replacement](const HttpRequest& request) {
        HttpReply reply;
        if (request.headers.value("range").isEmpty()) {
            reply.body = partial;
            reply.closeAfterBodyBytes = 4;
            reply.headers.insert("Content-Length", QByteArray::number(partial.size()));
            reply.headers.insert("ETag", "\"old\"");
            return reply;
        }
        reply.body = replacement;
        return reply;
    });
    QTemporaryDir directory;
    const auto result = DownloadService::download({fixture.url()}, destinationIn(directory), {},
        QNetworkProxy(QNetworkProxy::NoProxy), quickPolicy());
    require(result.succeeded(), "full response after range retry failed");
    require(readFile(destinationIn(directory)) == replacement, "200 response was appended to partial output");
    require(fixture.requestCount() == 2, "200 range reset request count is incorrect");
}

void testInvalid206IsRejectedAndRetried()
{
    const QByteArray payload("complete-body");
    HttpFixture fixture([payload](const HttpRequest& request) {
        HttpReply reply;
        if (request.headers.value("range").isEmpty()) {
            reply.body = payload;
            reply.closeAfterBodyBytes = 3;
            reply.headers.insert("Content-Length", QByteArray::number(payload.size()));
            reply.headers.insert("ETag", "\"stable\"");
            return reply;
        }
        reply.status = 206;
        reply.reason = "Partial Content";
        reply.body = payload.mid(3);
        reply.headers.insert("Content-Range", "bytes 2-12/13");
        reply.headers.insert("ETag", "\"stable\"");
        return reply;
    });
    QTemporaryDir directory;
    auto policy = quickPolicy(2);
    const auto result = DownloadService::download({fixture.url()}, destinationIn(directory), {},
        QNetworkProxy(QNetworkProxy::NoProxy), policy);
    require(!result.succeeded(), "206 with wrong range start was accepted");
    require(!QFile::exists(destinationIn(directory)), "invalid partial response created final output");
    require(!hasPartFile(directory), "invalid partial response left a staging file");
}

void testHeaderIdleTimeoutRetries()
{
    int requests = 0;
    const QByteArray payload("header-timeout-recovered");
    HttpFixture fixture([&](const HttpRequest&) {
        HttpReply reply;
        if (++requests == 1) {
            reply.headerDelayMs = 180;
            reply.body = "late response";
        } else {
            reply.body = payload;
        }
        return reply;
    });
    QTemporaryDir directory;
    auto policy = quickPolicy(2);
    policy.idleTimeout = std::chrono::milliseconds(50);
    const auto result = DownloadService::download({fixture.url()}, destinationIn(directory), {},
        QNetworkProxy(QNetworkProxy::NoProxy), policy);
    require(result.succeeded(), "header idle timeout did not recover");
    require(fixture.requestCount() == 2, "header timeout retry count is incorrect");
}

void testBodyIdleTimeoutRetries()
{
    const QByteArray payload("body-timeout-recovered");
    HttpFixture fixture([payload](const HttpRequest& request) {
        HttpReply reply;
        if (request.headers.value("range").isEmpty()) {
            reply.body = payload;
            reply.bodyChunkSize = 2;
            reply.bodyChunkDelayMs = 180;
            reply.headers.insert("Content-Length", QByteArray::number(payload.size()));
            reply.headers.insert("ETag", "\"body-timeout\"");
            return reply;
        }
        const QByteArray rangeHeader = request.headers.value("range");
        const QByteArray rangeValue = rangeHeader.startsWith("bytes=")
            ? rangeHeader.mid(6) : QByteArray();
        const auto separator = rangeValue.indexOf('-');
        bool ok = false;
        const int parsedOffset = separator > 0 ? rangeValue.left(separator).toInt(&ok) : -1;
        const auto safeOffset = ok && parsedOffset >= 0 ? parsedOffset : payload.size();
        reply.status = 206;
        reply.reason = "Partial Content";
        reply.body = payload.mid(safeOffset);
        reply.headers.insert("Content-Range", QByteArray("bytes ") + QByteArray::number(safeOffset)
            + "-" + QByteArray::number(payload.size() - 1) + "/" + QByteArray::number(payload.size()));
        reply.headers.insert("ETag", "\"body-timeout\"");
        return reply;
    });
    QTemporaryDir directory;
    auto policy = quickPolicy(2);
    policy.idleTimeout = std::chrono::milliseconds(50);
    const auto result = DownloadService::download({fixture.url()}, destinationIn(directory), {},
        QNetworkProxy(QNetworkProxy::NoProxy), policy);
    require(result.succeeded(), "body idle timeout did not recover");
    require(readFile(destinationIn(directory)) == payload, "body timeout retry produced wrong bytes");
    require(fixture.requestCount() == 2, "body timeout request count is incorrect");
}

void testCancellationDuringBodyAndBackoff()
{
    {
        HttpFixture fixture([](const HttpRequest&) {
            HttpReply reply;
            reply.body = QByteArray(100, 'x');
            reply.bodyChunkSize = 1;
            reply.bodyChunkDelayMs = 100;
            return reply;
        });
        QTemporaryDir directory;
        std::atomic_bool cancelled = false;
        const auto destination = destinationIn(directory);
        writeFile(destination, "keep old file");
        const auto result = DownloadService::download({fixture.url()}, destination, {},
            QNetworkProxy(QNetworkProxy::NoProxy), quickPolicy(3),
            [&cancelled](qint64, std::optional<qint64>) { cancelled.store(true); },
            [&cancelled] { return cancelled.load(); });
        require(result.error == ErrorKind::Cancelled, "body cancellation was not reported");
        require(readFile(destination) == "keep old file", "body cancellation replaced the existing destination");
        require(!hasPartFile(directory), "body cancellation left a staging file");
    }
    {
        std::atomic_bool cancelled = false;
        QTimer cancellationTimer;
        cancellationTimer.setSingleShot(true);
        QObject::connect(&cancellationTimer, &QTimer::timeout, [&cancelled] { cancelled.store(true); });
        HttpFixture fixture([&cancellationTimer](const HttpRequest&) {
            cancellationTimer.start(100);
            HttpReply reply;
            reply.status = 503;
            reply.reason = "Service Unavailable";
            return reply;
        });
        QTemporaryDir directory;
        auto policy = quickPolicy(2);
        policy.retryDelay = std::chrono::milliseconds(500);
        policy.maxRetryDelay = policy.retryDelay;
        const auto result = DownloadService::download({fixture.url()}, destinationIn(directory), {},
            QNetworkProxy(QNetworkProxy::NoProxy), policy, {},
            [&cancelled] { return cancelled.load(); });
        require(result.error == ErrorKind::Cancelled, "backoff cancellation was not reported");
        require(fixture.requestCount() == 1, "retry started after backoff cancellation");
        require(!hasPartFile(directory), "backoff cancellation left a staging file");
    }
}

void testEmptySourceListIsRejected()
{
    QTemporaryDir directory;
    const auto result = DownloadService::download({}, destinationIn(directory), {},
        QNetworkProxy(QNetworkProxy::NoProxy), quickPolicy());

    require(result.error == ErrorKind::InvalidInput, "empty source list was not rejected");
    require(!QFile::exists(destinationIn(directory)), "empty source list created a destination file");
    require(!hasPartFile(directory), "empty source list created a staging file");
}

void testMalformedSha256IsRejected()
{
    HttpFixture fixture([](const HttpRequest&) {
        HttpReply reply;
        reply.body = "payload";
        return reply;
    });

    QTemporaryDir directory;
    const auto result = DownloadService::download({fixture.url()}, destinationIn(directory),
        QByteArray("not-a-sha256"), QNetworkProxy(QNetworkProxy::NoProxy), quickPolicy());

    require(result.error == ErrorKind::InvalidInput, "malformed SHA-256 was not rejected");
    require(fixture.requestCount() == 0, "request was sent for malformed SHA-256 input");
    require(!QFile::exists(destinationIn(directory)), "malformed SHA-256 created a destination file");
    require(!hasPartFile(directory), "malformed SHA-256 created a staging file");
}

void testDestinationWriteFailurePreservesExistingDirectory()
{
    QTemporaryDir directory;
    const auto destination = destinationIn(directory, QStringLiteral("existing-target"));
    require(QDir().mkpath(destination), "could not create destination directory");
    const auto marker = QDir(destination).filePath(QStringLiteral("keep.txt"));
    writeFile(marker, "preserved");
    HttpFixture fixture([](const HttpRequest&) {
        HttpReply reply;
        reply.body = "payload";
        return reply;
    });
    const auto result = DownloadService::download({fixture.url()}, destination, {},
        QNetworkProxy(QNetworkProxy::NoProxy), quickPolicy(1));
    require(result.error == ErrorKind::Io, "destination write failure was not reported as I/O");
    require(readFile(marker) == QByteArray("preserved"), "failed replacement damaged existing directory contents");
    require(!hasPartFile(directory), "destination write failure left a staging file");
}

using Test = std::pair<const char*, std::function<void()>>;

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    std::cout << std::unitbuf;
    const std::vector<Test> tests = {
        {"proxy parsing and validation", testProxyParsingAndValidation},
        {"injected probe and explicit ranking", testInjectedMirrorProbeAndRanking},
        {"HTTP requests use the configured proxy", testHttpRequestsUseConfiguredProxy},
        {"download mirror candidate contracts", testDownloadMirrorCandidateContracts},
        {"pip command plan preserves inputs", testNetworkCommandPlanPreservesPipInputs},
        {"automatic mirror priority and official fallback", testAutomaticMirrorPriorityAndOfficialFallback},
        {"transport failure classification", testTransportFailureClassification},
        {"HTTP 500 and 429 retries", testHttp500And429Retries},
        {"candidate fallback and all-failure preservation", testCandidateFallbackAndAllFailurePreservesDestination},
        {"verified download and atomic replacement", testValidHashDownloadAndAtomicReplacement},
        {"bad hash preserves old file", testBadHashPreservesExistingFile},
        {"Range and If-Range", testRangeAndIfRangeAfterInterruptedResponse},
        {"redirected Range cannot cross URL", testRedirectedRangeCannotContinueAcrossUrl},
        {"200 restarts partial output", testRangeRequestWith200RestartsOutput},
        {"invalid 206", testInvalid206IsRejectedAndRetried},
        {"header idle timeout", testHeaderIdleTimeoutRetries},
        {"body idle timeout", testBodyIdleTimeoutRetries},
        {"cancellation paths", testCancellationDuringBodyAndBackoff},
        {"empty source list rejected", testEmptySourceListIsRejected},
        {"malformed SHA-256 rejected", testMalformedSha256IsRejected},
        {"destination write failure", testDestinationWriteFailurePreservesExistingDirectory},
    };

    int failures = 0;
    for (const auto& [name, test] : tests) {
        try {
            test();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    }
    std::cout << (tests.size() - static_cast<std::size_t>(failures)) << "/"
              << tests.size() << " tests passed\n";
    return failures == 0 ? 0 : 1;
}
