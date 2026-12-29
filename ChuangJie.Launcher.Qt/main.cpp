#include "LauncherAdapter.hpp"
#include "MockLauncherBackend.hpp"
#include "NativeLauncherBackend.hpp"
#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
#include "tests/LauncherSmoke.hpp"
#endif
#include "../prototypes/launcher-canvas/CanvasHost.hpp"

#include <QByteArray>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUrl>
#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
#include <QTest>
#endif
#include <QVariant>
#include <QVector>
#include <Windows.h>

#include <memory>

namespace {

constexpr auto kModuleUri = "ChuangJie.Launcher";

class ComApartment final
{
public:
    ComApartment() : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComApartment() { if (SUCCEEDED(result_)) CoUninitialize(); }
    [[nodiscard]] bool ready() const { return SUCCEEDED(result_); }
private:
    HRESULT result_;
};

#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
int runSmoke(LauncherAdapter& adapter, MockLauncherBackend& backend, QObject* root, int argc, char* argv[])
{
    LauncherSmoke smoke(root, adapter, backend);
    QVector<QByteArray> arguments;
    arguments.reserve(argc);
    for (int index = 0; index < argc; ++index) {
        const QString argument = QString::fromLocal8Bit(argv[index]);
        if (argument == QStringLiteral("--smoke") || argument == QStringLiteral("--demo-failure"))
            continue;
        arguments.append(QByteArray(argv[index]));
    }

    QVector<char*> filteredArguments;
    filteredArguments.reserve(arguments.size());
    for (QByteArray& argument : arguments)
        filteredArguments.append(argument.data());
    return QTest::qExec(&smoke, filteredArguments.size(), filteredArguments.data());
}
#endif

} // namespace

int main(int argc, char* argv[])
{
    const ComApartment comApartment;
    if (!comApartment.ready()) {
        qCritical() << "Could not initialize the WebView2 STA COM apartment";
        return 1;
    }
    QCoreApplication::setOrganizationName(QStringLiteral("ChuangJie"));
    QCoreApplication::setApplicationName(QStringLiteral("ComfyUI Launcher"));
    QGuiApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    const bool smokeMode = arguments.contains(QStringLiteral("--smoke"));
    const bool demoFailure = arguments.contains(QStringLiteral("--demo-failure"));
    const bool mockMode = arguments.contains(QStringLiteral("--mock")) || smokeMode || demoFailure;
    QString dataRoot = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const qsizetype dataRootIndex = arguments.indexOf(QStringLiteral("--data-root"));
    if (dataRootIndex >= 0 && dataRootIndex + 1 < arguments.size())
        dataRoot = QDir::cleanPath(QFileInfo(arguments.at(dataRootIndex + 1)).absoluteFilePath());
    if (dataRoot.isEmpty()) {
        qCritical() << "Could not determine the launcher data directory";
        return 2;
    }

    std::unique_ptr<LauncherBackend> backend;
    NativeLauncherBackend* nativeBackend = nullptr;
    if (mockMode) {
        backend = std::make_unique<MockLauncherBackend>(smokeMode || demoFailure);
    } else {
        auto productionBackend = std::make_unique<NativeLauncherBackend>(dataRoot);
        nativeBackend = productionBackend.get();
        backend = std::move(productionBackend);
    }
    LauncherAdapter adapter(*backend);
    CanvasHost canvasHost(QUrl(QStringLiteral("http://127.0.0.1:8188/")),
                          QDir(dataRoot).filePath(QStringLiteral("webview2")), false);
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("canvasHost"), &canvasHost);
    engine.setInitialProperties({
        {QStringLiteral("adapter"), QVariant::fromValue(&adapter)},
    });
    engine.loadFromModule(kModuleUri, "Main");

    if (engine.rootObjects().isEmpty()) {
        qCritical() << "QML engine failed to create the launcher window";
        return 1;
    }

    QObject* root = engine.rootObjects().constFirst();
    if (qobject_cast<QQuickWindow*>(root) == nullptr) {
        qCritical() << "QML root object is not a Qt Quick window";
        return 2;
    }

    adapter.initialize();
    QObject::connect(&adapter, &LauncherAdapter::eventReceived, &canvasHost,
        [nativeBackend, &canvasHost](const QVariantMap& event) {
            if (nativeBackend == nullptr) return;
            const QString type = event.value(QStringLiteral("type")).toString();
            if (type == QStringLiteral("snapshot")) {
                const QVariantMap state = event.value(QStringLiteral("state")).toMap();
                if (!state.value(QStringLiteral("running")).toBool()) canvasHost.setRunning(false);
                return;
            }
            if (type != QStringLiteral("status")) return;
            const bool running = event.value(QStringLiteral("running")).toBool();
            const QString address = event.value(QStringLiteral("comfyAddress")).toString();
            if (running && nativeBackend->canvasDestination() && !address.isEmpty()) {
                canvasHost.setAddress(address);
                canvasHost.setRunning(true);
            } else {
                canvasHost.setRunning(false);
            }
        });
    if (smokeMode) {
#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
        auto* mockBackend = qobject_cast<MockLauncherBackend*>(backend.get());
        Q_ASSERT(mockBackend != nullptr);
        return runSmoke(adapter, *mockBackend, root, argc, argv);
#else
        qCritical() << "This build was configured with BUILD_TESTING=OFF";
        return 3;
#endif
    }

    return app.exec();
}
