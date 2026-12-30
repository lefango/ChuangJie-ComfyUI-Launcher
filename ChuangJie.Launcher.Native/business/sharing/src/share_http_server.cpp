#include "cj/business/sharing/share_http_server.hpp"

#include "cj/business/sharing/zip_writer.hpp"

#include <QDateTime>
#include <QCryptographicHash>
#include <QDir>
#include <QHostAddress>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <array>
#include <limits>

#if defined(Q_OS_WIN)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>
#endif

namespace cj::sharing {
namespace {

constexpr qint64 kMaxRequestBody = 1024LL * 1024;
constexpr qint64 kMaxUnlockBody = 4096;
constexpr qint64 kMaxArchiveRange = 8LL * 1024 * 1024;
constexpr int kArchiveSlotLimit = 4;
constexpr int kMaxConnections = 128;
constexpr int kMaxHeaderBytes = 64 * 1024;

QString httpReason(int status)
{
    switch (status) {
    case 200: return QStringLiteral("OK");
    case 202: return QStringLiteral("Accepted");
    case 204: return QStringLiteral("No Content");
    case 206: return QStringLiteral("Partial Content");
    case 304: return QStringLiteral("Not Modified");
    case 400: return QStringLiteral("Bad Request");
    case 401: return QStringLiteral("Unauthorized");
    case 403: return QStringLiteral("Forbidden");
    case 404: return QStringLiteral("Not Found");
    case 405: return QStringLiteral("Method Not Allowed");
    case 409: return QStringLiteral("Conflict");
    case 412: return QStringLiteral("Precondition Failed");
    case 413: return QStringLiteral("Payload Too Large");
    case 415: return QStringLiteral("Unsupported Media Type");
    case 416: return QStringLiteral("Range Not Satisfiable");
    case 500: return QStringLiteral("Internal Server Error");
    case 503: return QStringLiteral("Service Unavailable");
    default: return QStringLiteral("Error");
    }
}

QByteArray randomBytes(int count)
{
    QByteArray bytes(count, Qt::Uninitialized);
    for (int index = 0; index < count; ++index) {
        bytes[index] = static_cast<char>(QRandomGenerator::system()->bounded(256));
    }
    return bytes;
}

QString randomHex(int bytes)
{
    return QString::fromLatin1(randomBytes(bytes).toHex());
}

bool constantTimeEquals(const QByteArray& left, const QByteArray& right)
{
    if (left.size() != right.size()) {
        return false;
    }
    unsigned char difference = 0;
    for (int index = 0; index < left.size(); ++index) {
        difference |= static_cast<unsigned char>(left.at(index) ^ right.at(index));
    }
    return difference == 0;
}

QByteArray urlDecode(const QByteArray& input)
{
    return QByteArray::fromPercentEncoding(input);
}

QString hostNameFromHeader(const QByteArray& raw)
{
    QString host = QString::fromLatin1(raw).trimmed();
    if (host.startsWith(QLatin1Char('['))) {
        const int close = host.indexOf(QLatin1Char(']'));
        return close > 0 ? host.mid(1, close - 1).toLower() : host.toLower();
    }
    const int colon = host.indexOf(QLatin1Char(':'));
    if (colon >= 0 && host.indexOf(QLatin1Char(':'), colon + 1) < 0) {
        host = host.left(colon);
    }
    return host.toLower();
}

QHash<QByteArray, QByteArray> parseCookies(const QByteArray& header)
{
    QHash<QByteArray, QByteArray> result;
    for (const QByteArray& item : header.split(';')) {
        const int separator = item.indexOf('=');
        if (separator <= 0) {
            continue;
        }
        result.insert(item.left(separator).trimmed(), item.mid(separator + 1).trimmed());
    }
    return result;
}

QString percentEncodeHeaderValue(const QString& value)
{
    QByteArray encoded;
    for (const char byte : value.toUtf8()) {
        const unsigned char c = static_cast<unsigned char>(byte);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
            || c == '.' || c == '-' || c == '_') {
            encoded.append(static_cast<char>(c));
        } else {
            encoded.append('%');
            encoded.append(QByteArray::number(c, 16).rightJustified(2, '0').toUpper());
        }
    }
    return QString::fromLatin1(encoded);
}

QString etagValue(const QByteArray& digest)
{
    return QStringLiteral("\"") + QString::fromLatin1(digest.toHex()) + QStringLiteral("\"");
}

bool etagMatches(const QByteArray& header, const QByteArray& tag)
{
    const QByteArray trimmed = header.trimmed();
    if (trimmed == QByteArrayLiteral("*")) {
        return true;
    }
    for (const QByteArray& part : trimmed.split(',')) {
        if (part.trimmed() == tag) {
            return true;
        }
    }
    return false;
}

bool parseRange(const QByteArray& header, qint64 size, qint64* start, qint64* end)
{
    const QByteArray value = header.trimmed();
    if (!value.startsWith("bytes=")) {
        return false;
    }
    const QByteArray spec = value.mid(6);
    if (spec.contains(',') || size <= 0) {
        return false;
    }
    const int dash = spec.indexOf('-');
    if (dash < 0) {
        return false;
    }
    const QByteArray left = spec.left(dash).trimmed();
    const QByteArray right = spec.mid(dash + 1).trimmed();
    if (left.isEmpty()) {
        bool ok = false;
        const qint64 suffix = right.toLongLong(&ok);
        if (!ok || suffix <= 0) {
            return false;
        }
        *start = std::max<qint64>(0, size - suffix);
        *end = size - 1;
        return true;
    }
    bool leftOk = false;
    const qint64 parsedStart = left.toLongLong(&leftOk);
    if (!leftOk || parsedStart < 0 || parsedStart >= size) {
        return false;
    }
    qint64 parsedEnd = size - 1;
    if (!right.isEmpty()) {
        bool rightOk = false;
        parsedEnd = right.toLongLong(&rightOk);
        if (!rightOk || parsedEnd < parsedStart) {
            return false;
        }
        parsedEnd = std::min(parsedEnd, size - 1);
    }
    *start = parsedStart;
    *end = parsedEnd;
    return true;
}

bool isPathSafe(const QString& path)
{
    if (path.isEmpty() || path.startsWith(QLatin1Char('/')) || path.contains(QLatin1Char('\\'))
        || path.contains(QLatin1Char(':')) || path.contains(QChar(0))) {
        return false;
    }
    for (const QString& part : path.split(QLatin1Char('/'))) {
        if (part.isEmpty() || part == QStringLiteral(".") || part == QStringLiteral("..")) {
            return false;
        }
    }
    return true;
}

bool isWithin(const QString& root, const QString& candidate)
{
    const QString cleanRoot = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    const QString cleanCandidate = QDir::cleanPath(QFileInfo(candidate).absoluteFilePath());
#if defined(Q_OS_WIN)
    return cleanCandidate.compare(cleanRoot, Qt::CaseInsensitive) == 0
        || cleanCandidate.startsWith(cleanRoot + QLatin1Char('/'), Qt::CaseInsensitive);
#else
    return cleanCandidate == cleanRoot || cleanCandidate.startsWith(cleanRoot + QLatin1Char('/'));
#endif
}

bool isReparsePoint(const QString& path)
{
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) {
        return false;
    }
    if (info.isSymLink()) {
        return true;
    }
#if defined(Q_OS_WIN)
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));

    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return false;
