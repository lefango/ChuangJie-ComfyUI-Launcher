#include "cj/business/sharing/share_relay.hpp"

#include <QCryptographicHash>
#include <QHostAddress>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QStringList>
#include <QUrl>

namespace cj::sharing {
namespace {

constexpr qint64 kMaxRelayRange = 8LL * 1024 * 1024;

QByteArray randomKey()
{
    QByteArray key(32, Qt::Uninitialized);
    for (int index = 0; index < key.size(); ++index) {
        key[index] = static_cast<char>(QRandomGenerator::system()->bounded(256));
    }
    return key;
}

QString authority(const QUrl& url)
{
    if (!url.isValid() || url.scheme().isEmpty() || url.host().isEmpty()) {
        return {};
    }
    const int port = url.port();
    const bool defaultPort = (url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0 && port == 443)
        || (url.scheme().compare(QStringLiteral("http"), Qt::CaseInsensitive) == 0 && port == 80);
    return url.scheme().toLower() + QStringLiteral("://") + url.host().toLower()
        + (port > 0 && !defaultPort ? QStringLiteral(":") + QString::number(port) : QString());
}

bool isLoopbackHost(const QString& host)
{
    if (host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0) {
        return true;
    }
    QHostAddress address;
    return address.setAddress(host) && address.isLoopback();
}

QString normalizedHost(QString host)
{
    host = host.trimmed();
    if (host.startsWith(QLatin1Char('['))) {
        const int close = host.indexOf(QLatin1Char(']'));
        return close > 0 ? host.mid(1, close - 1).toLower() : host.toLower();
    }
    const int colon = host.indexOf(QLatin1Char(':'));
    if (colon > 0 && host.indexOf(QLatin1Char(':'), colon + 1) < 0) {
        host = host.left(colon);
    }
    return host.toLower();
}

bool parseSingleRange(const QByteArray& value, qint64* start, qint64* end)
{
    const QByteArray trimmed = value.trimmed();
    if (!trimmed.startsWith("bytes=")) {
        return false;
    }
    const QByteArray spec = trimmed.mid(6);
    if (spec.contains(',')) {
        return false;
    }
    const int dash = spec.indexOf('-');
    if (dash <= 0 || dash == spec.size() - 1) {
        return false;
    }
    bool startOk = false;
    bool endOk = false;
    const qint64 parsedStart = spec.left(dash).toLongLong(&startOk);
    const qint64 parsedEnd = spec.mid(dash + 1).toLongLong(&endOk);
    if (!startOk || !endOk || parsedStart < 0 || parsedEnd < parsedStart
        || parsedEnd - parsedStart >= kMaxRelayRange) {
        return false;
    }
    *start = parsedStart;
    *end = parsedEnd;
    return true;
}

QByteArray hmacHex(const QByteArray& key, const QByteArray& payload)
{
    return QMessageAuthenticationCode::hash(payload, key, QCryptographicHash::Sha256).toHex().toUpper();
}

} // namespace

ShareRelayAccess::ShareRelayAccess(Routes routes, Clock clock)
    : cookieKey_(randomKey())
    , routes_(std::move(routes))
    , clock_(std::move(clock))
{
    if (!routes_) {
        routes_ = [] { return ShareRoutes{}; };
    }
    if (!clock_) {
        clock_ = [] { return QDateTime::currentDateTimeUtc(); };
    }
}

QByteArray ShareRelayAccess::corsOrigin() const
{
    const ShareRoutes current = routes_();
    return authority(current.primary).toLatin1();
}

bool ShareRelayAccess::offer(const ShareRelayRequest& request, QByteArray* relayHosts, QByteArray* grant) const
{
    if (request.method.compare("HEAD", Qt::CaseInsensitive) != 0) {
        return false;
    }
    const ShareRoutes current = routes_();
    if (!current.primary.isValid() || current.relays.isEmpty()) {
        return false;
    }
    if (normalizedHost(request.host) != normalizedHost(current.primary.host())) {
        return false;
    }
    const qint64 expiry = clock_().toUTC().addSecs(15 * 60).toSecsSinceEpoch();
    const QByteArray expiryBytes = QByteArray::number(expiry);
    const QByteArray origin = authority(current.primary).toLatin1();
    const QByteArray tag = request.ifMatch;
    QByteArray hosts;
    for (const QUrl& relay : current.relays) {
        if (!relay.isValid() || relay.host().isEmpty()) {
            continue;
        }
        if (!hosts.isEmpty()) {
            hosts.append(',');
        }
        hosts.append(relay.host().toLatin1());
    }
    if (hosts.isEmpty()) {
        return false;
    }
    const QByteArray signature = sign(request, tag, expiryBytes, origin);
    if (relayHosts != nullptr) {
        *relayHosts = hosts;
    }
    if (grant != nullptr) {
        *grant = expiryBytes + QByteArrayLiteral(".") + signature;
    }
    return true;
}

RelayDecision ShareRelayAccess::authorize(const ShareRelayRequest& request) const
{
    const ShareRoutes current = routes_();
    const QString host = normalizedHost(request.host);
    bool relayHost = false;
    for (const QUrl& relay : current.relays) {
        if (!relay.host().isEmpty() && host.compare(relay.host(), Qt::CaseInsensitive) == 0) {
            relayHost = true;
            break;
        }
    }
    if (!relayHost) {
        if (current.primary.isValid() && host.compare(current.primary.host(), Qt::CaseInsensitive) == 0) {
            return RelayDecision::PassThrough;
        }
        if (isLoopbackHost(host)) {
            return RelayDecision::PassThrough;
        }
        return RelayDecision::Forbidden;
    }

    const QByteArray origin = authority(current.primary).toLatin1();
    if (origin.isEmpty() || request.origin != origin) {
        return RelayDecision::Forbidden;
    }
    const QStringList segments = QString::fromUtf8(request.path).split(QLatin1Char('/'));
    const bool download = segments.size() == 4 && segments.at(0).isEmpty() && segments.at(1) == QStringLiteral("s")
        && segments.at(3) == QStringLiteral("download");
    const bool archive = segments.size() == 5 && segments.at(0).isEmpty() && segments.at(1) == QStringLiteral("s")
        && segments.at(3) == QStringLiteral("archive-file");
    if (!download && !archive) {
        return RelayDecision::Forbidden;
    }
    if (request.method.compare("OPTIONS", Qt::CaseInsensitive) == 0
        && request.accessControlRequestMethod.compare("GET", Qt::CaseInsensitive) == 0) {
        return RelayDecision::Preflight;
    }
    qint64 start = 0;
    qint64 end = 0;
    if (request.method.compare("GET", Qt::CaseInsensitive) != 0 || !request.ifRange.isEmpty()
        || !parseSingleRange(request.range, &start, &end) || !verify(request, origin)) {
        return RelayDecision::Unauthorized;
    }
    return RelayDecision::AuthorizedRelay;
}

bool ShareRelayAccess::verify(const ShareRelayRequest& request, const QByteArray& origin) const
{
    const QByteArray grant = request.grant.trimmed();
    const int separator = grant.indexOf('.');
    if (separator < 1 || separator > 12 || grant.size() != separator + 65) {
        return false;
    }
    bool ok = false;
    const qint64 expiry = grant.left(separator).toLongLong(&ok);
    if (!ok || expiry <= clock_().toUTC().toSecsSinceEpoch()) {
        return false;
    }
    const QByteArray tag = request.ifMatch;
    if (tag.size() <= 2 || tag.size() > 128) {
        return false;
    }
    const QByteArray expected = sign(request, tag, grant.left(separator), origin);
    const QByteArray actual = grant.mid(separator + 1);
    if (expected.size() != actual.size()) {
        return false;
    }
    unsigned char difference = 0;
    for (int index = 0; index < expected.size(); ++index) {
        difference |= static_cast<unsigned char>(expected.at(index) ^ actual.at(index));
    }
    return difference == 0;
}

QByteArray ShareRelayAccess::sign(const ShareRelayRequest& request, const QByteArray& tag,
    const QByteArray& expiry, const QByteArray& origin) const
{
    QByteArray payload;
    payload.append(request.path);
    if (!request.query.isEmpty()) {
        payload.append('?');
        payload.append(request.query);
    }
    payload.append('\n');
    payload.append(tag);
    payload.append('\n');
    payload.append(expiry);
    payload.append('\n');
    payload.append(origin);
    return hmacHex(cookieKey_, payload);
}

QByteArray ShareRelayAccess::signRelay(const ShareRelayRequest& request, const QByteArray& tag,
    const QByteArray& expiry, const QByteArray& origin) const
{
    return sign(request, tag, expiry, origin);
}

bool ShareRelayAccess::isAuthorized(const ShareRelayRequest& request) const
{
    return authorize(request) == RelayDecision::AuthorizedRelay;
}

} // namespace cj::sharing
