#include "lora_environment_lease.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QThread>

#include <iostream>

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const QStringList arguments = QCoreApplication::arguments();
    if (arguments.size() < 4) {
        std::cerr << "usage: lock_fixture <comfyPath> <readyFile> <holdMs>\n";
        return 2;
    }
    const QString comfyPath = arguments.at(1);
    const QString readyPath = arguments.at(2);
    const int holdMs = arguments.at(3).toInt();
    QString code;
    QString message;
    auto lease = cj::launch_control::LoraEnvironmentLease::acquire(
        comfyPath, 2000, {}, &code, &message);
    if (!lease) {
        std::cerr << "lock fixture failed: " << code.toStdString() << ": "
                  << message.toStdString() << '\n';
        return 3;
    }
    QDir().mkpath(QFileInfo(readyPath).absolutePath());
    QFile ready(readyPath);
    if (!ready.open(QIODevice::WriteOnly) || ready.write(QByteArrayLiteral("ready")) != 5) {
        std::cerr << "unable to create ready marker\n";
        return 4;
    }
    ready.close();

    QElapsedTimer elapsed;
    elapsed.start();
    while (elapsed.elapsed() < holdMs) {
        QThread::msleep(20);
    }
    return 0;
}
