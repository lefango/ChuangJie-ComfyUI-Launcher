#include "LauncherSmoke.hpp"

#include "../LauncherAdapter.hpp"
#include "../LauncherLocalStore.hpp"
#include "../MockLauncherBackend.hpp"
#include "../NativeLauncherBackend.hpp"
#include "cj/native/launcher_paths.hpp"

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QImage>
#include <QJSEngine>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QMimeData>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>

namespace {

void mouseClickCenter(QObject* object)
{
    auto* item = qobject_cast<QQuickItem*>(object);
    Q_ASSERT(item != nullptr);
    auto* window = item->window();
    Q_ASSERT(window != nullptr);
    const QPointF center(item->width() / 2.0, item->height() / 2.0);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, item->mapToScene(center).toPoint());
}

QStringList modelLines(const QAbstractItemModel* model)
{
    QStringList lines;
    for (int row = 0; row < model->rowCount(); ++row)
        lines.append(model->data(model->index(row, 0), Qt::DisplayRole).toString());
    return lines;
}

QQuickItem* findVisualItem(QQuickItem* parent, const QString& objectName)
{
    if (parent == nullptr)
        return nullptr;
    if (parent->objectName() == objectName)
        return parent;
    for (QQuickItem* child : parent->childItems()) {
        if (QQuickItem* found = findVisualItem(child, objectName))
            return found;
    }
    return nullptr;
}

QObject* findControl(QObject* root, const QString& objectName)
{
    if (QObject* object = root->findChild<QObject*>(objectName))
        return object;
    auto* window = qobject_cast<QQuickWindow*>(root);
    return window == nullptr ? nullptr : findVisualItem(window->contentItem(), objectName);
}

} // namespace

LauncherSmoke::LauncherSmoke(QObject* root, LauncherAdapter& adapter, MockLauncherBackend& backend)
    : m_root(root), m_adapter(adapter), m_backend(backend)
{
}