#endif
}

bool checkAncestors(const QString& path)
{
    QString current = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    while (!current.isEmpty()) {
        if (isReparsePoint(current)) {
            return false;
        }
        const QString parent = QFileInfo(current).absolutePath();
        if (parent == current || parent.isEmpty()) {
            break;
        }
        current = parent;
    }
    return true;
}

QJsonObject selectionFromSnapshot(const ShareSelectionSnapshot& snapshot)
{
    QJsonArray categories;
    for (const ShareCategory& category : snapshot.categories) {
        categories.append(QJsonObject{
            {QStringLiteral("id"), category.id},
            {QStringLiteral("name"), category.name},
            {QStringLiteral("parent"), category.parent},
            {QStringLiteral("cover"), category.cover.has_value() ? QJsonValue(*category.cover) : QJsonValue(QJsonValue::Null)},
        });
    }
    QJsonArray materials;
    for (const ShareMaterial& material : snapshot.materials) {
        materials.append(QJsonObject{
            {QStringLiteral("id"), material.id},
            {QStringLiteral("name"), material.name},
            {QStringLiteral("categoryId"), material.categoryId},
            {QStringLiteral("note"), material.note},
            {QStringLiteral("cover"), material.cover.has_value() ? QJsonValue(*material.cover) : QJsonValue(QJsonValue::Null)},
            {QStringLiteral("updatedAt"), material.updatedAt},
        });
    }
    return QJsonObject{
        {QStringLiteral("revision"), static_cast<double>(snapshot.revision)},
        {QStringLiteral("categories"), categories},
        {QStringLiteral("materials"), materials},
    };
}

} // namespace

struct ShareHttpServer::Request {
    QByteArray method;
    QByteArray target;
    QString path;
    QByteArray query;
    QHash<QByteArray, QByteArray> headers;
    QByteArray body;
    bool keepAlive = true;
    QString remoteAddress;

    QByteArray header(const QByteArray& name) const { return headers.value(name.toLower()); }
};

struct ShareHttpServer::Response {
    int status = 200;
    QByteArray contentType = QByteArrayLiteral("text/plain; charset=utf-8");
    QHash<QByteArray, QByteArray> headers;
    QByteArray body;
    QString filePath;
    qint64 fileOffset = 0;
    qint64 fileLength = -1;
    bool fileBody = false;
    bool bodySuppressed = false;
};

struct ShareHttpServer::Connection {
    quint64 id = 0;
    std::unique_ptr<QTcpSocket> socket;
    QByteArray buffer;
    bool headerParsed = false;
    qint64 contentLength = 0;
    Request request;
    bool keepAlive = true;
    bool relayCors = false;
};

struct ShareHttpServer::Ticket {
    QString token;
    QSet<QString> ids;
    bool allMaterials = false;
    QDateTime expiresAt;
};

struct ShareHttpServer::ArchiveJob {
    QString token;
    QSet<QString> ids;
    bool allMaterials = false;
    QDateTime lastAccess;
    QString path;
    QByteArray etag;
    qint64 size = 0;
    int entryCount = 0;
    bool ready = false;
    bool failed = false;
};

ShareHttpServer::ShareHttpServer(ShareStore& store, ShareHttpServerOptions options, QObject* parent)
    : QObject(parent)
    , store_(store)
    , options_(std::move(options))
    , relay_(std::function<ShareRoutes()>([this] {
          return options_.routes ? options_.routes() : ShareRoutes{options_.primaryOrigin, options_.relays};
      }))
    , cookieKey_(randomBytes(32))
{
    if (!options_.clock) {
        options_.clock = [] { return QDateTime::currentDateTimeUtc(); };
    }
    if (!options_.preview) {
        options_.preview = defaultPreviewConverter;
    }
    if (!options_.staticDirectory.isEmpty()) {
        options_.staticDirectory = QDir::cleanPath(QFileInfo(options_.staticDirectory).absoluteFilePath());
    }
    connect(&server_, &QTcpServer::newConnection, this, &ShareHttpServer::acceptConnection);
    connect(&archiveTimer_, &QTimer::timeout, this, &ShareHttpServer::expireArchives);
    archiveTimer_.setInterval(60'000);
}

ShareHttpServer::~ShareHttpServer()
{
    stop();
}

ShareError ShareHttpServer::start(quint16 port)
{
    if (server_.isListening()) {
        return {};
    }
    if (!server_.listen(QHostAddress::LocalHost, port)) {
        return ShareError::failure(QStringLiteral("listen_failed"), server_.errorString());
    }
    archiveTimer_.start();
    return {};
}

void ShareHttpServer::stop()
{
    archiveTimer_.stop();
    server_.close();
    connections_.clear();
    tickets_.clear();
    for (const std::shared_ptr<ArchiveJob>& job : archives_) {
        if (job && !job->path.isEmpty()) {
            QFile::remove(job->path);
        }
    }
    archives_.clear();
    activeArchiveSlots_ = 0;
}

bool ShareHttpServer::running() const
{
    return server_.isListening();
}

QUrl ShareHttpServer::origin() const
{
    return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort()));
}

void ShareHttpServer::acceptConnection()
{
    while (QTcpSocket* socket = server_.nextPendingConnection()) {
        if (connections_.size() >= kMaxConnections) {
            socket->disconnectFromHost();
            socket->deleteLater();
            continue;
        }
        auto connection = std::make_unique<Connection>();
        connection->id = ++nextConnectionId_;
        connection->socket.reset(socket);
        connection->request.remoteAddress = socket->peerAddress().toString();
        Connection* raw = connection.get();
        const quint64 id = connection->id;
        connections_.insert(raw, std::move(connection));
        connect(socket, &QTcpSocket::readyRead, this, [this, raw] {
            if (connections_.contains(raw)) {
                processBuffer(raw);
            }
        });
        connect(socket, &QTcpSocket::disconnected, this, [this, raw, id] {
            QTimer::singleShot(0, this, [this, raw, id] { releaseConnection(raw, id); });
        });
        if (socket->bytesAvailable() > 0) {
            processBuffer(raw);
        }
    }
}

