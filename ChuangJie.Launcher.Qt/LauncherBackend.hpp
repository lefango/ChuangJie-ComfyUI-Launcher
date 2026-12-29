#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// The adapter invokes this interface on the backend's GUI thread. A backend
// may perform work asynchronously, then report events and shutdown completion.
class LauncherBackend : public QObject
{
    Q_OBJECT

public:
    explicit LauncherBackend(QObject* parent = nullptr) : QObject(parent) {}
    ~LauncherBackend() override = default;

    [[nodiscard]] virtual QString label() const = 0;
    virtual void requestSnapshot() = 0;
    virtual void execute(const QString& command, const QVariantMap& payload) = 0;
    virtual void submitFiles(const QString& command, const QVariantMap& payload,
                             const QStringList& localPaths) = 0;
    virtual void requestShutdown() = 0;

signals:
    void eventReceived(const QVariantMap& event);
    void shutdownComplete();
};
