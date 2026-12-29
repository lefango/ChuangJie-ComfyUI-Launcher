#include "CanvasHost.hpp"
#include "CanvasPolicy.hpp"

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTimer>
#include <QVariant>
#include <QtQml>
#include <Windows.h>

namespace {

class ComApartment final
{
public:
    ComApartment()
        : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))
    {
    }

    ~ComApartment()
    {
        if (SUCCEEDED(result_))
            CoUninitialize();
    }

    bool isReady() const
    {
        return SUCCEEDED(result_);
    }

private:
    HRESULT result_;
};

bool checkPolicy()
{
    const QUrl active(QStringLiteral("http://127.0.0.1:18188/"));
    return CanvasPolicy::isAllowedAddress(active)
        && !CanvasPolicy::isAllowedAddress(QUrl(QStringLiteral("http://user@127.0.0.1:18188/"), QUrl::StrictMode))
        && !CanvasPolicy::isAllowedAddress(QUrl(QStringLiteral("http://@127.0.0.1:18188/"), QUrl::StrictMode))
        && !CanvasPolicy::isAllowedAddress(QUrl(QStringLiteral("http://192.0.2.1:18188/")))
        && CanvasPolicy::canNavigate(QUrl(QStringLiteral("http://127.0.0.1:18188/queue")), active, true)
        && !CanvasPolicy::canNavigate(QUrl(QStringLiteral("http://127.0.0.1:18189/queue")), active, true)
        && !CanvasPolicy::canNavigate(QUrl(QStringLiteral("http://user@127.0.0.1:18188/")), active, true)
        && !CanvasPolicy::canNavigate(QUrl(QStringLiteral("https://127.0.0.1:18188/")), active, true)
        && !CanvasPolicy::canNavigate(QUrl(QStringLiteral("http://127.0.0.1:18188/")), active, false)
        && CanvasPolicy::canGrantLoopbackNetwork(active, active, true)
        && !CanvasPolicy::canGrantLoopbackNetwork(QUrl(QStringLiteral("http://localhost:18188/")), active, true)
        && !CanvasPolicy::canGrantLoopbackNetwork(QUrl(QStringLiteral("https://127.0.0.1:18188/")), active, true);
}

}

int main(int argc, char *argv[])
{
    const ComApartment comApartment;
    if (!comApartment.isReady()) {
        qCritical() << "Could not initialize the WebView2 STA COM apartment.";
        return 1;
    }
    QGuiApplication app(argc, argv);
    const QStringList args = app.arguments();
    const bool smoke = args.contains(QStringLiteral("--smoke"));
    const bool running = args.contains(QStringLiteral("--running"));
    const bool captureOnly = args.contains(QStringLiteral("--capture-only"));
    QUrl address(QStringLiteral("http://127.0.0.1:8188/"));
    QString profileDirectory;
    QString eventLogPath;
    int exitAfterMs = 0;

    for (qsizetype index = 1; index + 1 < args.size(); ++index) {
        if (args.at(index) == QStringLiteral("--url"))
            address = QUrl(args.at(++index), QUrl::StrictMode);
        else if (args.at(index) == QStringLiteral("--profile-dir"))
            profileDirectory = args.at(++index);
        else if (args.at(index) == QStringLiteral("--event-log"))
            eventLogPath = args.at(++index);
        else if (args.at(index) == QStringLiteral("--exit-after-ms"))
            exitAfterMs = args.at(++index).toInt();
    }

    if (!CanvasPolicy::isAllowedAddress(address)) {
        qCritical() << "Rejected canvas URL. Expected an http localhost or 127.0.0.1 address without credentials.";
        return 2;
    }
    if (smoke && !checkPolicy()) {
        qCritical() << "Canvas URL or origin policy smoke check failed.";
        return 3;
    }

    CanvasHost host(address, profileDirectory, false);
    host.setEventLogPath(eventLogPath);
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("canvasHost"), &host);
    engine.rootContext()->setContextProperty(QStringLiteral("openExternalNavigation"), !captureOnly);
    engine.loadFromModule(QStringLiteral("LauncherCanvas"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty()) {
        qCritical() << "Canvas QML root could not be created.";
        return 4;
    }

    if (smoke) {
        auto *root = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
        if (root == nullptr || root->objectName() != QStringLiteral("launcherCanvasHost"))
            return 5;
        return 0;
    }

    if (running)
        host.setRunning(true);
    if (exitAfterMs > 0)
        QTimer::singleShot(exitAfterMs, &app, &QCoreApplication::quit);

    return app.exec();
}
