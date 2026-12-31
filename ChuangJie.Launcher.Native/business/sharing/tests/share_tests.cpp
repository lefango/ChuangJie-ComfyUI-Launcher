#include "cj/business/sharing/share_http_server.hpp"
#include "cj/business/sharing/share_relay.hpp"
#include "cj/business/sharing/share_service.hpp"
#include "cj/business/sharing/share_store.hpp"
#include "cj/business/sharing/share_tunnel.hpp"
#include "cj/business/sharing/zip_writer.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QThread>
#include <QUrl>

#include <chrono>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace cj::sharing;

namespace {

void require(bool condition, const QString& message)
{
    if (!condition) {
        throw std::runtime_error(message.toStdString());
    }
}

QByteArray bytesFor(const QByteArray& prefix, int size, int tail = 0)
{
    QByteArray bytes = prefix;
    while (bytes.size() < size) {
        bytes.append(static_cast<char>((bytes.size() * 37 + tail) & 0xff));
    }
    return bytes.left(size);
}

void writeFile(const QString& path, const QByteArray& bytes)
{
    require(QDir().mkpath(QFileInfo(path).absolutePath()), QStringLiteral("mkdir failed: ") + path);
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate), QStringLiteral("open failed: ") + path);
    require(file.write(bytes) == bytes.size(), QStringLiteral("write failed: ") + path);
}

void run(const QString& name, const std::function<void(const QString&)>& body)
{
    QTemporaryDir temporary;
    require(temporary.isValid(), QStringLiteral("temporary directory failed"));
    try {
        body(temporary.path());
        std::cout << "[PASS] " << name.toStdString() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << name.toStdString() << ": " << error.what() << '\n';
        throw;
    }
}

struct HttpResult {
    int status = 0;
    QHash<QByteArray, QByteArray> headers;
    QByteArray body;
};

HttpResult request(const QUrl& base, const QByteArray& method, const QByteArray& path,
    const QVector<QPair<QByteArray, QByteArray>>& headers = {}, const QByteArray& body = {},
    const QByteArray& hostOverride = {})
{
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, base.port());
    require(socket.waitForConnected(5000), QStringLiteral("socket connect failed"));
    QByteArray hostHeader = hostOverride;
    for (const auto& header : headers) {
        if (header.first.compare("Host", Qt::CaseInsensitive) == 0) {
            hostHeader = header.second;
        }
    }
    if (hostHeader.isEmpty()) {
        hostHeader = QByteArray("127.0.0.1:") + QByteArray::number(base.port());
    }
    QByteArray payload = method + ' ' + path + " HTTP/1.1\r\nHost: "
        + hostHeader + "\r\nConnection: close\r\n";
    for (const auto& header : headers) {
        if (header.first.compare("Host", Qt::CaseInsensitive) == 0) {
            continue;
        }
        payload += header.first + ": " + header.second + "\r\n";
    }
    if (!body.isEmpty()) {
        payload += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    }
    payload += "\r\n";
    payload += body;
    require(socket.write(payload) == payload.size(), QStringLiteral("request write failed"));
    require(socket.waitForBytesWritten(5000), QStringLiteral("request flush failed"));

    QByteArray raw;
    QElapsedTimer elapsed;
    elapsed.start();
    while (socket.state() == QAbstractSocket::ConnectedState || socket.bytesAvailable() > 0) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        raw.append(socket.readAll());
        if (raw.contains("\r\n\r\n")) {
            const int headerEnd = raw.indexOf("\r\n\r\n");
            const QByteArray head = raw.left(headerEnd);
            const QList<QByteArray> statusLine = head.left(head.indexOf('\n')).trimmed().split(' ');
            const int statusCode = statusLine.size() >= 2 ? statusLine.at(1).toInt() : 0;
            int contentLength = 0;
            for (const QByteArray& line : head.split('\n')) {
                if (line.toLower().startsWith("content-length:")) {
                    contentLength = line.mid(15).trimmed().toInt();
                }
            }
            if (method == "HEAD" || statusCode == 204 || statusCode == 304) {
                contentLength = 0;
            }
            if (raw.size() >= headerEnd + 4 + contentLength) {
                raw.truncate(headerEnd + 4 + contentLength);
                break;
            }
        }
        if (elapsed.elapsed() > 15000) {
            break;
        }
        QThread::msleep(1);
    }
    const int headerEnd = raw.indexOf("\r\n\r\n");
    require(headerEnd > 0, QStringLiteral("malformed HTTP response: ") + QString::fromLatin1(raw.left(200)));
    const QList<QByteArray> lines = raw.left(headerEnd).split('\n');
    HttpResult result;
    const QList<QByteArray> status = lines.first().trimmed().split(' ');
    require(status.size() >= 2, QStringLiteral("malformed status line"));
    result.status = status.at(1).toInt();
    for (int index = 1; index < lines.size(); ++index) {
        const QByteArray line = lines.at(index).trimmed();
        const int separator = line.indexOf(':');
        if (separator > 0) {
            result.headers.insert(line.left(separator).trimmed().toLower(), line.mid(separator + 1).trimmed());
        }
    }
    result.body = raw.mid(headerEnd + 4);
    return result;
}

