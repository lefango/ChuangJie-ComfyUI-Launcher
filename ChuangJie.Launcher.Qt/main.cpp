#include "LauncherAdapter.hpp"
#include "LauncherLocalStore.hpp"
#include "LauncherMediaBridge.hpp"
#include "NativeLauncherBackend.hpp"
#include "cj/native/launcher_paths.hpp"
#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
#include "MockLauncherBackend.hpp"
#endif
#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
#include "tests/LauncherSmoke.hpp"
#endif
#include "../prototypes/launcher-canvas/CanvasHost.hpp"

#include <QByteArray>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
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
        if (argument == QStringLiteral("--smoke") || argument == QStringLiteral("--demo-failure")
            || argument == QStringLiteral("--mock"))
            continue;
        if (argument == QStringLiteral("--data-root")) {
            if (index + 1 < argc) ++index;
            continue;
        }
        if (argument.startsWith(QStringLiteral("--data-root=")))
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
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QGuiApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    bool smokeMode = false;
    bool mockMode = false;
#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
    smokeMode = arguments.contains(QStringLiteral("--smoke"));
    const bool demoFailure = arguments.contains(QStringLiteral("--demo-failure"));
    mockMode = arguments.contains(QStringLiteral("--mock")) || smokeMode || demoFailure;
#else
    if (arguments.contains(QStringLiteral("--smoke")) || arguments.contains(QStringLiteral("--mock"))
        || arguments.contains(QStringLiteral("--demo-failure"))) {
        qCritical() << "This production build does not include mock or smoke test modes.";
        return 2;
    }
#endif
    const bool renderCheck = arguments.contains(QStringLiteral("--render-check"))
        || arguments.indexOf(QStringLiteral("--render-check=")) >= 0;
    const bool skipLauncherUpdateOnce = arguments.contains(QStringLiteral("--skip-launcher-update-once"));
    QString dataRootOverride;
    for (qsizetype index = 1; index < arguments.size(); ++index) {
        const QString argument = arguments.at(index);
        if (argument == QStringLiteral("--data-root")) {
            if (index + 1 >= arguments.size()
                || arguments.at(index + 1).trimmed().isEmpty()
                || arguments.at(index + 1).startsWith(QStringLiteral("--"))) {
                qCritical() << "--data-root requires a non-empty directory argument";
                return 2;
            }
            dataRootOverride = arguments.at(index + 1);
            ++index;
        } else if (argument.startsWith(QStringLiteral("--data-root="))) {
            dataRootOverride = argument.mid(QStringLiteral("--data-root=").size());
            if (dataRootOverride.trimmed().isEmpty()) {
                qCritical() << "--data-root requires a non-empty directory argument";
                return 2;
            }
        }
    }
    std::unique_ptr<QTemporaryDir> temporaryDataRoot;
    if (dataRootOverride.isEmpty() && (smokeMode || renderCheck)) {
        temporaryDataRoot = std::make_unique<QTemporaryDir>(
            QDir::tempPath() + QStringLiteral("/ChuangJieLauncher-XXXXXX"));
        if (!temporaryDataRoot->isValid()) {
            qCritical() << "Could not create an isolated smoke data directory";
            return 2;
        }
        dataRootOverride = temporaryDataRoot->path();
    }
    const cj::native::RoutePaths paths =
        cj::native::resolveLauncherPaths(QCoreApplication::applicationDirPath(), dataRootOverride);
    const QString& dataRoot = paths.dataRoot;

    std::unique_ptr<LauncherBackend> backend;
    NativeLauncherBackend* nativeBackend = nullptr;
#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
    if (mockMode) {
        backend = std::make_unique<MockLauncherBackend>(smokeMode || demoFailure);
    } else {
#endif
        auto productionBackend = std::make_unique<NativeLauncherBackend>(paths, skipLauncherUpdateOnce);
        nativeBackend = productionBackend.get();
        backend = std::move(productionBackend);
#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
    }
#endif
    LauncherLocalStore localStore(dataRoot);
    LauncherMediaBridge mediaBridge(paths.installationRoot, paths.imageLibraryRoot);
    LauncherAdapter adapter(*backend, &localStore, &mediaBridge);
    CanvasHost canvasHost(QUrl(QStringLiteral("http://127.0.0.1:8188/")),
                          QDir(dataRoot).filePath(QStringLiteral("webview2")), false);
    QQmlApplicationEngine engine;
    engine.setInitialProperties({
        {QStringLiteral("adapter"), QVariant::fromValue(&adapter)},
        {QStringLiteral("canvasHostObject"), QVariant::fromValue<QObject*>(mockMode ? nullptr : &canvasHost)},
    });
    engine.loadFromModule(kModuleUri, "Main");

    if (engine.rootObjects().isEmpty()) {
        qCritical() << "QML engine failed to create the launcher window";
        return 1;
    }

    QObject* root = engine.rootObjects().constFirst();
    auto* window = qobject_cast<QQuickWindow*>(root);
    if (window == nullptr) {
        qCritical() << "QML root object is not a Qt Quick window:" << root->metaObject()->className();
        return 2;
    }
    const QIcon launcherIcon(QStringLiteral("qrc:/qt/qml/ChuangJie/Launcher/launcher.png"));
    if (!launcherIcon.isNull()) window->setIcon(launcherIcon);
    QObject::connect(&adapter, &LauncherAdapter::windowActionRequested, window,
        [window](const QString& action) {
            if (action == QStringLiteral("minimize")) window->showMinimized();
            else if (action == QStringLiteral("maximize"))
                window->visibility() == QWindow::Maximized
                    ? window->showNormal()
                    : window->showMaximized();
            else if (action == QStringLiteral("drag")) window->startSystemMove();
        });

    adapter.initialize();
    QObject::connect(&adapter, &LauncherAdapter::eventReceived, &canvasHost,
        [nativeBackend, &canvasHost, lastAddress = QString(), canvasRunning = false]
        (const QVariantMap& event) mutable {
            if (nativeBackend == nullptr) return;
            const QString type = event.value(QStringLiteral("type")).toString();
            if (type == QStringLiteral("snapshot")) {
                const QVariantMap state = event.value(QStringLiteral("state")).toMap();
                if (!state.value(QStringLiteral("running")).toBool()) {
                    canvasHost.setRunning(false);
                    canvasRunning = false;
                }
                return;
            }
            if (type != QStringLiteral("status")) return;
            const bool running = event.value(QStringLiteral("running")).toBool();
            const QString address = event.value(QStringLiteral("comfyAddress")).toString();
            if (!running) {
                if (canvasRunning)
                    canvasHost.setRunning(false);
                canvasRunning = false;
                lastAddress.clear();
            } else if (!address.isEmpty() && (!canvasRunning || address != lastAddress)) {
                canvasHost.setAddress(address);
                canvasHost.setRunning(true);
                canvasRunning = true;
                lastAddress = address;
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
