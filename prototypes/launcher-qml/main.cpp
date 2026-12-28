#include "MockLauncher.hpp"

#include <QEventLoop>
#include <QGuiApplication>
#include <QMetaObject>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTimer>
#include <QVariant>

namespace {

constexpr auto kModuleUri = "LauncherPrototype";

int runSmokeChecks(QObject *root, MockLauncher &launcher)
{
    if (root == nullptr) {
        qCritical() << "Smoke check failed: QML root was not created";
        return 1;
    }

    if (qobject_cast<QQuickWindow *>(root) == nullptr) {
        qCritical() << "Smoke check failed: root object is not a Qt Quick window";
        return 2;
    }

    const auto rootName = root->objectName();
    if (rootName != QStringLiteral("launcherQmlPrototype")) {
        qCritical() << "Smoke check failed: unexpected root objectName" << rootName;
        return 3;
    }

    if (root->property("adapter").value<MockLauncher *>() != &launcher) {
        qCritical() << "Smoke check failed: injected adapter is not the owned MockLauncher";
        return 4;
    }

    const auto click = [root](const char *objectName) {
        auto *button = root->findChild<QObject *>(QString::fromLatin1(objectName));
        if (button == nullptr || !QMetaObject::invokeMethod(button, "click", Qt::DirectConnection)) {
            qCritical() << "Smoke check failed: could not click QML control" << objectName;
            return false;
        }
        return true;
    };
    const auto waitForState = [&launcher](MockLauncher::State expectedState) {
        if (launcher.state() == expectedState)
            return true;

        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&launcher, &MockLauncher::stateChanged, &loop, [&] {
            if (launcher.state() == expectedState)
                loop.quit();
        });
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(6000);
        loop.exec();
        return launcher.state() == expectedState;
    };

    if (!click("startButton"))
        return 10;
    if (launcher.state() != MockLauncher::Starting) {
        qCritical() << "Smoke check failed: start button did not enter Starting";
        return 11;
    }
    if (!click("stopButton"))
        return 12;
    if (!waitForState(MockLauncher::Idle)) {
        qCritical() << "Smoke check failed: stopping during startup did not return to idle";
        return 13;
    }

    if (!click("startButton"))
        return 20;
    if (!waitForState(MockLauncher::Running)) {
        qCritical() << "Smoke check failed: normal start did not reach Running";
        return 21;
    }
    if (launcher.progress() != 100) {
        qCritical() << "Smoke check failed: ready progress did not reach 100 percent";
        return 24;
    }
    if (!click("stopButton"))
        return 22;
    if (!waitForState(MockLauncher::Idle)) {
        qCritical() << "Smoke check failed: normal start/stop did not complete";
        return 23;
    }

    if (!click("failNextStartButton"))
        return 30;
    if (!waitForState(MockLauncher::Failed) || launcher.errorText().isEmpty()) {
        qCritical() << "Smoke check failed: simulated launch failure was not shown";
        return 31;
    }
    auto *errorBanner = root->findChild<QObject *>(QStringLiteral("errorBanner"));
    if (errorBanner == nullptr || !errorBanner->property("visible").toBool()) {
        qCritical() << "Smoke check failed: failure banner is not visible";
        return 32;
    }

    if (!click("startButton"))
        return 40;
    if (!waitForState(MockLauncher::Running)) {
        qCritical() << "Smoke check failed: retry after failure did not reach Running";
        return 41;
    }
    if (!click("stopButton"))
        return 42;
    if (!waitForState(MockLauncher::Idle)) {
        qCritical() << "Smoke check failed: retry after failure did not complete";
        return 43;
    }

    auto *navigation = root->findChild<QObject *>(QStringLiteral("navigationRail"));
    if (navigation == nullptr
        || !QMetaObject::invokeMethod(navigation, "navigate", Qt::DirectConnection,
                                      Q_ARG(QString, QStringLiteral("logs")))) {
        qCritical() << "Smoke check failed: could not navigate to the log page";
        return 50;
    }
    if (root->property("currentPage").toString() != QStringLiteral("logs")) {
        qCritical() << "Smoke check failed: log navigation did not change pages";
        return 51;
    }
    auto *logsList = root->findChild<QObject *>(QStringLiteral("logsList"));
    if (logsList == nullptr || logsList->property("count").toInt() < 7) {
        qCritical() << "Smoke check failed: log page did not display the recorded actions";
        return 54;
    }
    if (!QMetaObject::invokeMethod(navigation, "navigate", Qt::DirectConnection,
                                   Q_ARG(QString, QStringLiteral("settings")))) {
        qCritical() << "Smoke check failed: could not navigate to settings";
        return 52;
    }
    if (root->property("currentPage").toString() != QStringLiteral("settings")) {
        qCritical() << "Smoke check failed: QML navigation did not change pages";
        return 53;
    }

    auto *themeToggle = root->findChild<QObject *>(QStringLiteral("settingsThemeToggle"));
    const auto oldThemeLabel = themeToggle == nullptr
        ? QVariant{}
        : themeToggle->property("text");
    if (themeToggle == nullptr || !click("settingsThemeToggle")
        || themeToggle->property("text") == oldThemeLabel) {
        qCritical() << "Smoke check failed: QML theme toggle did not change its label";
        return 60;
    }

    return 0;
}

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);

    MockLauncher launcher;
    QQmlApplicationEngine engine;
    engine.setInitialProperties({
        {QStringLiteral("adapter"), QVariant::fromValue(&launcher)},
    });
    engine.loadFromModule(kModuleUri, "Main");

    if (engine.rootObjects().isEmpty()) {
        qCritical() << "QML engine failed to create the Main root object";
        return 1;
    }

    auto *root = engine.rootObjects().constFirst();
    if (app.arguments().contains(QStringLiteral("--smoke")))
        return runSmokeChecks(root, launcher);

    return app.exec();
}