ShareLibrary sampleLibrary(const QString& root)
{
    ShareLibrary library;
    library.revision = 7;
    library.categories = {
        ShareCategory{QStringLiteral("root"), QStringLiteral("根"), QString(), QStringLiteral("根/.category-cover.png")},
        ShareCategory{QStringLiteral("child"), QStringLiteral("子"), QStringLiteral("root"), std::nullopt},
        ShareCategory{QStringLiteral("other"), QStringLiteral("其他"), QString(), std::nullopt},
    };
    library.materials = {
        ShareMaterial{QStringLiteral("a"), QStringLiteral("A"), QStringLiteral("root"), QStringLiteral("note-a"),
            QStringLiteral("根/A.png"), QStringLiteral("2026-12-30T00:00:00.000Z")},
        ShareMaterial{QStringLiteral("b"), QStringLiteral("B"), QStringLiteral("child"), QString(),
            QStringLiteral("根/子/B.png"), QStringLiteral("2026-12-30T00:00:00.000Z")},
        ShareMaterial{QStringLiteral("c"), QStringLiteral("C"), QStringLiteral("other"), QString(),
            QStringLiteral("其他/C.png"), QStringLiteral("2026-12-30T00:00:00.000Z")},
    };
    const QByteArray red = bytesFor(QByteArray::fromHex("89504e470d0a1a0a"), 8, 1);
    writeFile(QDir(root).filePath(QStringLiteral("根/.category-cover.png")), red);
    writeFile(QDir(root).filePath(QStringLiteral("根/A.png")), bytesFor(QByteArray::fromHex("89504e470d0a1a0a"), 4096, 2));
    writeFile(QDir(root).filePath(QStringLiteral("根/子/B.png")), bytesFor(QByteArray::fromHex("89504e470d0a1a0a"), 2048, 3));
    writeFile(QDir(root).filePath(QStringLiteral("其他/C.png")), bytesFor(QByteArray::fromHex("89504e470d0a1a0a"), 1024, 4));
    return library;
}

