#include <QCommandLineParser>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlApplicationEngine>
#include <QUrl>
#include <QTimer>

int main(int argc, char *argv[])
{
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("LauncherCanvasQtWebEngineCheck"));

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({QStringLiteral("url"), QStringLiteral("Fixture URL"), QStringLiteral("url"),
                      QStringLiteral("http://127.0.0.1:18188/")});
    parser.addOption({QStringLiteral("duration-ms"), QStringLiteral("Run duration in milliseconds"),
                      QStringLiteral("milliseconds"), QStringLiteral("12000")});
    parser.process(app);

    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::warnings, &app,
                     [](const QList<QQmlError> &warnings) {
                         for (const QQmlError &warning : warnings)
                             qWarning().noquote() << warning.toString();
                     });
    const QUrl fixtureUrl(parser.value(QStringLiteral("url")), QUrl::StrictMode);
    const bool loopbackHost = fixtureUrl.host().compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0
        || fixtureUrl.host() == QStringLiteral("127.0.0.1");
    if (!fixtureUrl.isValid() || fixtureUrl.scheme() != QStringLiteral("http")
        || !loopbackHost || !fixtureUrl.userInfo().isEmpty()) {
        qCritical() << "--url must be an HTTP localhost or 127.0.0.1 address without credentials.";
        return 2;
    }

    engine.rootContext()->setContextProperty(QStringLiteral("fixtureUrl"), fixtureUrl);
    qInfo() << "Loading Qt WebEngine fixture comparison" << fixtureUrl;
    engine.loadFromModule(QStringLiteral("LauncherCanvasQtWebEngineCheck"), QStringLiteral("Main"));
    qInfo() << "QML root count" << engine.rootObjects().size();
    if (engine.rootObjects().isEmpty()) {
        qCritical() << "Qt WebEngine comparison QML could not be loaded.";
        return 2;
    }

    bool durationValid = false;
    const int duration = parser.value(QStringLiteral("duration-ms")).toInt(&durationValid);
    if (!durationValid || duration < 1000) {
        qCritical() << "--duration-ms must be at least 1000.";
        return 2;
    }
    QTimer::singleShot(duration, &app, &QCoreApplication::quit);
    return app.exec();
}
