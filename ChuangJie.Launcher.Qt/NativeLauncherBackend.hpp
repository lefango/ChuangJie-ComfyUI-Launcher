#pragma once

#include "LauncherBackend.hpp"

#include <QJsonObject>
#include <QLibrary>
#include <QTimer>

#include <memory>

class NativeLauncherBackend final : public LauncherBackend
{
    Q_OBJECT

public:
    explicit NativeLauncherBackend(QString dataRoot, QObject* parent = nullptr);
    ~NativeLauncherBackend() override;

    [[nodiscard]] QString label() const override;
    void requestSnapshot() override;
    void execute(const QString& command, const QVariantMap& payload) override;
    void submitFiles(const QString& command, const QVariantMap& payload,
                     const QStringList& localPaths) override;
    void requestShutdown() override;

    [[nodiscard]] bool ready() const;
    [[nodiscard]] QString startupError() const;
    [[nodiscard]] bool canvasDestination() const;

private:
    struct NativeLibrary;
    [[nodiscard]] QJsonObject invoke(const QJsonObject& request) const;
    [[nodiscard]] bool loadSettings();
    void publishSnapshot();
    void startLaunch();
    void pollSession();
    void stopAndRelease();
    void applySessionStatus(const QJsonObject& response);
    void fail(const QString& message);

    QString m_dataRoot;
    QString m_settingsPath;
    std::shared_ptr<NativeLibrary> m_library;
    QString m_startupError;
    QJsonObject m_settings;
    QJsonObject m_profile;
    QString m_sessionId;
    qint64 m_logCursor = 0;
    QTimer m_pollTimer;
    bool m_launchPending = false;
    bool m_stopRequested = false;
    bool m_shutdownRequested = false;
    bool m_shutdownEmitted = false;
};
