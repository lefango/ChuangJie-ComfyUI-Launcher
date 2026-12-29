#include "CanvasPolicy.hpp"

#include <QString>

bool CanvasPolicy::isAllowedAddress(const QUrl &address)
{
    if (!address.isValid() || address.scheme() != QStringLiteral("http")
        || address.authority(QUrl::FullyEncoded).contains(QLatin1Char('@')))
        return false;

    const auto host = address.host().toLower();
    return host == QStringLiteral("localhost") || host == QStringLiteral("127.0.0.1");
}

bool CanvasPolicy::hasSameOrigin(const QUrl &first, const QUrl &second)
{
    if (!first.isValid() || !second.isValid())
        return false;

    const auto defaultPort = [](const QUrl &url) {
        return url.port(url.scheme() == QStringLiteral("https") ? 443 : 80);
    };
    return first.scheme().compare(second.scheme(), Qt::CaseInsensitive) == 0
        && first.host().compare(second.host(), Qt::CaseInsensitive) == 0
        && defaultPort(first) == defaultPort(second);
}

bool CanvasPolicy::canNavigate(const QUrl &target, const QUrl &activeAddress, bool running)
{
    return running && isAllowedAddress(activeAddress)
        && !target.authority(QUrl::FullyEncoded).contains(QLatin1Char('@'))
        && hasSameOrigin(target, activeAddress);
}

bool CanvasPolicy::canGrantLoopbackNetwork(const QUrl &requester, const QUrl &activeAddress, bool running)
{
    return running && isAllowedAddress(activeAddress)
        && !requester.authority(QUrl::FullyEncoded).contains(QLatin1Char('@'))
        && requester.scheme() == QStringLiteral("http")
        && hasSameOrigin(requester, activeAddress);
}

bool CanvasPolicy::isExternalHttp(const QUrl &address)
{
    return address.isValid()
        && !address.authority(QUrl::FullyEncoded).contains(QLatin1Char('@'))
        && (address.scheme() == QStringLiteral("http") || address.scheme() == QStringLiteral("https"));
}