void LauncherSmoke::testCommandAndEventBoundaries()
{
    QVERIFY(m_root != nullptr);
    QCOMPARE(m_root->objectName(), QStringLiteral("launcherWindow"));
    QCOMPARE(m_adapter.backendLabel(), QStringLiteral("模拟后端"));
    QCOMPARE(m_adapter.currentProfileId(), QStringLiteral("mock-profile"));
    QObject* dashboard = findControl(m_root, QStringLiteral("dashboardPage"));
    QVERIFY(dashboard);
    const QVariant profileList = dashboard->property("profiles");
    const QVariantList visibleProfiles = profileList.metaType() == QMetaType::fromType<QJSValue>()
        ? profileList.value<QJSValue>().toVariant().toList() : profileList.toList();
    QCOMPARE(visibleProfiles, m_adapter.snapshot().value(QStringLiteral("profiles")).toList());
    QVERIFY(!visibleProfiles.isEmpty());

    QCOMPARE(m_adapter.snapshot().value(QStringLiteral("appVersion")).toString(),
             QStringLiteral(CJ_LAUNCHER_VERSION));
    QVERIFY(!m_adapter.sendCommand(QStringLiteral("localAi.chat")));
    QVERIFY(!m_adapter.sendCommand(QStringLiteral("launcher.start"), {
        {QStringLiteral("profileId"), QStringLiteral("stale-profile")},
    }));
    QVERIFY(!m_adapter.submitFiles(QStringLiteral("launcher.start"), {}, {}));

    QTemporaryDir fixtureDirectory;
    QVERIFY(fixtureDirectory.isValid());
    QFile modelFile(fixtureDirectory.filePath(QStringLiteral("fixture.safetensors")));
    QVERIFY(modelFile.open(QIODevice::WriteOnly));
    QCOMPARE(modelFile.write("fixture"), qint64(7));
    modelFile.close();
    const QVariantMap filePayload{
        {QStringLiteral("environmentId"), m_adapter.currentProfileId()},
        {QStringLiteral("profileId"), m_adapter.currentProfileId()},
        {QStringLiteral("scope"), QStringLiteral("lora")},
        {QStringLiteral("category"), QStringLiteral("test")},
        {QStringLiteral("expectedIdentity"), QVariantMap{}},
    };
    QVERIFY(m_adapter.submitFiles(QStringLiteral("models.move"), filePayload, {
        QUrl::fromLocalFile(modelFile.fileName()),
    }));
    QVERIFY(!m_adapter.submitFiles(QStringLiteral("models.move"), filePayload, {
        QUrl(QStringLiteral("https://example.invalid/fixture.safetensors")),
    }));

    m_adapter.replayEvent({
        {QStringLiteral("type"), QStringLiteral("progress")},
        {QStringLiteral("operation"), QStringLiteral("operation-current")},
        {QStringLiteral("detail"), QStringLiteral("正在测试进度")},
        {QStringLiteral("percent"), 41},
        {QStringLiteral("cancellable"), true},
    });
    QCOMPARE(m_adapter.progress().value(QStringLiteral("percent")).toInt(), 41);
    QVERIFY(m_adapter.canCancel());

    m_adapter.replayEvent({
        {QStringLiteral("type"), QStringLiteral("progressDone")},
        {QStringLiteral("operation"), QStringLiteral("operation-stale")},
    });
    QCOMPARE(m_adapter.progress().value(QStringLiteral("operation")).toString(), QStringLiteral("operation-current"));

    m_adapter.replayEvent({
        {QStringLiteral("type"), QStringLiteral("progressDone")},
        {QStringLiteral("operation"), QStringLiteral("operation-current")},
    });
    QVERIFY(m_adapter.progress().isEmpty());
    QVERIFY(!m_adapter.canCancel());

    QSignalSpy themeEvents(&m_adapter, &LauncherAdapter::eventReceived);
    QVERIFY(!m_adapter.sendCommand(QStringLiteral("settings.setTheme"),
                                   {{QStringLiteral("theme"), QStringLiteral("light")}}));
    QVERIFY(!themeEvents.isEmpty());
    const QVariantMap rejectedTheme = themeEvents.constLast().constFirst().toMap();
    QCOMPARE(rejectedTheme.value(QStringLiteral("type")).toString(), QStringLiteral("toast"));
    QCOMPARE(rejectedTheme.value(QStringLiteral("code")).toString(), QStringLiteral("invalid_payload"));
    QCOMPARE(m_adapter.theme(), QStringLiteral("gold"));

    QVERIFY(m_adapter.sendCommand(QStringLiteral("settings.setTheme"),
                                  {{QStringLiteral("theme"), QStringLiteral("aurora")}}));
    QTRY_COMPARE_WITH_TIMEOUT(m_adapter.theme(), QStringLiteral("aurora"), 2000);

    m_adapter.replayEvent({
        {QStringLiteral("type"), QStringLiteral("snapshot")},
        {QStringLiteral("state"), QVariantMap{{QStringLiteral("theme"), QStringLiteral("Light")}}},
    });
    QCOMPARE(m_adapter.theme(), QStringLiteral("gold"));
    QCOMPARE(m_adapter.snapshot().value(QStringLiteral("theme")).toString(), QStringLiteral("gold"));
    QVERIFY(m_adapter.sendCommand(QStringLiteral("settings.setTheme"),
                                  {{QStringLiteral("theme"), QStringLiteral("gold")}}));
    QTRY_COMPARE_WITH_TIMEOUT(m_adapter.theme(), QStringLiteral("gold"), 2000);
}

