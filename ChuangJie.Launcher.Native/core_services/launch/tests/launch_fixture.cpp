#include <QCoreApplication>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <iostream>

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const QStringList arguments = QCoreApplication::arguments();
    const QByteArray mode = qgetenv("CJ_LAUNCH_FIXTURE_MODE");
    if (mode == "fail") {
        std::cerr << "fixture startup failure\n";
        std::cerr.flush();
        return 7;
    }
    if (mode == "never-ready") {
        std::cout << "fixture intentionally not ready\n";
        std::cout.flush();
        QTimer::singleShot(60000, &application, &QCoreApplication::quit);
        return application.exec();
    }

    QString host = QStringLiteral("127.0.0.1");
    quint16 port = 8188;
    for (qsizetype index = 1; index + 1 < arguments.size(); ++index) {
        if (arguments.at(index) == QStringLiteral("--listen")) host = arguments.at(index + 1);
        if (arguments.at(index) == QStringLiteral("--port")) {
            port = static_cast<quint16>(arguments.at(index + 1).toUShort());
        }
    }
    QHostAddress address;
    if (!address.setAddress(host)) address = QHostAddress::LocalHost;
    if (address == QHostAddress::AnyIPv4) address = QHostAddress::Any;

    QTcpServer server;
    if (!server.listen(address, port)) {
        std::cerr << "fixture listen failure\n";
        std::cerr.flush();
        return 9;
    }
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server]() {
        while (QTcpSocket* socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket]() {
                const QByteArray request = socket->readAll();
                if (!request.contains("GET ")) return;
                const QByteArray body =
                    QJsonDocument(QJsonObject{
                                      {QStringLiteral("system"),
                                       QJsonObject{{QStringLiteral("python_version"),
                                                    QStringLiteral("fixture")}}},
                                      {QStringLiteral("devices"), QJsonArray{}},
                                  })
                        .toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                              "Connection: close\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        }
    });
    std::cout << "fixture ready argv="
              << arguments.mid(1).join(QLatin1Char(' ')).toUtf8().toStdString() << '\n';
    std::cout.flush();
    return application.exec();
}
