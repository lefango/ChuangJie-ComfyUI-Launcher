#pragma once

#include <QObject>

class LauncherAdapter;
class MockLauncherBackend;

class LauncherSmoke final : public QObject
{
    Q_OBJECT

public:
    LauncherSmoke(QObject* root, LauncherAdapter& adapter, MockLauncherBackend& backend);

private slots:
    void testCommandAndEventBoundaries();
    void testFailureRetryStopAndNavigation();
    void testMaterialImagePreparationAndDrop();
    void testShutdownFromFailedState();
    void testCloseWhileStarting();
    void testQmlObjectStatePersistence();
    void testNativeLegacyLightThemeFallback();
    void testNativeFixtureTailLogsAndRelease();

private:
    QObject* m_root;
    LauncherAdapter& m_adapter;
    MockLauncherBackend& m_backend;
};