void LauncherSmoke::testFailureRetryStopAndNavigation()
{
    auto* startButton = m_root->findChild<QObject*>(QStringLiteral("startButton"));
    QVERIFY(startButton != nullptr);
    QVERIFY(QMetaObject::invokeMethod(startButton, "click", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(m_adapter.launchState(), QStringLiteral("Failed"), 6000);
    QVERIFY(!m_adapter.errorText().isEmpty());
    auto* errorBanner = m_root->findChild<QObject*>(QStringLiteral("errorBanner"));
    QVERIFY(errorBanner != nullptr);
    QVERIFY(errorBanner->property("visible").toBool());
    QVERIFY(m_adapter.progress().isEmpty());
    QVERIFY(m_adapter.logs()->rowCount() >= 3);

    QVERIFY(QMetaObject::invokeMethod(startButton, "click", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(m_adapter.launchState(), QStringLiteral("Running"), 6000);
    QVERIFY(m_adapter.running());
    QVERIFY(m_adapter.progress().isEmpty());
    QVERIFY(!m_adapter.comfyAddress().isEmpty());

    // The visible dashboard button switches to stop while the service is
    // running, matching the original launcher interaction.
    QVERIFY(QMetaObject::invokeMethod(startButton, "click", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(m_adapter.launchState(), QStringLiteral("Stopped"), 3000);
    QVERIFY(!m_adapter.running());

    auto* logsButton = findControl(m_root, QStringLiteral("navlogs"));
    auto* settingsButton = findControl(m_root, QStringLiteral("navsettings"));
    auto* dashboardButton = findControl(m_root, QStringLiteral("navdashboard"));
    QVERIFY(logsButton != nullptr);
    QVERIFY(settingsButton != nullptr);
    QVERIFY(dashboardButton != nullptr);
    QVERIFY(QMetaObject::invokeMethod(logsButton, "click", Qt::DirectConnection));
    QCOMPARE(m_root->property("currentPage").toString(), QStringLiteral("logs"));
    QVERIFY(QMetaObject::invokeMethod(settingsButton, "click", Qt::DirectConnection));
    QCOMPARE(m_root->property("currentPage").toString(), QStringLiteral("settings"));
    QVERIFY(m_adapter.logs()->rowCount() >= 7);

    QVERIFY(QMetaObject::invokeMethod(dashboardButton, "click", Qt::DirectConnection));
    QCOMPARE(m_root->property("currentPage").toString(), QStringLiteral("dashboard"));
    QVERIFY(QMetaObject::invokeMethod(startButton, "click", Qt::DirectConnection));
    QTRY_VERIFY_WITH_TIMEOUT(m_adapter.canCancel(), 1000);
    QCOMPARE(m_adapter.progress().value(QStringLiteral("operation")).toString(), QStringLiteral("initialization"));
    auto* cancelButton = findControl(m_root, QStringLiteral("cancelButton"));
    QVERIFY(cancelButton != nullptr);
    QVERIFY(QMetaObject::invokeMethod(cancelButton, "click", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(m_adapter.launchState(), QStringLiteral("Stopped"), 3000);
    QVERIFY(m_adapter.progress().isEmpty());
    QVERIFY(modelLines(m_adapter.logs()).join(QLatin1Char('\n')).contains(QStringLiteral("启动任务已取消")));
}

void LauncherSmoke::testMaterialImagePreparationAndDrop()
{
    QTemporaryDir fixture;
    QVERIFY(fixture.isValid());
    const QString fileName = QStringLiteral("素材 测试.png");
    const QString path = fixture.filePath(fileName);
    QImage image(640, 320, QImage::Format_ARGB32);
    image.fill(QColor(10, 80, 150, 190));
    QVERIFY(image.save(path, "PNG"));
    QFile source(path);
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QString dataUrl = QStringLiteral("data:image/png;base64,")
        + QString::fromLatin1(source.readAll().toBase64());
    source.close();

    auto* media = m_adapter.mediaBridge();
    QVERIFY(media != nullptr);
    const QUrl url = QUrl::fromLocalFile(path);
    const QVariantMap imageResult = media->prepareMaterialImage(url);
    QVERIFY2(!imageResult.contains(QStringLiteral("error")),
             qPrintable(imageResult.value(QStringLiteral("error")).toString()));
    QCOMPARE(imageResult.value(QStringLiteral("name")).toString(), fileName);
    QCOMPARE(imageResult.value(QStringLiteral("dataUrl")).toString(), dataUrl);
    QVERIFY(media->prepareMaterialImage(QUrl(QStringLiteral("https://example.invalid/test.png")))
                .contains(QStringLiteral("error")));
    QFile invalid(fixture.filePath(QStringLiteral("not-an-image.png")));
    QVERIFY(invalid.open(QIODevice::WriteOnly));
    QCOMPARE(invalid.write("plain text"), qint64(10));
    invalid.close();
    QVERIFY(media->prepareMaterialImage(QUrl::fromLocalFile(invalid.fileName()))
                .contains(QStringLiteral("error")));

    const auto paths = cj::native::resolveLauncherPaths(
        QCoreApplication::applicationDirPath(), fixture.filePath(QStringLiteral("data")));
    NativeLauncherBackend backend(paths, true);
    QVERIFY2(backend.ready(), qPrintable(backend.startupError()));
    LauncherLocalStore store(paths.dataRoot);
    LauncherMediaBridge bridge(paths.installationRoot, paths.imageLibraryRoot);
    LauncherAdapter adapter(backend, &store, &bridge);
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{QStringLiteral("adapter"), QVariant::fromValue(&adapter)}});
    engine.loadFromModule("ChuangJie.Launcher", "Main");
    QVERIFY(!engine.rootObjects().isEmpty());
    QObject* root = engine.rootObjects().constFirst();
    adapter.initialize();
    QVERIFY(QMetaObject::invokeMethod(root, "navigateTo", Qt::DirectConnection,
                                     Q_ARG(QVariant, QStringLiteral("materials"))));
    auto* window = qobject_cast<QQuickWindow*>(root);
    QVERIFY(window != nullptr);
    auto* page = qobject_cast<QQuickItem*>(findControl(root, QStringLiteral("materialsPage")));
    QVERIFY(page != nullptr);
    QTRY_VERIFY(page->isVisible() && page->width() > 0 && page->height() > 0);
    QTRY_VERIFY(page->property("ready").toBool());
    const QPointF position = page->mapToScene(QPointF(page->width() / 2, page->height() / 2));
    QMimeData mimeData;
    mimeData.setUrls({url});
    QDragEnterEvent enter(position, Qt::CopyAction, &mimeData, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(position, Qt::CopyAction, &mimeData, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &drop);
    QVERIFY(drop.isAccepted());
    QObject* editor = findControl(root, QStringLiteral("materialEditorDialog"));
    QVERIFY(editor != nullptr);
    QTRY_VERIFY(editor->property("visible").toBool());
    QTRY_COMPARE(page->property("activeMaterialDraftCover").toString(), dataUrl);
    QObject* preview = findControl(root, QStringLiteral("materialImagePreview"));
    QVERIFY(preview != nullptr);
    QTRY_VERIFY(preview->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(editor, "close", Qt::DirectConnection));
    QVERIFY(QMetaObject::invokeMethod(root, "navigateTo", Qt::DirectConnection,
                                     Q_ARG(QVariant, QStringLiteral("home"))));
    backend.requestShutdown();
}

void LauncherSmoke::testShutdownFromFailedState()
{
    MockLauncherBackend backend(true);
    LauncherAdapter adapter(backend);
    adapter.initialize();
    QVERIFY(adapter.sendCommand(QStringLiteral("launcher.start"), {
        {QStringLiteral("profileId"), adapter.currentProfileId()},
    }));
    QTRY_COMPARE_WITH_TIMEOUT(adapter.launchState(), QStringLiteral("Failed"), 6000);

    adapter.requestShutdown();
    QVERIFY(adapter.closing());
    QTRY_VERIFY_WITH_TIMEOUT(adapter.shutdownComplete(), 2000);
    QVERIFY(!adapter.sendCommand(QStringLiteral("launcher.start")));
}

void LauncherSmoke::testCloseWhileStarting()
{
    QVERIFY(m_adapter.sendCommand(QStringLiteral("launcher.start"), {
        {QStringLiteral("profileId"), m_adapter.currentProfileId()},
    }));
    QTRY_COMPARE_WITH_TIMEOUT(m_adapter.launchState(), QStringLiteral("Starting"), 1000);

    auto* window = qobject_cast<QQuickWindow*>(m_root);
    QVERIFY(window != nullptr);
    window->close();
    QVERIFY(m_adapter.closing());
    QVERIFY(!m_adapter.sendCommand(QStringLiteral("launcher.stop")));
    QTRY_VERIFY_WITH_TIMEOUT(m_adapter.shutdownComplete(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 1000);
}

void LauncherSmoke::testQmlObjectStatePersistence()
{
    QTemporaryDir dataRoot;
    QVERIFY(dataRoot.isValid());
    const QString key = QStringLiteral("chuangjie.window.geometry.v1");
    const QVariantMap expected{
        {QStringLiteral("width"), 1040},
        {QStringLiteral("height"), 680},
        {QStringLiteral("maximized"), false},
    };

    LauncherLocalStore store(dataRoot.path());
    QJSEngine engine;
    QJSEngine::setObjectOwnership(&store, QJSEngine::CppOwnership);
    engine.globalObject().setProperty(QStringLiteral("store"), engine.newQObject(&store));
    const QJSValue result = engine.evaluate(QStringLiteral(
        "store.write('chuangjie.window.geometry.v1', {width: 1040, height: 680, maximized: false})"));
    QVERIFY2(!result.isError(), qPrintable(result.toString()));
    QVERIFY2(result.toBool(), qPrintable(store.error()));

    LauncherLocalStore restarted(dataRoot.path());
    QCOMPARE(restarted.read(key).toMap(), expected);
}

void LauncherSmoke::testNativeLegacyLightThemeFallback()
{
    QTemporaryDir dataRoot;
    QVERIFY(dataRoot.isValid());
    const QString settingsPath = QDir(dataRoot.path()).filePath(QStringLiteral("settings.json"));
    const QJsonObject settings{
        {QStringLiteral("SchemaVersion"), 1},
        {QStringLiteral("Theme"), QStringLiteral("Light")},
    };
    QFile settingsFile(settingsPath);
    QVERIFY(settingsFile.open(QIODevice::WriteOnly));
    settingsFile.write(QJsonDocument(settings).toJson());
    settingsFile.close();

    QList<QVariantMap> events;
    const auto paths = cj::native::resolveLauncherPaths(
        QCoreApplication::applicationDirPath(), dataRoot.path());
    NativeLauncherBackend backend(paths, true);
    QVERIFY2(backend.ready(), qPrintable(backend.startupError()));
    QObject::connect(&backend, &LauncherBackend::eventReceived, &backend,
                     [&events](const QVariantMap& event) { events.append(event); });
    backend.requestSnapshot();
    QTRY_VERIFY_WITH_TIMEOUT(!events.isEmpty(), 3000);
    QCOMPARE(events.constLast().value(QStringLiteral("type")).toString(), QStringLiteral("snapshot"));
    QCOMPARE(events.constLast().value(QStringLiteral("state")).toMap()
                 .value(QStringLiteral("theme")).toString(),
             QStringLiteral("gold"));
    QCOMPARE(events.constLast().value(QStringLiteral("state")).toMap()
                 .value(QStringLiteral("appVersion")).toString(),
             QStringLiteral(CJ_LAUNCHER_VERSION));

    events.clear();
    backend.execute(QStringLiteral("settings.setTheme"), {{QStringLiteral("theme"), QStringLiteral("light")}});
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(events.cbegin(), events.cend(),
        [](const QVariantMap& event) {
            return event.value(QStringLiteral("type")).toString() == QStringLiteral("settingRejected")
                && event.value(QStringLiteral("code")).toString() == QStringLiteral("invalid_payload");
        }), 2000);
    QVERIFY(settingsFile.open(QIODevice::ReadOnly));
    QCOMPARE(QJsonDocument::fromJson(settingsFile.readAll()).object()
                 .value(QStringLiteral("Theme")).toString(),
             QStringLiteral("Light"));
    settingsFile.close();
}

void LauncherSmoke::testNativeFixtureTailLogsAndRelease()
{
    const QString fixture = QFINDTESTDATA(QStringLiteral("fixtures/fake_comfy.py"));
    QVERIFY2(!fixture.isEmpty(), "fake ComfyUI fixture was not found");
    const QString python = QStandardPaths::findExecutable(QStringLiteral("python.exe"));
    if (python.isEmpty())
        QSKIP("python.exe is required for the native fixture test");

    QTemporaryDir dataRoot;
    QVERIFY(dataRoot.isValid());
    const QString comfyPath = QDir(dataRoot.path()).filePath(QStringLiteral("comfy"));
    QVERIFY(QDir().mkpath(comfyPath));
    const QString mainScript = QDir(comfyPath).filePath(QStringLiteral("main.py"));
    QVERIFY(QFile::copy(fixture, mainScript));

    QTcpServer portProbe;
    QVERIFY(portProbe.listen(QHostAddress::LocalHost, 0));
    const int port = portProbe.serverPort();
    portProbe.close();

    const QJsonObject profile{
        {QStringLiteral("Id"), QStringLiteral("fixture-profile")},
        {QStringLiteral("Name"), QStringLiteral("Fixture")},
        {QStringLiteral("RootPath"), comfyPath},
        {QStringLiteral("ComfyPath"), comfyPath},
        {QStringLiteral("PythonPath"), python},
        {QStringLiteral("GitPath"), QStringLiteral("git")},
        {QStringLiteral("Launch"), QJsonObject{
            {QStringLiteral("Host"), QStringLiteral("127.0.0.1")},
            {QStringLiteral("Port"), port},
        }},
    };
    const QJsonObject settings{
        {QStringLiteral("SchemaVersion"), 1},
        {QStringLiteral("Profiles"), QJsonArray{profile}},
        {QStringLiteral("ActiveProfileId"), QStringLiteral("fixture-profile")},
        {QStringLiteral("Theme"), QStringLiteral("Gold")},
        {QStringLiteral("AutoOpenBrowser"), false},
        {QStringLiteral("LaunchDestination"), QStringLiteral("canvas")},
    };
    const QString settingsPath = QDir(dataRoot.path()).filePath(QStringLiteral("settings.json"));
    QFile settingsFile(settingsPath);
    QVERIFY(settingsFile.open(QIODevice::WriteOnly));
    settingsFile.write(QJsonDocument(settings).toJson());
    settingsFile.close();

    QList<QVariantMap> events;
    bool shutdownComplete = false;
    const auto paths = cj::native::resolveLauncherPaths(
        QCoreApplication::applicationDirPath(), dataRoot.path());
    NativeLauncherBackend backend(paths, true);
    QVERIFY2(backend.ready(), qPrintable(backend.startupError()));
    QObject::connect(&backend, &LauncherBackend::eventReceived, &backend,
                     [&events](const QVariantMap& event) { events.append(event); });
    QObject::connect(&backend, &LauncherBackend::shutdownComplete, &backend,
                     [&shutdownComplete] { shutdownComplete = true; });
    backend.requestSnapshot();
    QTRY_VERIFY_WITH_TIMEOUT(!events.isEmpty(), 3000);
    QCOMPARE(events.constLast().value(QStringLiteral("type")).toString(), QStringLiteral("snapshot"));
    QCOMPARE(events.constLast().value(QStringLiteral("state")).toMap()
                 .value(QStringLiteral("currentProfileId")).toString(),
             QStringLiteral("fixture-profile"));

    backend.execute(QStringLiteral("settings.setTheme"), {{QStringLiteral("theme"), QStringLiteral("aurora")}});
    QVERIFY(settingsFile.open(QIODevice::ReadOnly));
    QCOMPARE(QJsonDocument::fromJson(settingsFile.readAll()).object()
                 .value(QStringLiteral("Theme")).toString(),
             QStringLiteral("Aurora"));
    settingsFile.close();

    events.clear();
    backend.execute(QStringLiteral("launcher.start"), {});
    auto hasStatus = [&events](const QString& state) {
        for (const QVariantMap& event : events) {
            if (event.value(QStringLiteral("type")).toString() == QStringLiteral("status")
                && event.value(QStringLiteral("launchState")).toString() == state)
                return true;
        }
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(hasStatus(QStringLiteral("Running")), 15000);
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(events.cbegin(), events.cend(), [](const QVariantMap& event) {
        return event.value(QStringLiteral("type")).toString() == QStringLiteral("progressDone");
    }), 2000);

    const int themeRequest = events.size();
    backend.execute(QStringLiteral("settings.setTheme"), {{QStringLiteral("theme"), QStringLiteral("nebula")}});
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(events.cbegin() + themeRequest, events.cend(),
        [](const QVariantMap& event) {
            if (event.value(QStringLiteral("type")).toString() != QStringLiteral("snapshot"))
                return false;
            const QVariantMap state = event.value(QStringLiteral("state")).toMap();
            return state.value(QStringLiteral("theme")).toString() == QStringLiteral("nebula")
                && state.value(QStringLiteral("running")).toBool()
                && state.value(QStringLiteral("launchState")).toString() == QStringLiteral("Running");
        }), 2000);

    const int retiredThemeRequest = events.size();
    backend.execute(QStringLiteral("settings.setTheme"), {{QStringLiteral("theme"), QStringLiteral("light")}});
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(events.cbegin() + retiredThemeRequest, events.cend(),
        [](const QVariantMap& event) {
            return event.value(QStringLiteral("type")).toString() == QStringLiteral("settingRejected")
                && event.value(QStringLiteral("code")).toString() == QStringLiteral("invalid_payload");
        }), 2000);
    QVERIFY(settingsFile.open(QIODevice::ReadOnly));
    QCOMPARE(QJsonDocument::fromJson(settingsFile.readAll()).object()
                 .value(QStringLiteral("Theme")).toString(),
             QStringLiteral("Nebula"));
    settingsFile.close();

    backend.execute(QStringLiteral("launcher.stop"), {});
    QTRY_VERIFY_WITH_TIMEOUT(hasStatus(QStringLiteral("Stopped")), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(events.cbegin(), events.cend(), [](const QVariantMap& event) {
        return event.value(QStringLiteral("type")).toString() == QStringLiteral("log")
            && event.value(QStringLiteral("line")).toString().contains(QStringLiteral("fixture-line-259"));
    }), 5000);
    QSet<QString> lines;
    int lastFixtureLogIndex = -1;
    int stoppedIndex = -1;
    bool sawProgress = false;
    for (qsizetype index = 0; index < events.size(); ++index) {
        const QVariantMap& event = events.at(index);
        const QString type = event.value(QStringLiteral("type")).toString();
        if (type == QStringLiteral("progress")
            && event.value(QStringLiteral("operation")).toString() == QStringLiteral("initialization")
            && event.value(QStringLiteral("cancellable")).toBool())
            sawProgress = true;
        if (type == QStringLiteral("log")) {
            const QString line = event.value(QStringLiteral("line")).toString();
            if (line.contains(QStringLiteral("fixture-line-")))
                lines.insert(line);
            if (line.contains(QStringLiteral("fixture-line-259")))
                lastFixtureLogIndex = index;
        }
        if (type == QStringLiteral("status")
            && event.value(QStringLiteral("launchState")).toString() == QStringLiteral("Stopped"))
            stoppedIndex = index;
    }
    QVERIFY(sawProgress);
    QCOMPARE(lines.size(), 260);
    QVERIFY(lastFixtureLogIndex >= 0);
    QVERIFY(stoppedIndex > lastFixtureLogIndex);

    const QDir logDirectory(QDir(dataRoot.path()).filePath(QStringLiteral("logs")));
    QByteArray dailyLogs;
    for (const QString& name : logDirectory.entryList({QStringLiteral("????-??-??.log")}, QDir::Files)) {
        QFile day(logDirectory.filePath(name));
        QVERIFY(day.open(QIODevice::ReadOnly));
        dailyLogs.append(day.readAll());
    }
    QCOMPARE(dailyLogs.count("fixture-line-"), 260);

    LauncherAdapter adapter(backend);
    adapter.initialize();
    QVERIFY(!adapter.sendCommand(QStringLiteral("console.save"), {
        {QStringLiteral("destination"), QStringLiteral("https://example.invalid/console.log")},
    }));
    QFile exported(QDir(dataRoot.path()).filePath(QStringLiteral("导出 日志.log")));
    QVERIFY(adapter.sendCommand(QStringLiteral("console.save"), {
        {QStringLiteral("destination"), QUrl::fromLocalFile(exported.fileName())},
    }));
    QVERIFY(exported.open(QIODevice::ReadOnly));
    QCOMPARE(exported.readAll().count("fixture-line-"), 260);
    QVERIFY(adapter.sendCommand(QStringLiteral("console.clear")));
    QCOMPARE(adapter.logs()->rowCount(), 0);

    backend.requestShutdown();
    QVERIFY(shutdownComplete);
}