void testSelectionAndStore(const QString& root)
{
    ShareLibrary library = sampleLibrary(QDir(root).filePath(QStringLiteral("library")));
    ShareSelection selection;
    selection.all = false;
    selection.categories.insert(QStringLiteral("root"), true);
    selection.materials.insert(QStringLiteral("b"), false);
    ShareSelectionSnapshot snapshot;
    require(selection.apply(library, &snapshot).ok(), QStringLiteral("selection apply failed"));
    require(snapshot.materials.size() == 1 && snapshot.materials.first().id == QStringLiteral("a"),
        QStringLiteral("explicit material exclusion failed"));
    require(snapshot.categories.size() == 2, QStringLiteral("visible category closure failed"));

    library.materials.append(ShareMaterial{QStringLiteral("d"), QStringLiteral("D"), QStringLiteral("child"),
        QString(), QStringLiteral("根/子/D.png"), QStringLiteral("2026-12-30T00:00:00.000Z")});
    ShareSelection inherited;
    inherited.categories.insert(QStringLiteral("root"), true);
    require(inherited.apply(library, &snapshot).ok() && snapshot.materials.size() == 3,
        QStringLiteral("dynamic child material inheritance failed"));

    const QString storeDirectory = QDir(root).filePath(QStringLiteral("shares"));
    ShareStore store(storeDirectory, ShareSecretProtector::identity());
    MaterialShare created;
    require(store.create(selection, 2, QStringLiteral("hours"), QStringLiteral("备注"),
        QStringLiteral("secret"), false, &created).ok(), QStringLiteral("create failed"));
    require(created.hasPassword() && created.verifyPassword(QStringLiteral("secret"))
        && !created.verifyPassword(QStringLiteral("wrong")), QStringLiteral("password verification failed"));
    MaterialShare reused;
    require(store.create(ShareSelection{true, {}, {}}, 30, QStringLiteral("minutes"), QString(),
        QString(), true, &reused).ok() && reused.verifyPassword(QStringLiteral("secret")),
        QStringLiteral("password reuse failed"));
    require(store.change(created.token, QStringLiteral("cancel")).ok(), QStringLiteral("cancel failed"));
    std::optional<MaterialShare> found;
    require(store.find(created.token, &found).ok() && !found.has_value(), QStringLiteral("cancelled share visible"));
    require(store.find(created.token, &found, true).ok() && found.has_value(), QStringLiteral("cancelled share missing"));
    require(store.change(created.token, QStringLiteral("restore")).ok(), QStringLiteral("restore failed"));
    require(store.find(created.token, &found).ok() && found.has_value(), QStringLiteral("restored share missing"));
    ShareSelection edited;
    edited.categories.insert(QStringLiteral("other"), true);
    require(store.change(created.token, QStringLiteral("edit"), edited).ok(), QStringLiteral("edit failed"));
    require(store.find(created.token, &found).ok() && found->selection.categories.value(QStringLiteral("other")),
        QStringLiteral("edit not persisted"));
    const QByteArray salt = QByteArray::fromHex("000102030405060708090a0b0c0d0e0f");
    const QByteArray expected = QByteArray::fromBase64("QFlfUt5TOWL+Z9/JFnAgF7qiOQjh4m6hInZukhW81AM=");
    require(ShareStore::derivePassword(QStringLiteral("secret"), salt, 600'000) == expected,
        QStringLiteral("PBKDF2 compatibility failed"));
}

void testZipWriter(const QString& root)
{
    const QString first = QDir(root).filePath(QStringLiteral("一.png"));
    const QString second = QDir(root).filePath(QStringLiteral("二.png"));
    writeFile(first, bytesFor(QByteArrayLiteral("first-"), 5000, 1));
    writeFile(second, bytesFor(QByteArrayLiteral("second-"), 1000, 2));
    const QString archive = QDir(root).filePath(QStringLiteral("out.zip"));
    const ZipError error = ZipWriter::writeStored(archive, {
        ZipEntrySource{QStringLiteral("素材.png"), first, QFileInfo(first).size()},
        ZipEntrySource{QStringLiteral("素材.png"), second, QFileInfo(second).size()},
    });
    require(error.ok(), QStringLiteral("zip write failed: ") + error.message);
    QProcess python;
    python.start(QStringLiteral("python"), {
        QStringLiteral("-c"),
        QStringLiteral("import sys,zipfile; z=zipfile.ZipFile(sys.argv[1]); "
                       "names=[i.filename for i in z.infolist()]; "
                       "assert z.testzip() is None; "
                       "assert names==['\\u7d20\\u6750.png','\\u7d20\\u6750 (2).png'], repr(names); "
                       "assert all(i.compress_type==0 for i in z.infolist()); "
                       "print('OK')"),
        archive,
    });
    require(python.waitForFinished(10000) && python.exitCode() == 0,
        QStringLiteral("python zip validation failed: ") + QString::fromUtf8(python.readAllStandardError()));
    require(python.readAllStandardOutput().contains("OK"), QStringLiteral("zip duplicate naming failed"));
}

class FakeTunnelProcess final : public TunnelProcess {
public:
    explicit FakeTunnelProcess(QString* output) : output_(std::move(output)) {}
    bool start(const TunnelInvocation& invocation) override
    {
        started_ = true;
        arguments_ = invocation.arguments;
        return true;
    }
    bool isRunning() const override { return started_ && !stopped_; }
    void stop() override { stopped_ = true; }
    QByteArray takeOutput() override
    {
        const QByteArray result = output_->toUtf8();
        output_->clear();
        return result;
    }
    bool waitForOutput(std::chrono::milliseconds) override { return true; }

    bool started_ = false;
    bool stopped_ = false;
    QStringList arguments_;
    QString* output_;
};

class FakeTunnelFactory final : public TunnelProcessFactory {
public:
    std::unique_ptr<TunnelProcess> create() override { return std::make_unique<FakeTunnelProcess>(&output); }
    QString output;
};

void testTunnel(const QString& root)
{
    const QString cache = QDir(root).filePath(QStringLiteral("cache"));
    require(QDir().mkpath(cache), QStringLiteral("cache mkdir failed"));
    const QByteArray fakeExecutable = QByteArrayLiteral("not-a-real-cloudflared");
    const QByteArray digest = QCryptographicHash::hash(fakeExecutable, QCryptographicHash::Sha256).toHex();
    TunnelDistribution distribution{QUrl(QStringLiteral("https://example.invalid/cloudflared.exe")),
        QString::fromLatin1(digest)};
    writeFile(QDir(cache).filePath(ShareTunnel::cacheFileName(distribution)), fakeExecutable);
    FakeTunnelFactory factory;
    factory.output = QStringLiteral("INF https://share-test-abc.trycloudflare.com ready\n");
    ShareTunnel tunnel(&factory);
    QString error;
    require(tunnel.start(QUrl(QStringLiteral("http://127.0.0.1:1234")), cache, distribution, &error,
        std::chrono::seconds(2)), QStringLiteral("tunnel start failed: ") + error);
    require(tunnel.running() && tunnel.address().host() == QStringLiteral("share-test-abc.trycloudflare.com"),
        QStringLiteral("tunnel address parse failed"));
    tunnel.stop();
    require(!tunnel.running(), QStringLiteral("tunnel did not stop"));

    TunnelDistribution bad{QUrl(QStringLiteral("https://example.invalid/cloudflared.exe")),
        QString(64, QLatin1Char('0'))};
    require(!tunnel.start(QUrl(QStringLiteral("http://127.0.0.1:1234")), cache, bad, &error),
        QStringLiteral("tunnel accepted mismatched SHA-256"));
}

void testRelay(const QString& root)
{
    Q_UNUSED(root);
    const QDateTime fixed = QDateTime::fromString(QStringLiteral("2026-12-30T00:00:00Z"), Qt::ISODate);
    const ShareRoutes routes{
        QUrl(QStringLiteral("https://share-test.trycloudflare.com")),
        {QUrl(QStringLiteral("https://share-test-relay-1.trycloudflare.com")),
            QUrl(QStringLiteral("https://share-test-relay-2.trycloudflare.com"))},
    };
    ShareRelayAccess access([routes] { return routes; }, [fixed] { return fixed; });
    ShareRelayRequest offer{
        "HEAD", QStringLiteral("share-test.trycloudflare.com"), "/s/0123456789abcdef0123456789abcdef0123456789abcdef/download",
        "id=a", "https://share-test.trycloudflare.com", {}, {}, "\"tag\"", {}, {},
    };
    QByteArray hosts;
    QByteArray grant;
    require(access.offer(offer, &hosts, &grant), QStringLiteral("relay offer failed"));
    require(hosts == "share-test-relay-1.trycloudflare.com,share-test-relay-2.trycloudflare.com",
        QStringLiteral("relay hosts mismatch"));
    ShareRelayRequest relay = offer;
    relay.host = QStringLiteral("share-test-relay-1.trycloudflare.com");
    relay.method = "GET";
    relay.range = "bytes=0-3";
    relay.grant = grant;
    require(access.authorize(relay) == RelayDecision::AuthorizedRelay, QStringLiteral("relay grant rejected"));
    relay.path = "/s/0123456789abcdef0123456789abcdef0123456789abcdef/download";
    relay.query = "id=b";
    require(access.authorize(relay) == RelayDecision::Unauthorized, QStringLiteral("relay grant crossed resource"));
    relay.query = "id=a";
    relay.ifRange = "\"old\"";
    require(access.authorize(relay) == RelayDecision::Unauthorized, QStringLiteral("If-Range accepted on relay"));
    ShareRelayRequest preflight = relay;
    preflight.method = "OPTIONS";
    preflight.accessControlRequestMethod = "GET";
    require(access.authorize(preflight) == RelayDecision::Preflight, QStringLiteral("relay preflight failed"));
}

void testHttpAndService(const QString& root, const QString& staticDirectory)
{
    const QUrl primaryOrigin(QStringLiteral("https://share-test.trycloudflare.com"));
    ShareServiceOptions options;
    options.protector = ShareSecretProtector::identity();
    options.dataDirectory = QDir(root).filePath(QStringLiteral("data/shares"));
    options.libraryRoot = QDir(root).filePath(QStringLiteral("materials/image_library"));
    options.logDirectory = QDir(root).filePath(QStringLiteral("logs/shares"));
    options.staticDirectory = staticDirectory;
#ifdef Q_OS_WIN
    const auto onDisk = ShareLibraryPort::fromLibraryRoot(options.libraryRoot);
    // Both the Windows media service and older installs leave this file after closing its handle.
    writeFile(QDir(options.libraryRoot).filePath(QStringLiteral(".library.lock")), {});
    ShareLibrary persisted;
    require(onDisk.load(&persisted).ok(), QStringLiteral("closed media lock blocked sharing"));
#endif
    options.library = ShareLibraryPort{
        [library = sampleLibrary(options.libraryRoot)](ShareLibrary* out) {
            *out = library;
            return ShareError::success();
        },
        [libraryRoot = options.libraryRoot](const QString& relative) {
            return QDir(libraryRoot).filePath(relative);
        },
    };
    options.preview = [](const QString&, const QString&) {
        return PreviewResult{bytesFor(QByteArrayLiteral("RIFF\0\0\0\0WEBP"), 32, 5), QStringLiteral("image/webp"), {}};
    };
    const QVector<QUrl> relays = {
        QUrl(QStringLiteral("https://relay-one.trycloudflare.com")),
        QUrl(QStringLiteral("https://relay-two.trycloudflare.com")),
    };
    ShareRoutes activeRoutes;
    options.routes = [&activeRoutes] { return activeRoutes; };
    ShareService service(options);
    require(service.start().ok(), QStringLiteral("service start failed: ") + service.lastError());
    const QUrl origin = service.localOrigin();
    const ShareResultEvent created = service.dispatch(QStringLiteral("req-create"), QStringLiteral("create"),
        QJsonObject{
            {QStringLiteral("selection"), QJsonObject{
                {QStringLiteral("all"), false},
                {QStringLiteral("categories"), QJsonObject{{QStringLiteral("root"), true}}},
                {QStringLiteral("materials"), QJsonObject{{QStringLiteral("b"), false}}},
            }},
            {QStringLiteral("duration"), 2},
            {QStringLiteral("unit"), QStringLiteral("hours")},
            {QStringLiteral("note"), QStringLiteral("公开备注")},
            {QStringLiteral("password"), QStringLiteral("pw")},
            {QStringLiteral("reusePassword"), false},
        });
    require(created.ok, QStringLiteral("service create failed: ") + created.error);
    const QJsonArray shares = created.payload.value(QStringLiteral("shares")).toArray();
    require(shares.size() == 1, QStringLiteral("created share missing"));
    const QString token = shares.first().toObject().value(QStringLiteral("token")).toString();
    require(ShareStore::isValidToken(token), QStringLiteral("invalid token"));
    require(shares.first().toObject().value(QStringLiteral("url")).isNull(),
        QStringLiteral("loopback address leaked as a public share URL"));
    activeRoutes = {primaryOrigin, relays};
    const auto published = service.listState().value(QStringLiteral("shares")).toArray().first().toObject();
    require(QUrl(published.value(QStringLiteral("url")).toString()).host() == primaryOrigin.host(),
        QStringLiteral("public share URL did not follow connected tunnel"));
    const QByteArray prefix = "/s/" + token.toLatin1();

    HttpResult page = request(origin, "GET", prefix + "/");
    require(page.status == 200 && page.body.contains("素材分享"), QStringLiteral("page failed"));
    HttpResult catalog = request(origin, "GET", prefix + "/catalog");
    require(catalog.status == 200, QStringLiteral("catalog failed"));
    const QJsonObject catalogJson = QJsonDocument::fromJson(catalog.body).object();
    require(catalogJson.value(QStringLiteral("materials")).toArray().size() == 1
        && !catalogJson.value(QStringLiteral("unlocked")).toBool(), QStringLiteral("catalog content failed"));
    require(request(origin, "GET", prefix + "/download?id=a").status == 401, QStringLiteral("locked download allowed"));
    require(request(origin, "GET", prefix + "/download?id=a",
        {{"Range", "bytes=0-3"}}).status == 401, QStringLiteral("locked range allowed"));

    const QByteArray unlockBody = QJsonDocument(QJsonObject{{QStringLiteral("password"), QStringLiteral("pw")}})
        .toJson(QJsonDocument::Compact);
    const QByteArray wrongBody = QJsonDocument(QJsonObject{{QStringLiteral("password"), QStringLiteral("bad")}})
        .toJson(QJsonDocument::Compact);
    require(request(origin, "POST", prefix + "/unlock",
        {{"Content-Type", "application/json"}, {"X-Share-Request", "1"}}, wrongBody).status == 401,
        QStringLiteral("wrong password accepted"));
    HttpResult unlocked = request(origin, "POST", prefix + "/unlock",
        {{"Content-Type", "application/json"}, {"X-Share-Request", "1"}}, unlockBody);
    require(unlocked.status == 204, QStringLiteral("unlock failed"));
    const QByteArray setCookie = unlocked.headers.value("set-cookie");
    require(setCookie.startsWith("cj-share=") && setCookie.contains("HttpOnly")
        && setCookie.contains("SameSite=Lax"), QStringLiteral("cookie attributes missing"));
    const QByteArray cookie = setCookie.left(setCookie.indexOf(';'));

    HttpResult head = request(origin, "HEAD", prefix + "/download?id=a", {{"Cookie", cookie}}, {},
        primaryOrigin.host().toLatin1());
    const HttpResult downloadDebug = head.status == 200
        ? HttpResult{}
        : request(origin, "GET", prefix + "/download?id=a", {{"Cookie", cookie}}, {},
            primaryOrigin.host().toLatin1());
    require(head.status == 200 && head.headers.value("accept-ranges") == "bytes"
        && head.headers.value("etag").startsWith('"'),
        QStringLiteral("download HEAD failed: status=%1 etag=%2 accept=%3").arg(head.status)
            .arg(QString::fromLatin1(head.headers.value("etag")))
            .arg(QString::fromLatin1(head.headers.value("accept-ranges")))
            + QStringLiteral(" body=") + QString::fromUtf8(head.body) + QStringLiteral(" get=%1 body=%2 last=%3")
                .arg(downloadDebug.status).arg(QString::fromUtf8(downloadDebug.body)).arg(service.lastError()));
    require(head.headers.contains("x-share-relay-grant") && head.headers.contains("x-share-relays"),
        QStringLiteral("relay offer missing"));
    const QByteArray tag = head.headers.value("etag");
    const QByteArray expectedMaterial = bytesFor(QByteArray::fromHex("89504e470d0a1a0a"), 4096, 2);
    HttpResult range = request(origin, "GET", prefix + "/download?id=a",
        {{"Cookie", cookie}, {"Range", "bytes=0-3"}, {"If-Match", tag}});
    require(range.status == 206 && range.body == expectedMaterial.left(4)
        && range.headers.value("etag") == tag
        && range.headers.value("content-range") == "bytes 0-3/4096",
        QStringLiteral("range response failed: ") + QByteArray::number(range.status));
    const HttpResult remaining = request(origin, "GET", prefix + "/download?id=a",
        {{"Cookie", cookie}, {"Range", "bytes=4-"}, {"If-Match", tag}});
    require(remaining.status == 206 && remaining.headers.value("etag") == tag
        && remaining.headers.value("content-range") == "bytes 4-4095/4096"
        && range.body + remaining.body == expectedMaterial,
        QStringLiteral("resumed file ranges did not reconstruct the source"));
    require(request(origin, "GET", prefix + "/download?id=a",
        {{"Cookie", cookie}, {"Range", "bytes=4-"}, {"If-Match", "\"stale\""}}).status == 412,
        QStringLiteral("stale If-Match accepted"));
    require(request(origin, "GET", prefix + "/download?id=..%2F..%2Fsecret",
        {{"Cookie", cookie}}).status == 404, QStringLiteral("traversal not rejected"));
    require(request(origin, "POST", prefix + "/upload", {{"Content-Length", "1"}}, "x").status == 404,
        QStringLiteral("unknown upload route accepted"));

    HttpResult preview = request(origin, "GET", prefix + "/preview?id=a&folder=false", {{"Cookie", cookie}});
    require(preview.status == 200 && preview.headers.value("content-type") == "image/webp",
        QStringLiteral("preview failed"));

    const QByteArray relayHost = QByteArrayLiteral("relay-one.trycloudflare.com");
    const QByteArray relayOrigin = QByteArrayLiteral("https://share-test.trycloudflare.com");
    HttpResult preflight = request(origin, "OPTIONS", prefix + "/download?id=a",
        {{"Host", relayHost}, {"Origin", relayOrigin}, {"Access-Control-Request-Method", "GET"}},
        {}, relayHost);
    require(preflight.status == 204
        && preflight.headers.value("access-control-allow-origin") == relayOrigin,
        QStringLiteral("relay preflight failed"));
    const QByteArray grant = head.headers.value("x-share-relay-grant");
    HttpResult relayed = request(origin, "GET", prefix + "/download?id=a",
        {{"Host", relayHost}, {"Origin", relayOrigin}, {"Range", "bytes=0-3"}, {"If-Match", tag},
            {"X-Share-Relay-Grant", grant}},
        {}, relayHost);
    require(relayed.status == 206 && relayed.body == range.body,
        QStringLiteral("relay range failed: status=%1 body=%2 range=%3 grant=%4 relayOrigin=%5")
            .arg(relayed.status)
            .arg(QString::fromUtf8(relayed.body))
            .arg(QString::fromUtf8(range.body))
            .arg(grant.size())
            .arg(QString::fromLatin1(relayOrigin)));
    require(request(origin, "GET", prefix + "/download?id=a",
        {{"Host", relayHost}, {"Origin", relayOrigin}, {"Range", "bytes=0-3"}, {"If-Match", tag},
            {"X-Share-Relay-Grant", grant}, {"If-Range", tag}},
        {}, relayHost).status == 401, QStringLiteral("relay accepted If-Range"));

    const QByteArray batchBody = QJsonDocument(QJsonObject{
        {QStringLiteral("ids"), QJsonArray{QStringLiteral("a")}},
        {QStringLiteral("parallel"), false},
    }).toJson(QJsonDocument::Compact);
    HttpResult prepared = request(origin, "POST", prefix + "/archive",
        {{"Cookie", cookie}, {"Content-Type", "application/json"}, {"X-Share-Request", "1"}}, batchBody);
    require(prepared.status == 200, QStringLiteral("archive prepare failed"));
    const QString ticketUrl = QJsonDocument::fromJson(prepared.body).object().value(QStringLiteral("url")).toString();
    HttpResult archive = request(origin, "GET", prefix + "/" + ticketUrl.toLatin1(), {{"Cookie", cookie}});
    require(archive.status == 200 && archive.headers.value("content-type") == "application/zip",
        QStringLiteral("archive download failed: ticket=%1 status=%2 type=%3 body=%4")
            .arg(ticketUrl).arg(archive.status)
            .arg(QString::fromLatin1(archive.headers.value("content-type")))
            .arg(QString::fromUtf8(archive.body)));
    require(request(origin, "GET", prefix + "/" + ticketUrl.toLatin1(), {{"Cookie", cookie}}).status == 404,
        QStringLiteral("archive ticket was reusable"));

    const QByteArray parallelBody = QJsonDocument(QJsonObject{
        {QStringLiteral("ids"), QJsonArray{QStringLiteral("a")}},
        {QStringLiteral("parallel"), true},
    }).toJson(QJsonDocument::Compact);
    HttpResult parallel = request(origin, "POST", prefix + "/archive",
        {{"Cookie", cookie}, {"Content-Type", "application/json"}, {"X-Share-Request", "1"}}, parallelBody);
    require(parallel.status == 202, QStringLiteral("parallel archive prepare failed"));
    const QString parallelUrl = QJsonDocument::fromJson(parallel.body).object().value(QStringLiteral("url")).toString();
    const QByteArray parallelPath = prefix + "/" + parallelUrl.toLatin1();
    HttpResult archiveHead;
    for (int attempt = 0; attempt < 50; ++attempt) {
        archiveHead = request(origin, "HEAD", parallelPath, {{"Cookie", cookie}});
        if (archiveHead.status != 202) {
            break;
        }
        QEventLoop loop;
        QTimer::singleShot(50, &loop, &QEventLoop::quit);
        loop.exec();
    }
    const QByteArray archiveTag = archiveHead.headers.value("etag");
    require(archiveHead.status == 200 && archiveTag.startsWith('"')
        && archiveHead.headers.value("accept-ranges") == "bytes",
        QStringLiteral("parallel archive not ready"));

    const HttpResult completeArchive = request(origin, "GET", parallelPath,
        {{"Cookie", cookie}, {"If-Match", archiveTag}});
    require(completeArchive.status == 200 && completeArchive.headers.value("etag") == archiveTag
        && completeArchive.body.contains(expectedMaterial), QStringLiteral("complete parallel ZIP download failed"));
    const qsizetype archiveSize = completeArchive.body.size();
    const HttpResult archiveFirst = request(origin, "GET", parallelPath,
        {{"Cookie", cookie}, {"Range", "bytes=0-127"}, {"If-Match", archiveTag}});
    const HttpResult archiveRemaining = request(origin, "GET", parallelPath,
        {{"Cookie", cookie}, {"Range", "bytes=128-"}, {"If-Match", archiveTag}});
    require(archiveFirst.status == 206 && archiveFirst.headers.value("etag") == archiveTag
        && archiveFirst.headers.value("content-range") == "bytes 0-127/" + QByteArray::number(archiveSize)
        && archiveRemaining.status == 206 && archiveRemaining.headers.value("etag") == archiveTag
        && archiveRemaining.headers.value("content-range") == "bytes 128-" + QByteArray::number(archiveSize - 1)
            + "/" + QByteArray::number(archiveSize)
        && archiveFirst.body + archiveRemaining.body == completeArchive.body,
        QStringLiteral("resumed ZIP ranges did not reconstruct the archive"));
    const HttpResult staleArchive = request(origin, "GET", parallelPath,
        {{"Cookie", cookie}, {"Range", "bytes=128-"}, {"If-Match", "\"stale\""}});
    require(staleArchive.status == 412 && staleArchive.headers.value("etag") == archiveTag,
        QStringLiteral("stale ZIP If-Match accepted"));

    require(request(origin, "DELETE", parallelPath, {{"Cookie", cookie}}).status == 204,
        QStringLiteral("archive release failed"));
    require(request(origin, "GET", parallelPath, {{"Cookie", cookie}}).status == 404,
        QStringLiteral("released archive still available"));

    require(service.dispatch(QStringLiteral("req-cancel"), QStringLiteral("cancel"),
        QJsonObject{{QStringLiteral("token"), token}}).ok, QStringLiteral("cancel dispatch failed"));
    require(request(origin, "GET", prefix + "/").status == 404, QStringLiteral("cancelled page accessible"));
    require(service.dispatch(QStringLiteral("req-restore"), QStringLiteral("restore"),
        QJsonObject{{QStringLiteral("token"), token}}).ok, QStringLiteral("restore dispatch failed"));
    require(request(origin, "GET", prefix + "/catalog").status == 200, QStringLiteral("restored page inaccessible"));
    require(service.dispatch(QStringLiteral("req-delete"), QStringLiteral("delete"),
        QJsonObject{{QStringLiteral("token"), token}}).ok, QStringLiteral("delete dispatch failed"));
    require(request(origin, "GET", prefix + "/catalog").status == 404, QStringLiteral("deleted share accessible"));

    const QByteArray log = [&] {
        QByteArray result;
        for (const QFileInfo& info : QDir(options.logDirectory).entryInfoList({QStringLiteral("*.jsonl")})) {
            QFile file(info.absoluteFilePath());
            if (file.open(QIODevice::ReadOnly)) {
                result += file.readAll();
            }
        }
        return result;
    }();
    require(log.contains("\"visit\"") && log.contains("\"download\"") && log.contains("\"password_failed\""),
        QStringLiteral("share audit logs incomplete: dir=%1 files=%2 text=%3")
            .arg(options.logDirectory)
            .arg(QDir(options.logDirectory).entryList(QDir::Files).join(QLatin1Char(',')))
            .arg(QString::fromUtf8(log)));
    require(!log.contains("pw"), QStringLiteral("password leaked into audit log"));
    service.stop();
}

#if defined(Q_OS_WIN)
void testWindowsDpapi(const QString& root)
{
    Q_UNUSED(root);
    const ShareSecretProtector protector = ShareSecretProtector::defaultProtector();
    QString protectedValue;
    require(protector.protect(QStringLiteral("dpapi-test-secret"), &protectedValue).ok(),
        QStringLiteral("DPAPI protect failed"));
    require(protectedValue.startsWith(QStringLiteral("dpapi:v1:"))
        && !protectedValue.contains(QStringLiteral("dpapi-test-secret")),
        QStringLiteral("DPAPI value was not protected"));
    QString plain;
    require(protector.unprotect(protectedValue, &plain).ok()
        && plain == QStringLiteral("dpapi-test-secret"),
        QStringLiteral("DPAPI round trip failed"));

    const ShareSecretProtector other =
        ShareSecretProtector::windowsDpapi(QByteArrayLiteral("different-entropy"));
    plain.clear();
    require(!other.unprotect(protectedValue, &plain).ok(),
        QStringLiteral("DPAPI accepted different entropy"));
    require(!protector.unprotect(QStringLiteral("CfDJ8legacy-dataprotection-payload"), &plain).ok(),
        QStringLiteral("DPAPI accepted a legacy Data Protection payload"));

    ShareStore store(QDir(root).filePath(QStringLiteral("dpapi")), protector);
    MaterialShare first;
    require(store.create(ShareSelection{true, {}, {}}, 1, QStringLiteral("hours"), QString(),
        QStringLiteral("dpapi-test-secret"), false, &first).ok(),
        QStringLiteral("DPAPI store create failed"));
    QFile stored(store.filePath());
    require(stored.open(QIODevice::ReadOnly), QStringLiteral("DPAPI store read failed"));
    const QByteArray state = stored.readAll();
    stored.close();
    require(!state.contains("dpapi-test-secret") && state.contains("dpapi:v1:"),
        QStringLiteral("DPAPI store exposed the password"));
    MaterialShare reused;
    require(store.create(ShareSelection{true, {}, {}}, 1, QStringLiteral("hours"), QString(),
        QString(), true, &reused).ok() && reused.verifyPassword(QStringLiteral("dpapi-test-secret")),
        QStringLiteral("DPAPI password reuse failed"));
}
#endif

#if defined(CJ_SHARING_TEST_COMPAT)
void testLegacyPassword(const QString& root)
{
    const QString executable = QStringLiteral(CJ_SHARING_TEST_COMPAT);
    const QString directory = QDir(root).filePath(QStringLiteral("compat"));
    const QString keys = QDir(directory).filePath(QStringLiteral("keys"));
    const auto compatible = ShareSecretProtector::compatibleWithLegacy(executable, keys);
    const QString secret = QStringLiteral("隔离分享密码");
    QString protectedValue;
    require(compatible.protect(secret, &protectedValue).ok()
        && protectedValue.startsWith(QStringLiteral("CfDJ8")), QStringLiteral("legacy-format protection failed"));
    QString recovered;
    require(compatible.unprotect(protectedValue, &recovered).ok() && recovered == secret,
        QStringLiteral("legacy password could not be recovered"));
    const QString absentKeys = QDir(root).filePath(QStringLiteral("absent-keys"));
    const auto wrongRing = ShareSecretProtector::compatibleWithLegacy(executable, absentKeys);
    require(!wrongRing.unprotect(protectedValue, &recovered).ok() && !QFileInfo::exists(absentKeys),
        QStringLiteral("reading missing legacy keys created data"));

    ShareServiceOptions options;
    options.dataDirectory = directory;
    options.passwordHelperPath = executable;
    options.startHttp = false;
    ShareService service(options);
    MaterialShare first, reused;
    require(service.store().create(ShareSelection{true, {}, {}}, 1, QStringLiteral("hours"),
        {}, secret, false, &first).ok(), QStringLiteral("writing the original share password format failed"));
    require(service.store().create(ShareSelection{true, {}, {}}, 1, QStringLiteral("hours"),
        {}, {}, true, &reused).ok() && reused.verifyPassword(secret),
        QStringLiteral("share service failed to reuse the stored password"));
}
#endif

void testPersistenceAndExpiry(const QString& root)
{
    QDateTime now = QDateTime::fromString(QStringLiteral("2026-12-30T00:00:00Z"), Qt::ISODate);
    const QString directory = QDir(root).filePath(QStringLiteral("shares"));
    ShareStore store(directory, ShareSecretProtector::identity(), [&now] { return now; });
    MaterialShare created;
    require(store.create(ShareSelection{true, {}, {}}, 1, QStringLiteral("hours"), QString(),
        QString(), false, &created).ok(), QStringLiteral("expiring share create failed"));
    now = now.addSecs(3601);
    QVector<MaterialShare> shares;
    ShareDefaults defaults;
    require(store.list(&shares, &defaults).ok() && shares.isEmpty(), QStringLiteral("expired share retained"));
    require(QFile::exists(QDir(directory).filePath(QStringLiteral("shares.json"))),
        QStringLiteral("persistent store file missing"));
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    try {
        QString staticDirectory;
        for (int index = 1; index < argc; ++index) {
            const QString argument = QString::fromLocal8Bit(argv[index]);
            if (argument.startsWith(QStringLiteral("--static-dir="))) {
                staticDirectory = argument.mid(13);
            }
        }
        run(QStringLiteral("selection and store"), testSelectionAndStore);
        run(QStringLiteral("zip writer"), testZipWriter);
        run(QStringLiteral("tunnel process adapter"), testTunnel);
        run(QStringLiteral("relay authorization"), testRelay);
#if defined(Q_OS_WIN)
        run(QStringLiteral("windows dpapi protector"), testWindowsDpapi);
#endif
#if defined(CJ_SHARING_TEST_COMPAT)
        run(QStringLiteral("legacy share password"), testLegacyPassword);
#endif
        run(QStringLiteral("http and service"), [&](const QString& root) { testHttpAndService(root, staticDirectory); });
        run(QStringLiteral("persistence and expiry"), testPersistenceAndExpiry);
        std::cout << "all sharing tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "sharing test failure: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
