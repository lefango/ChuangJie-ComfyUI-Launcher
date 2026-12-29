#pragma once

#include <QUrl>

class CanvasPolicy final
{
public:
    static bool isAllowedAddress(const QUrl &address);
    static bool hasSameOrigin(const QUrl &first, const QUrl &second);
    static bool canNavigate(const QUrl &target, const QUrl &activeAddress, bool running);
    static bool canGrantLoopbackNetwork(const QUrl &requester, const QUrl &activeAddress, bool running);
    static bool isExternalHttp(const QUrl &address);
};