void ShareHttpServer::processBuffer(Connection* connection)
{
    const auto held = connections_.find(connection);
    if (held == connections_.end()) {
        return;
    }
    const std::shared_ptr<Connection> lifetime = *held;
    QTcpSocket* socket = connection->socket.get();
    if (socket == nullptr) {
        return;
    }
    connection->buffer.append(socket->readAll());
    if (!connection->headerParsed) {
        const int headerEnd = connection->buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0) {
            if (connection->buffer.size() > kMaxHeaderBytes) {
                socket->disconnectFromHost();
            }
            return;
        }
        const QByteArray header = connection->buffer.left(headerEnd);
        connection->buffer.remove(0, headerEnd + 4);
        const QList<QByteArray> lines = header.split('\n');
        if (lines.isEmpty()) {
            socket->disconnectFromHost();
            return;
        }
        const QList<QByteArray> requestLine = lines.first().trimmed().split(' ');
        if (requestLine.size() != 3 || !requestLine.at(2).startsWith("HTTP/1.")) {
            socket->disconnectFromHost();
            return;
        }
        Request request;
        request.method = requestLine.at(0).toUpper();
        request.target = requestLine.at(1);
        const int query = request.target.indexOf('?');
        const QByteArray pathBytes = query >= 0 ? request.target.left(query) : request.target;
        request.query = query >= 0 ? request.target.mid(query + 1) : QByteArray();
        request.path = QString::fromUtf8(urlDecode(pathBytes));
        request.remoteAddress = socket->peerAddress().toString();
        for (int index = 1; index < lines.size(); ++index) {
            const QByteArray line = lines.at(index).trimmed();
            const int separator = line.indexOf(':');
            if (separator <= 0) {
                continue;
            }
            const QByteArray name = line.left(separator).trimmed().toLower();
            const QByteArray value = line.mid(separator + 1).trimmed();
            if (name == QByteArrayLiteral("host")) {
                request.headers.insert(name, value);
            } else {
                request.headers.insert(name, value);
            }
        }
        bool ok = false;
        connection->contentLength = request.header("content-length").toLongLong(&ok);
        if (!ok && !request.header("content-length").isEmpty()) {
            socket->disconnectFromHost();
            return;
        }
        if (connection->contentLength < 0 || connection->contentLength > kMaxRequestBody) {
            socket->disconnectFromHost();
            return;
        }
        const QByteArray connectionHeader = request.header("connection").toLower();
        request.keepAlive = requestLine.at(2) == "HTTP/1.1" ? connectionHeader != "close"
                                                             : connectionHeader == "keep-alive";
        connection->request = std::move(request);
        connection->headerParsed = true;
    }
    if (connection->buffer.size() < connection->contentLength) {
        return;
    }
    Request request = std::move(connection->request);
    connection->keepAlive = request.keepAlive;
    connection->relayCors = false;
    request.body = connection->buffer.left(static_cast<qsizetype>(connection->contentLength));
    connection->buffer.remove(0, static_cast<qsizetype>(connection->contentLength));
    connection->headerParsed = false;
    connection->contentLength = 0;
    handleRequest(connection, std::move(request));
    if (connections_.contains(connection) && lifetime->socket != nullptr
        && lifetime->socket->state() == QAbstractSocket::ConnectedState && lifetime->buffer.size() > 0) {
        processBuffer(connection);
    }
}

void ShareHttpServer::handleRequest(Connection* connection, Request request)
{
    try {
        const QString hostName = hostNameFromHeader(request.header("host"));
        ShareRelayRequest relayRequest{
            request.method,
            hostName,
            request.path.toUtf8(),
            request.query,
            request.header("origin"),
            request.header("if-range"),
            request.header("range"),
            request.header("if-match"),
            request.header("x-share-relay-grant"),
            request.header("access-control-request-method"),
        };
        const RelayDecision relayDecision = relay_.authorize(relayRequest);
        if (relayDecision == RelayDecision::AuthorizedRelay || relayDecision == RelayDecision::Unauthorized) {
            connection->relayCors = true;
        }
        if (relayDecision == RelayDecision::Forbidden) {
            Response response;
            response.status = 403;
            writeResponse(connection, std::move(response), request.method == "HEAD");
            return;
        }
        if (relayDecision == RelayDecision::Preflight) {
            handleRelayPreflight(connection, request);
            return;
        }
        if (relayDecision == RelayDecision::Unauthorized) {
            Response response;
            response.status = 401;
            writeResponse(connection, std::move(response), request.method == "HEAD");
            return;
        }

        const QStringList segments = request.path.split(QLatin1Char('/'));
        if (segments.size() < 4 || segments.at(0) != QString() || segments.at(1) != QStringLiteral("s")
            || segments.at(2).isEmpty() || !ShareStore::isValidToken(segments.at(2))) {
            Response response;
            response.status = 404;
            writeResponse(connection, std::move(response), request.method == "HEAD");
            return;
        }
        MaterialShare share;
        if (!findShare(segments.at(2), &share)) {
            Response response;
            response.status = 404;
            writeResponse(connection, std::move(response), request.method == "HEAD");
            return;
        }

        if (segments.size() == 4 && segments.at(3).isEmpty()) {
            if (request.method != "GET" && request.method != "HEAD") {
                Response response;
                response.status = 405;
                response.headers.insert("allow", "GET, HEAD");
                writeResponse(connection, std::move(response), request.method == "HEAD");
                return;
            }
            if (relayDecision != RelayDecision::PassThrough) {
                Response response;
                response.status = 401;
                writeResponse(connection, std::move(response), request.method == "HEAD");
                return;
            }
            logAction(QStringLiteral("visit"), share, request);
            Response response;
            response.contentType = "text/html; charset=utf-8";
            response.filePath = QDir(options_.staticDirectory).filePath(QStringLiteral("index.html"));
            response.fileBody = true;
            writeResponse(connection, std::move(response), request.method == "HEAD");
            return;
        }
        if (segments.size() == 5 && segments.at(3) == QStringLiteral("archive-file")) {
            if (request.method == "DELETE") {
                handleReleaseArchive(connection, request, share);
            } else {
                handleArchiveFile(connection, request, share, request.method == "HEAD");
            }
            return;
        }
        if (segments.size() == 5 && segments.at(3) == QStringLiteral("archive")) {
            handleBatchArchive(connection, request, share);
            return;
        }
        if (segments.size() != 4) {
            Response response;
            response.status = 404;
            writeResponse(connection, std::move(response), request.method == "HEAD");
            return;
        }
        const QString resource = segments.at(3);
        if (resource == QStringLiteral("catalog")) {
            handleCatalog(connection, request, share);
        } else if (resource == QStringLiteral("preview")) {
            handlePreview(connection, request, share);
        } else if (resource == QStringLiteral("unlock")) {
            handleUnlock(connection, request, share);
        } else if (resource == QStringLiteral("download")) {
            handleDownload(connection, request, share);
        } else if (resource == QStringLiteral("archive")) {
            handlePrepareArchive(connection, request, share);
        } else if (resource == QStringLiteral("share.css") || resource == QStringLiteral("share.js")) {
            handleStatic(connection, request, share, resource);
        } else {
            Response response;
            response.status = 404;
            writeResponse(connection, std::move(response), request.method == "HEAD");
        }
    } catch (const std::exception& error) {
        if (options_.reportError) {
            options_.reportError(QStringLiteral("分享请求处理失败：%1").arg(QString::fromUtf8(error.what())));
        }
        Response response;
        response.status = 500;
        writeResponse(connection, std::move(response), request.method == "HEAD");
    }
}

bool ShareHttpServer::findShare(const QString& token, MaterialShare* share, bool includeCancelled)
{
    std::optional<MaterialShare> found;
    if (ShareError error = store_.find(token, &found, includeCancelled); !error.ok() || !found.has_value()) {
        return false;
    }
    if (!includeCancelled && (found->cancelled || found->expiresAt <= options_.clock().toUTC())) {
        return false;
    }
    *share = *found;
    return true;
}

QByteArray ShareHttpServer::cookieValue(const QString& token) const
{
    return QMessageAuthenticationCode::hash(token.toUtf8(), cookieKey_, QCryptographicHash::Sha256).toHex();
}

bool ShareHttpServer::acceptJson(const Request& request) const
{
    const QByteArray contentType = request.header("content-type").toLower();
    const bool json = contentType.startsWith("application/json")
        || (contentType.startsWith("application/") && contentType.contains("+json"));
    return json && request.header("x-share-request") == QByteArrayLiteral("1");
}

