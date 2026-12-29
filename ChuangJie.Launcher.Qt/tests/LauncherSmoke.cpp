#include "LauncherSmoke.hpp"

#include "../LauncherAdapter.hpp"
#include "../MockLauncherBackend.hpp"

#include <QMetaObject>
#include <QFile>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QVariantMap>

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
        {QStringLiteral("profileId"), m_adapter.currentProfileId()},
        {QStringLiteral("environmentId"), m_adapter.currentProfileId()},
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
}

void LauncherSmoke::testFailureRetryStopAndNavigation()
{
    auto* startButton = m_root->findChild<QObject*>(QStringLiteral("startButton"));
    QVERIFY(startButton != nullptr);
    mouseClickCenter(startButton);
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

    auto* stopButton = m_root->findChild<QObject*>(QStringLiteral("stopButton"));
    QVERIFY(stopButton != nullptr);
    QVERIFY(QMetaObject::invokeMethod(stopButton, "click", Qt::DirectConnection));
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
    mouseClickCenter(cancelButton);
    QTRY_COMPARE_WITH_TIMEOUT(m_adapter.launchState(), QStringLiteral("Stopped"), 3000);
    QVERIFY(m_adapter.progress().isEmpty());
    QVERIFY(modelLines(m_adapter.logs()).join(QLatin1Char('\n')).contains(QStringLiteral("启动任务已取消")));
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
