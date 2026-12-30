#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QUrl>
#include <QVector>

#include <functional>

namespace cj::sharing {

struct ShareRoutes {
    QUrl primary;
    QVector<QUrl> relays;
};

struct ShareRelayRequest {
    QByteArray method;
    QString host;
    QByteArray path;
    QByteArray query;
    QByteArray origin;
    QByteArray ifRange;
    QByteArray range;
    QByteArray ifMatch;
    QByteArray grant;
    QByteArray accessControlRequestMethod;
};

enum class RelayDecision {
    PassThrough,
    Forbidden,
    Unauthorized,
    Preflight,
    AuthorizedRelay,
};

class ShareRelayAccess final {
public:
    using Routes = std::function<ShareRoutes()>;
    using Clock = std::function<QDateTime()>;

    explicit ShareRelayAccess(Routes routes = {}, Clock clock = {});

    bool offer(const ShareRelayRequest& request, QByteArray* relayHosts, QByteArray* grant) const;
    RelayDecision authorize(const ShareRelayRequest& request) const;
    bool isAuthorized(const ShareRelayRequest& request) const;
    QByteArray signRelay(const ShareRelayRequest& request, const QByteArray& tag, const QByteArray& expiry,
        const QByteArray& origin) const;
    QByteArray corsOrigin() const;

private:
    bool verify(const ShareRelayRequest& request, const QByteArray& origin) const;
    QByteArray sign(const ShareRelayRequest& request, const QByteArray& tag, const QByteArray& expiry,
        const QByteArray& origin) const;

    QByteArray cookieKey_;
    Routes routes_;
    Clock clock_;
};

} // namespace cj::sharing