bool ShareHttpServer::authorized(const Request& request, const MaterialShare& share) const
{
    if (!share.hasPassword()) {
        return true;
    }
    const QByteArray cookie = parseCookies(request.header("cookie")).value(QByteArrayLiteral("cj-share"));
    if (cookie.size() == 64 && constantTimeEquals(cookie.toLower(), cookieValue(share.token))) {
        return true;
    }
    const ShareRelayRequest relayRequest{
        request.method,
        hostNameFromHeader(request.header("host")),
        request.path.toUtf8(),
        request.query,
        request.header("origin"),
        request.header("if-range"),
        request.header("range"),
        request.header("if-match"),
        request.header("x-share-relay-grant"),
        request.header("access-control-request-method"),
    };
    return relay_.authorize(relayRequest) == RelayDecision::AuthorizedRelay;
}

ShareError ShareHttpServer::snapshot(const MaterialShare& share, ShareSelectionSnapshot* result)
{
    if (options_.library == nullptr || !options_.library->load) {
        return ShareError::failure(QStringLiteral("library_unavailable"), QStringLiteral("素材库适配器不可用。"));
    }
    ShareLibrary library;
    if (ShareError error = options_.library->load(&library); !error.ok()) {
        return error;
    }
    return share.selection.apply(library, result);
}

ShareError ShareHttpServer::openMaterial(const QString& token, const QString& materialId,
    const QString& relative, QString* fullPath)
{
    MaterialShare current;
    if (!findShare(token, &current)) {
        return ShareError::failure(QStringLiteral("not_found"), QStringLiteral("分享不可用。"));
    }
    ShareSelectionSnapshot allowed;
    if (ShareError error = snapshot(current, &allowed); !error.ok()) {
        return error;
    }
    QString allowedPath;
    for (const ShareMaterial& material : allowed.materials) {
        if (material.id == materialId && material.cover.has_value()) {
            allowedPath = *material.cover;
            break;
        }
    }
    if (allowedPath.isEmpty() || allowedPath != relative || options_.library == nullptr
        || !options_.library->resolvePath) {
        return ShareError::failure(QStringLiteral("not_found"), QStringLiteral("素材不可用。"));
    }
    const QString root = options_.libraryRoot;
    if (root.isEmpty() || !isPathSafe(relative)) {
        return ShareError::failure(QStringLiteral("not_found"), QStringLiteral("素材路径无效。"));
    }
    const QString full = QDir::cleanPath(options_.library->resolvePath(relative));
    if (full.isEmpty()) {
        return ShareError::failure(QStringLiteral("not_found"), QStringLiteral("素材路径无效。"));
    }
    if (!isWithin(root, full)) {
        return ShareError::failure(QStringLiteral("not_found"), QStringLiteral("素材路径超出素材库。"));
    }
    if (!checkAncestors(full)) {
        return ShareError::failure(QStringLiteral("not_found"), QStringLiteral("素材路径包含链接或重解析点。"));
    }
    const QFileInfo info(full);
    if (!info.exists() || !info.isFile() || isReparsePoint(full)) {
        return ShareError::failure(QStringLiteral("not_found"), QStringLiteral("素材文件不存在。"));
    }
    *fullPath = full;
    return {};
}

