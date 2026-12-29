#include "LauncherAdapter.hpp"
#include "MockLauncherBackend.hpp"
#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
#include "tests/LauncherSmoke.hpp"
#endif

#include <QByteArray>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
#include <QTest>
#endif
#include <QVariant>
#include <QVector>

namespace {

constexpr auto kModuleUri = "ChuangJie.Launcher";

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
    QGuiApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    const bool smokeMode = arguments.contains(QStringLiteral("--smoke"));
    const bool demoFailure = arguments.contains(QStringLiteral("--demo-failure"));

    MockLauncherBackend backend(smokeMode || demoFailure);
    LauncherAdapter adapter(backend);
    QQmlApplicationEngine engine;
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
    if (smokeMode) {
#if defined(CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
        return runSmoke(adapter, backend, root, argc, argv);
#else
        qCritical() << "This build was configured with BUILD_TESTING=OFF";
        return 3;
#endif
    }

    return app.exec();
}