void ShareHttpServer::handleCatalog(Connection* connection, const Request& request, const MaterialShare& share)
{
    if (request.method != "GET" && request.method != "HEAD") {
        Response response;
        response.status = 405;
        response.headers.insert("allow", "GET, HEAD");
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    if (relay_.authorize(ShareRelayRequest{request.method, hostNameFromHeader(request.header("host")),
            request.path.toUtf8(), request.query, request.header("origin"), request.header("if-range"),
            request.header("range"), request.header("if-match"), request.header("x-share-relay-grant"),
            request.header("access-control-request-method")}) != RelayDecision::PassThrough) {
        Response response;
        response.status = 401;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    ShareSelectionSnapshot selected;
    if (ShareError error = snapshot(share, &selected); !error.ok()) {
        Response response;
        response.status = 500;
        response.body = error.message.toUtf8();
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    QJsonObject json = selectionFromSnapshot(selected);
    json.insert(QStringLiteral("note"), share.note);
    json.insert(QStringLiteral("expiresAt"), isoTime(share.expiresAt));
    json.insert(QStringLiteral("unlocked"), authorized(request, share));
    QJsonArray categories;
    for (const ShareCategory& category : selected.categories) {
        categories.append(QJsonObject{
            {QStringLiteral("id"), category.id},
            {QStringLiteral("name"), category.name},
            {QStringLiteral("parent"), category.parent},
            {QStringLiteral("cover"), category.cover.has_value()},
        });
    }
    QJsonArray materials;
    for (const ShareMaterial& material : selected.materials) {
        materials.append(QJsonObject{
            {QStringLiteral("id"), material.id},
            {QStringLiteral("name"), material.name},
            {QStringLiteral("categoryId"), material.categoryId},
            {QStringLiteral("note"), material.note},
            {QStringLiteral("cover"), material.cover.has_value()},
            {QStringLiteral("updatedAt"), material.updatedAt},
            {QStringLiteral("extension"), material.cover.has_value() ? QFileInfo(*material.cover).suffix()
                                                                        .prepend(QLatin1Char('.')) : QString()},
        });
    }
    json.insert(QStringLiteral("categories"), categories);
    json.insert(QStringLiteral("materials"), materials);
    Response response;
    response.contentType = "application/json; charset=utf-8";
    response.body = QJsonDocument(json).toJson(QJsonDocument::Compact);
    writeResponse(connection, std::move(response), request.method == "HEAD");
}

void ShareHttpServer::handlePreview(Connection* connection, const Request& request, const MaterialShare& share)
{
    if (request.method != "GET" && request.method != "HEAD") {
        Response response;
        response.status = 405;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    const QList<QByteArray> query = request.query.split('&');
    QHash<QByteArray, QByteArray> values;
    for (const QByteArray& item : query) {
        const int separator = item.indexOf('=');
        values.insert(separator >= 0 ? item.left(separator) : item,
            separator >= 0 ? urlDecode(item.mid(separator + 1)) : QByteArray());
    }
    const QString id = QString::fromUtf8(values.value("id"));
    const bool folder = values.value("folder").compare("true", Qt::CaseInsensitive) == 0;
    if (id.isEmpty()) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    ShareSelectionSnapshot selected;
    if (ShareError error = snapshot(share, &selected); !error.ok()) {
        Response response;
        response.status = 500;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    QString relative;
    if (folder) {
        for (const ShareCategory& category : selected.categories) {
            if (category.id == id && category.cover.has_value()) {
                relative = *category.cover;
                break;
            }
        }
    } else {
        for (const ShareMaterial& material : selected.materials) {
            if (material.id == id && material.cover.has_value()) {
                relative = *material.cover;
                break;
            }
        }
    }
    if (relative.isEmpty() || options_.library == nullptr || !options_.library->resolvePath || !isPathSafe(relative)) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    const QString full = QDir::cleanPath(options_.library->resolvePath(relative));
    if (!isWithin(options_.libraryRoot, full) || !checkAncestors(full) || !QFileInfo(full).isFile()) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    const PreviewResult converted = options_.preview(full, QFileInfo(full).suffix());
    if (!converted.ok()) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    Response response;
    response.contentType = converted.mimeType.toLatin1();
    response.body = converted.bytes;
    writeResponse(connection, std::move(response), request.method == "HEAD");
}

void ShareHttpServer::handleUnlock(Connection* connection, const Request& request, const MaterialShare& share)
{
    if (request.method != "POST") {
        Response response;
        response.status = 405;
        response.headers.insert("allow", "POST");
        writeResponse(connection, std::move(response), false);
        return;
    }
    if (!acceptJson(request)) {
        Response response;
        response.status = 415;
        writeResponse(connection, std::move(response), false);
        return;
    }
    if (request.body.size() > kMaxUnlockBody) {
        Response response;
        response.status = 413;
        writeResponse(connection, std::move(response), false);
        return;
    }
    if (authorized(request, share)) {
        Response response;
        response.status = 204;
        writeResponse(connection, std::move(response), false);
        return;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()
        || !document.object().value(QStringLiteral("password")).isString()) {
        Response response;
        response.status = 400;
        writeResponse(connection, std::move(response), false);
        return;
    }
    const QString password = document.object().value(QStringLiteral("password")).toString();
    if (!share.verifyPassword(password)) {
        logAction(QStringLiteral("password_failed"), share, request);
        Response response;
        response.status = 401;
        writeResponse(connection, std::move(response), false);
        return;
    }
    Response response;
    response.status = 204;
    const QByteArray cookie = QStringLiteral("cj-share=%1; Secure; HttpOnly; SameSite=Lax; Expires=%2; Path=/s/%3/")
                                  .arg(QString::fromLatin1(cookieValue(share.token)),
                                      share.expiresAt.toUTC().toString(Qt::RFC2822Date),
                                      share.token)
                                  .toLatin1();
    response.headers.insert("set-cookie", cookie);
    writeResponse(connection, std::move(response), false);
}

void ShareHttpServer::handleStatic(Connection* connection, const Request& request, const MaterialShare& share,
    const QString& name)
{
    Q_UNUSED(share);
    if (request.method != "GET" && request.method != "HEAD") {
        Response response;
        response.status = 405;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    if (options_.staticDirectory.isEmpty() || !isPathSafe(name)) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    Response response;
    response.contentType = name.endsWith(".css") ? QByteArrayLiteral("text/css; charset=utf-8")
                                                  : QByteArrayLiteral("text/javascript; charset=utf-8");
    response.filePath = QDir(options_.staticDirectory).filePath(name);
    response.fileBody = true;
    writeResponse(connection, std::move(response), request.method == "HEAD");
}

QByteArray ShareHttpServer::etagFor(const QString& token, const ShareMaterial& material,
    const QString& fullPath, const QFileInfo& info) const
{
    const QByteArray identity = token.toUtf8() + '\n' + material.id.toUtf8() + '\n' + material.cover->toUtf8()
        + '\n' + material.updatedAt.toUtf8() + '\n' + QByteArray::number(info.size()) + '\n'
        + QByteArray::number(info.lastModified().toUTC().toMSecsSinceEpoch()) + '\n'
        + QByteArray::number(info.birthTime().toUTC().toMSecsSinceEpoch());
    return etagValue(QCryptographicHash::hash(identity, QCryptographicHash::Sha256)).toLatin1();
}

void ShareHttpServer::handleDownload(Connection* connection, const Request& request, const MaterialShare& share)
{
    if (request.method != "GET" && request.method != "HEAD") {
        Response response;
        response.status = 405;
        response.headers.insert("allow", "GET, HEAD");
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    if (!authorized(request, share)) {
        Response response;
        response.status = 401;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    const int separator = request.query.indexOf('=');
    const QByteArray key = separator >= 0 ? request.query.left(separator) : request.query;
    const QString id = QString::fromUtf8(separator >= 0 ? urlDecode(request.query.mid(separator + 1)) : QByteArray());
    if (key != QByteArrayLiteral("id") || id.isEmpty() || id.size() > 160) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    ShareSelectionSnapshot selected;
    if (ShareError error = snapshot(share, &selected); !error.ok()) {
        Response response;
        response.status = 500;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    const ShareMaterial* found = nullptr;
    for (const ShareMaterial& material : selected.materials) {
        if (material.id == id) {
            found = &material;
            break;
        }
    }
    if (found == nullptr || !found->cover.has_value()) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    QString full;
    if (ShareError error = openMaterial(share.token, id, *found->cover, &full); !error.ok()) {
        Response response;
        response.status = 404;
        response.body = error.message.toUtf8();
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    const QFileInfo info(full);
    const QByteArray tag = etagFor(share.token, *found, full, info);
    const QByteArray ifMatch = request.header("if-match");
    if (!ifMatch.isEmpty() && !etagMatches(ifMatch, tag)) {
        Response response;
        response.status = 412;
        response.headers.insert("etag", tag);
        writeResponse(connection, std::move(response), request.method == "HEAD");
        return;
    }
    Response response;
    response.contentType = "application/octet-stream";
    response.headers.insert("etag", tag);
    response.headers.insert("accept-ranges", "bytes");
    response.headers.insert("content-disposition",
        "attachment; filename=\"download" + QByteArray::fromStdString(QFileInfo(full).suffix().toStdString())
            + "\"; filename*=UTF-8''" + percentEncodeHeaderValue(found->name + QLatin1Char('.')
                + QFileInfo(full).suffix()).toLatin1());
    response.filePath = full;
    response.fileOffset = 0;
    response.fileLength = info.size();
    response.fileBody = true;
    if (request.method == "GET") {
        const QByteArray range = request.header("range").trimmed();
        if (range.isEmpty() || range.startsWith("bytes=0-")) {
            logAction(QStringLiteral("download"), share, request, 1, id);
        }
    }

    ShareRelayRequest relayRequest{
        request.method, hostNameFromHeader(request.header("host")), request.path.toUtf8(), request.query,
        request.header("origin"), request.header("if-range"), request.header("range"), tag,
        request.header("x-share-relay-grant"), request.header("access-control-request-method"),
    };
    if (request.method == "HEAD" && relay_.authorize(relayRequest) == RelayDecision::PassThrough) {
        QByteArray relayHosts;
        QByteArray grant;
        ShareRelayRequest offerRequest = relayRequest;
        offerRequest.ifMatch = tag;
        if (relay_.offer(offerRequest, &relayHosts, &grant)) {
            response.headers.insert("x-share-relays", relayHosts);
            response.headers.insert("x-share-relay-grant", grant);
        }
    }
    writeRangeOrWhole(connection, std::move(response), request, request.method == "HEAD");
}

void ShareHttpServer::handlePrepareArchive(Connection* connection, const Request& request, const MaterialShare& share)
{
    if (request.method != "POST") {
        Response response;
        response.status = 405;
        response.headers.insert("allow", "POST");
        writeResponse(connection, std::move(response), false);
        return;
    }
    if (!acceptJson(request)) {
        Response response;
        response.status = 415;
        writeResponse(connection, std::move(response), false);
        return;
    }
    if (!authorized(request, share)) {
        Response response;
        response.status = 401;
        writeResponse(connection, std::move(response), false);
        return;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        Response response;
        response.status = 400;
        writeResponse(connection, std::move(response), false);
        return;
    }
    const QJsonObject input = document.object();
    const QJsonValue idsValue = input.value(QStringLiteral("ids"));
    QSet<QString> ids;
    bool allMaterials = false;
    if (idsValue.isNull() || idsValue.isUndefined()) {
        allMaterials = true;
    } else if (idsValue.isArray()) {
        const QJsonArray array = idsValue.toArray();
        if (array.isEmpty()) {
            Response response;
            response.status = 400;
            writeResponse(connection, std::move(response), false);
            return;
        }
        for (const QJsonValue& value : array) {
            if (!value.isString() || value.toString().isEmpty() || value.toString().size() > 160) {
                Response response;
                response.status = 400;
                writeResponse(connection, std::move(response), false);
                return;
            }
            ids.insert(value.toString());
        }
    } else {
        Response response;
        response.status = 400;
        writeResponse(connection, std::move(response), false);
        return;
    }
    const bool parallel = input.value(QStringLiteral("parallel")).toBool(false);
    ShareSelectionSnapshot selected;
    if (ShareError error = snapshot(share, &selected); !error.ok()) {
        Response response;
        response.status = 500;
        writeResponse(connection, std::move(response), false);
        return;
    }
    QVector<ShareMaterial> entries;
    for (const ShareMaterial& material : selected.materials) {
        if (!material.cover.has_value() || (!allMaterials && !ids.contains(material.id))) {
            continue;
        }
        entries.append(material);
    }
    if (entries.isEmpty() || (!allMaterials && entries.size() != ids.size())) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), false);
        return;
    }

    const QDateTime now = options_.clock().toUTC();
    const QString ticket = randomHex(24);
    if (!parallel) {
        Ticket pending{share.token, ids, allMaterials, now.addSecs(120) < share.expiresAt ? now.addSecs(120)
                                                                                          : share.expiresAt};
        tickets_.insert(ticket, pending);
        QJsonObject json{
            {QStringLiteral("url"), QStringLiteral("archive/") + ticket},
        };
        Response response;
        response.contentType = "application/json; charset=utf-8";
        response.body = QJsonDocument(json).toJson(QJsonDocument::Compact);
        writeResponse(connection, std::move(response), false);
        return;
    }
    if (activeArchiveSlots_ >= kArchiveSlotLimit) {
        Response response;
        response.status = 503;
        writeResponse(connection, std::move(response), false);
        return;
    }

    auto job = std::make_shared<ArchiveJob>();
    job->token = share.token;
    job->ids = ids;
    job->allMaterials = allMaterials;
    job->lastAccess = now;
    const QString outputPath = QDir::temp().filePath(
        QStringLiteral("cj-share-%1.zip").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    job->path = outputPath;
    ++activeArchiveSlots_;
    archives_.insert(ticket, job);
    const QVector<ShareMaterial> captured = entries;
    QMetaObject::invokeMethod(this, [this, job, captured, outputPath] {
        QVector<ZipEntrySource> sources;
        for (const ShareMaterial& material : captured) {
            const QString relative = material.cover.value_or(QString());
            QString full;
            if (openMaterial(job->token, material.id, relative, &full).ok()) {
                const QString extension = QFileInfo(full).suffix();
                sources.append(ZipEntrySource{
                    material.name + (extension.isEmpty() ? QString() : QStringLiteral(".") + extension),
                    full,
                    QFileInfo(full).size(),
                });
            }
        }
        const ZipError error = sources.size() == captured.size()
            ? ZipWriter::writeStored(outputPath, sources)
            : ZipError{QStringLiteral("not_found"), QStringLiteral("素材文件不可用。")};
        if (!error.ok()) {
            job->failed = true;
            if (options_.reportError) {
                options_.reportError(QStringLiteral("分享 ZIP 准备失败：%1").arg(error.message));
            }
            return;
        }
        QFile file(outputPath);
        if (!file.open(QIODevice::ReadOnly)) {
            job->failed = true;
            return;
        }
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!hash.addData(&file)) {
            job->failed = true;
            return;
        }
        job->etag = etagValue(hash.result()).toLatin1();
        job->size = file.size();
        job->entryCount = sources.size();
        job->ready = true;
    }, Qt::QueuedConnection);

    QJsonObject json{
        {QStringLiteral("url"), QStringLiteral("archive-file/") + ticket},
        {QStringLiteral("name"), QStringLiteral("创界素材.zip")},
    };
    Response response;
    response.status = 202;
    response.contentType = "application/json; charset=utf-8";
    response.body = QJsonDocument(json).toJson(QJsonDocument::Compact);
    writeResponse(connection, std::move(response), false);
}

void ShareHttpServer::handleBatchArchive(Connection* connection, const Request& request,
    const MaterialShare& share)
{
    if (request.method != "GET") {
        Response response;
        response.status = 405;
        response.headers.insert("allow", "GET");
        writeResponse(connection, std::move(response), false);
        return;
    }
    if (!authorized(request, share)) {
        Response response;
        response.status = 401;
        writeResponse(connection, std::move(response), false);
        return;
    }
    const int slash = request.path.lastIndexOf(QLatin1Char('/'));
    const QString ticket = request.path.mid(slash + 1);
    auto it = tickets_.find(ticket);
    if (it == tickets_.end() || it->token != share.token || it->expiresAt <= options_.clock().toUTC()) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), false);
        return;
    }
    const Ticket pending = *it;
    tickets_.erase(it);
    if (activeArchiveSlots_ >= kArchiveSlotLimit) {
        Response response;
        response.status = 503;
        writeResponse(connection, std::move(response), false);
        return;
    }
    ShareSelectionSnapshot selected;
    if (ShareError error = snapshot(share, &selected); !error.ok()) {
        Response response;
        response.status = 500;
        writeResponse(connection, std::move(response), false);
        return;
    }
    QVector<ShareMaterial> entries;
    for (const ShareMaterial& material : selected.materials) {
        if (material.cover.has_value() && (pending.allMaterials || pending.ids.contains(material.id))) {
            entries.append(material);
        }
    }
    if (entries.isEmpty() || (!pending.allMaterials && entries.size() != pending.ids.size())) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), false);
        return;
    }
    QVector<ZipEntrySource> sources;
    for (const ShareMaterial& material : entries) {
        QString full;
        if (ShareError error = openMaterial(share.token, material.id, *material.cover, &full); !error.ok()) {
            Response response;
            response.status = 404;
            writeResponse(connection, std::move(response), false);
            return;
        }
        const QString extension = QFileInfo(full).suffix();
        sources.append(ZipEntrySource{
            material.name + (extension.isEmpty() ? QString() : QStringLiteral(".") + extension),
            full,
            QFileInfo(full).size(),
        });
    }
    const QString outputPath = QDir::temp().filePath(
        QStringLiteral("cj-share-%1.zip").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    const ZipError zipError = ZipWriter::writeStored(outputPath, sources);
    if (!zipError.ok()) {
        Response response;
        response.status = 500;
        writeResponse(connection, std::move(response), false);
        return;
    }
    ++activeArchiveSlots_;
    QFile archive(outputPath);
    if (!archive.open(QIODevice::ReadOnly)) {
        archive.remove();
        --activeArchiveSlots_;
        Response response;
        response.status = 500;
        writeResponse(connection, std::move(response), false);
        return;
    }
    const qint64 size = archive.size();
    archive.close();
    Response response;
    response.contentType = "application/zip";
    response.headers.insert("content-disposition",
        "attachment; filename=\"share.zip\"; filename*=UTF-8''" + percentEncodeHeaderValue(QStringLiteral("创界素材.zip")).toLatin1());
    response.filePath = outputPath;
    response.fileOffset = 0;
    response.fileLength = size;
    response.fileBody = true;
    logAction(QStringLiteral("download"), share, request, entries.size(),
        entries.size() == 1 ? entries.first().id : QString());
    writeRangeOrWhole(connection, std::move(response), request, false);
    archive.remove();
    --activeArchiveSlots_;
}

void ShareHttpServer::handleArchiveFile(Connection* connection, const Request& request,
    const MaterialShare& share, bool head)
{
    if (request.method != "GET" && request.method != "HEAD") {
        Response response;
        response.status = 405;
        response.headers.insert("allow", "GET, HEAD, DELETE");
        writeResponse(connection, std::move(response), head);
        return;
    }
    if (!authorized(request, share)) {
        Response response;
        response.status = 401;
        writeResponse(connection, std::move(response), head);
        return;
    }
    const int slash = request.path.lastIndexOf(QLatin1Char('/'));
    const QString ticket = request.path.mid(slash + 1);
    auto it = archives_.find(ticket);
    if (it == archives_.end() || it->get()->token != share.token) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), head);
        return;
    }
    std::shared_ptr<ArchiveJob> job = *it;
    job->lastAccess = options_.clock().toUTC();
    if (job->failed) {
        releaseJob(ticket);
        Response response;
        response.status = 500;
        writeResponse(connection, std::move(response), head);
        return;
    }
    if (!job->ready) {
        Response response;
        response.status = 202;
        response.headers.insert("retry-after", "1");
        writeResponse(connection, std::move(response), head);
        return;
    }
    ShareSelectionSnapshot current;
    if (ShareError error = snapshot(share, &current); !error.ok()) {
        Response response;
        response.status = 500;
        writeResponse(connection, std::move(response), head);
        return;
    }
    QVector<ShareMaterial> entries;
    for (const ShareMaterial& material : current.materials) {
        if (material.cover.has_value() && (job->allMaterials || job->ids.contains(material.id))) {
            entries.append(material);
        }
    }
    if (entries.isEmpty() || (!job->allMaterials && entries.size() != job->ids.size())) {
        releaseJob(ticket);
        Response response;
        response.status = 409;
        writeResponse(connection, std::move(response), head);
        return;
    }
    const QByteArray ifMatch = request.header("if-match");
    if (!ifMatch.isEmpty() && !etagMatches(ifMatch, job->etag)) {
        Response response;
        response.status = 412;
        response.headers.insert("etag", job->etag);
        writeResponse(connection, std::move(response), head);
        return;
    }
    Response response;
    response.contentType = "application/zip";
    response.headers.insert("etag", job->etag);
    response.headers.insert("accept-ranges", "bytes");
    response.headers.insert("content-disposition",
        "attachment; filename=\"share.zip\"; filename*=UTF-8''" + percentEncodeHeaderValue(QStringLiteral("创界素材.zip")).toLatin1());
    response.filePath = job->path;
    response.fileOffset = 0;
    response.fileLength = job->size;
    response.fileBody = true;
    if (request.method == "GET") {
        const QByteArray range = request.header("range").trimmed();
        if (range.isEmpty() || range.startsWith("bytes=0-")) {
            logAction(QStringLiteral("download"), share, request, job->entryCount,
                job->entryCount == 1 ? *job->ids.constBegin() : QString());
        }
    }
    if (request.method == "HEAD") {
        ShareRelayRequest relayRequest{
            request.method,
            hostNameFromHeader(request.header("host")),
            request.path.toUtf8(),
            request.query,
            request.header("origin"),
            request.header("if-range"),
            request.header("range"),
            job->etag,
            request.header("x-share-relay-grant"),
            request.header("access-control-request-method"),
        };
        if (relay_.authorize(relayRequest) == RelayDecision::PassThrough) {
            QByteArray relayHosts;
            QByteArray grant;
            if (relay_.offer(relayRequest, &relayHosts, &grant)) {
                response.headers.insert("x-share-relays", relayHosts);
                response.headers.insert("x-share-relay-grant", grant);
            }
        }
    }
    writeRangeOrWhole(connection, std::move(response), request, head);
}

void ShareHttpServer::handleReleaseArchive(Connection* connection, const Request& request,
    const MaterialShare& share)
{
    if (request.method != "DELETE") {
        Response response;
        response.status = 405;
        response.headers.insert("allow", "DELETE");
        writeResponse(connection, std::move(response), false);
        return;
    }
    if (!authorized(request, share)) {
        Response response;
        response.status = 401;
        writeResponse(connection, std::move(response), false);
        return;
    }
    const int slash = request.path.lastIndexOf(QLatin1Char('/'));
    const QString ticket = request.path.mid(slash + 1);
    auto it = archives_.find(ticket);
    if (it == archives_.end() || it->get()->token != share.token) {
        Response response;
        response.status = 404;
        writeResponse(connection, std::move(response), false);
        return;
    }
    releaseJob(ticket);
    Response response;
    response.status = 204;
    writeResponse(connection, std::move(response), false);
}

void ShareHttpServer::handleRelayPreflight(Connection* connection, const Request& request)
{
    Response response;
    response.status = 204;
    response.headers.insert("access-control-allow-origin", relay_.corsOrigin());
    response.headers.insert("vary", "Origin");
    response.headers.insert("access-control-expose-headers", "ETag, Content-Range");
    response.headers.insert("access-control-allow-methods", "GET");
    response.headers.insert("access-control-allow-headers", "Range, If-Match, X-Share-Relay-Grant");
    response.headers.insert("access-control-max-age", "60");
    response.headers.insert("cross-origin-resource-policy", "cross-origin");
    writeResponse(connection, std::move(response), false);
}

void ShareHttpServer::logAction(const QString& action, const MaterialShare& share,
    const Request& request, int count, const QString& materialId)
{
    if (options_.logDirectory.isEmpty()) {
        return;
    }
    const QDateTime now = options_.clock().toUTC();
    const QByteArray forwarded = request.header("cf-connecting-ip");
    QHostAddress address;
    const QString ip = address.setAddress(QString::fromLatin1(forwarded)) ? address.toString()
                                                                           : request.remoteAddress;
    const QString id = QString::fromLatin1(
        QCryptographicHash::hash(share.token.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
    QJsonObject entry{
        {QStringLiteral("time"), isoTime(now)},
        {QStringLiteral("action"), action},
        {QStringLiteral("share"), id},
        {QStringLiteral("ip"), ip},
    };
    if (count >= 0) {
        entry.insert(QStringLiteral("count"), count);
    }
    if (!materialId.isEmpty()) {
        entry.insert(QStringLiteral("materialId"), materialId);
    }
    if (!QDir().mkpath(options_.logDirectory)) {
        if (options_.reportError) {
            options_.reportError(QStringLiteral("分享日志目录创建失败。"));
        }
        return;
    }
    QFile file(QDir(options_.logDirectory).filePath(now.toString(QStringLiteral("yyyy-MM-dd")) + QStringLiteral(".jsonl")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        if (options_.reportError) {
            options_.reportError(QStringLiteral("分享日志写入失败。"));
        }
        return;
    }
    file.write(QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n');
}

void ShareHttpServer::releaseConnection(Connection* connection, quint64 id)
{
    const auto found = connections_.find(connection);
    if (found == connections_.end() || found->get()->id != id) {
        return;
    }
    connections_.erase(found);
}

void ShareHttpServer::expireArchives()
{
    const QDateTime cutoff = options_.clock().toUTC().addSecs(-600);
    QStringList expired;
    for (auto it = archives_.begin(); it != archives_.end(); ++it) {
        if (it->get()->lastAccess <= cutoff || it->get()->failed) {
            expired.append(it.key());
        }
    }
    for (const QString& ticket : expired) {
        releaseJob(ticket);
    }
    const QDateTime now = options_.clock().toUTC();
    for (auto it = tickets_.begin(); it != tickets_.end();) {
        if (it->expiresAt <= now) {
            it = tickets_.erase(it);
        } else {
            ++it;
        }
    }
}

void ShareHttpServer::releaseJob(const QString& ticket)
{
    auto it = archives_.find(ticket);
    if (it != archives_.end()) {
        const QString path = it->get()->path;
        archives_.erase(it);
        if (!path.isEmpty()) {
            QFile::remove(path);
        }
        if (activeArchiveSlots_ > 0) {
            --activeArchiveSlots_;
        }
    }
}

void ShareHttpServer::writeResponse(Connection* connection, Response response, bool head)
{
    QTcpSocket* socket = connection->socket.get();
    if (socket == nullptr || socket->state() != QAbstractSocket::ConnectedState) {
        return;
    }
    QByteArray filePrefix;
    qint64 bodyLength = response.body.size();
    if (response.fileBody) {
        const QFileInfo info(response.filePath);
        if (!info.exists() || !info.isFile() || isReparsePoint(response.filePath)) {
            response.status = 404;
            response.fileBody = false;
            response.body.clear();
            bodyLength = 0;
        } else {
            if (response.fileLength < 0) {
                response.fileLength = info.size() - response.fileOffset;
            }
            bodyLength = response.fileLength;
        }
    }
    if (response.status == 204 || response.status == 304) {
        bodyLength = 0;
        response.body.clear();
        response.fileBody = false;
    }
    QByteArray output;
    output.reserve(512 + (response.fileBody ? 0 : response.body.size()));
    output.append("HTTP/1.1 ");
    output.append(QByteArray::number(response.status));
    output.append(' ');
    output.append(httpReason(response.status).toLatin1());
    output.append("\r\n");
    output.append("Date: ");
    output.append(options_.clock().toUTC().toString(Qt::RFC2822Date).toLatin1());
    output.append("\r\n");
    output.append("Connection: ");
    output.append(connection->keepAlive ? "keep-alive" : "close");
    output.append("\r\n");
    output.append("Cache-Control: no-store\r\n");
    output.append("X-Content-Type-Options: nosniff\r\n");
    output.append("X-Frame-Options: DENY\r\n");
    output.append("Referrer-Policy: no-referrer\r\n");
    const bool hasResourcePolicy = response.headers.contains("cross-origin-resource-policy");
    if (connection->relayCors) {
        output.append("Access-Control-Allow-Origin: ");
        output.append(relay_.corsOrigin());
        output.append("\r\n");
        output.append("Vary: Origin\r\n");
        output.append("Access-Control-Expose-Headers: ETag, Content-Range\r\n");
        if (!hasResourcePolicy) {
            output.append("Cross-Origin-Resource-Policy: cross-origin\r\n");
        }
    } else if (!hasResourcePolicy) {
        output.append("Cross-Origin-Resource-Policy: same-origin\r\n");
    }
    output.append("Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; connect-src 'self' https://*.trycloudflare.com; base-uri 'none'; frame-ancestors 'none'; form-action 'none'\r\n");
    output.append("Content-Type: ");
    output.append(response.contentType);
    output.append("\r\n");
    if (response.status != 204) {
        output.append("Content-Length: ");
        output.append(QByteArray::number(bodyLength));
        output.append("\r\n");
    }
    for (auto it = response.headers.constBegin(); it != response.headers.constEnd(); ++it) {
        output.append(it.key());
        output.append(": ");
        output.append(it.value());
        output.append("\r\n");
    }
    output.append("\r\n");
    if (!head && !response.body.isEmpty()) {
        output.append(response.body);
    }
    socket->write(output);
    if (!head && response.fileBody && response.fileLength > 0) {
        QFile file(response.filePath);
        if (file.open(QIODevice::ReadOnly) && file.seek(response.fileOffset)) {
            qint64 remaining = response.fileLength;
            std::array<char, 128 * 1024> buffer{};
            while (remaining > 0 && socket->state() == QAbstractSocket::ConnectedState) {
                const qint64 count = file.read(buffer.data(), std::min<qint64>(buffer.size(), remaining));
                if (count <= 0) {
                    break;
                }
                const QByteArray chunk = QByteArray::fromRawData(buffer.data(), static_cast<qsizetype>(count));
                qint64 written = 0;
                while (written < chunk.size() && socket->state() == QAbstractSocket::ConnectedState) {
                    const qint64 part = socket->write(chunk.constData() + written, chunk.size() - written);
                    if (part <= 0) {
                        break;
                    }
                    written += part;
                }
                if (!socket->waitForBytesWritten(30000)) {
                    break;
                }
                remaining -= count;
            }
        }
    }
    socket->flush();
    if (!connection->keepAlive) {
        socket->disconnectFromHost();
    }
}

void ShareHttpServer::writeRangeOrWhole(Connection* connection, Response response,
    const Request& request, bool head)
{
    if (!response.fileBody) {
        writeResponse(connection, std::move(response), head);
        return;
    }
    const QFileInfo info(response.filePath);
    if (!info.exists() || !info.isFile()) {
        Response missing;
        missing.status = 404;
        writeResponse(connection, std::move(missing), head);
        return;
    }
    const qint64 total = response.fileLength >= 0 ? response.fileLength : info.size();
    const QByteArray rangeHeader = request.header("range");
    qint64 start = 0;
    qint64 end = total - 1;
    bool partial = false;
    if (!rangeHeader.isEmpty()) {
        const QByteArray ifRange = request.header("if-range");
        const QByteArray tag = response.headers.value("etag");
        if (!ifRange.isEmpty() && !etagMatches(ifRange, tag)) {
            partial = false;
        } else if (!parseRange(rangeHeader, total, &start, &end)) {
            Response invalid;
            invalid.status = 416;
            invalid.headers.insert("content-range", "bytes */" + QByteArray::number(total));
            writeResponse(connection, std::move(invalid), head);
            return;
        } else {
            partial = true;
        }
    }
    response.status = partial ? 206 : 200;
    response.fileOffset = start;
    response.fileLength = partial ? end - start + 1 : total;
    response.headers.insert("content-range",
        partial ? "bytes " + QByteArray::number(start) + "-" + QByteArray::number(end) + "/"
                      + QByteArray::number(total)
                : QByteArray());
    if (!partial) {
        response.headers.remove("content-range");
    }
    writeResponse(connection, std::move(response), head);
}

} // namespace cj::sharing
