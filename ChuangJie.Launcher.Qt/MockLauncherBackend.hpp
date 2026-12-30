#pragma once

#include "LauncherBackend.hpp"

class MockLauncherBackend final : public LauncherBackend
{
    Q_OBJECT

public:
    explicit MockLauncherBackend(bool failFirstStart = false, QObject* parent = nullptr);

    [[nodiscard]] QString label() const override;
    void requestSnapshot() override;
    void execute(const QString& command, const QVariantMap& payload) override;
    void submitFiles(const QString& command, const QVariantMap& payload,
                     const QStringList& localPaths) override;
    void requestShutdown() override;

private:
    void start();
    void stop(const QString& message);
    void advanceStart(quint64 generation);
    void finishStop(quint64 generation);
    void finishShutdownIfReady();
    void setStatus(const QString& state, const QString& message, bool taskBusy);
    void setProgress(int percent, const QString& detail);
    void appendLog(const QString& level, const QString& message);
    void emitEvent(QVariantMap event);
    void rejectUnsupported(const QString& command, const QVariantMap& payload);
    void editSetting(const QVariantMap& payload);
    void editEnvironment(const QString& command, const QVariantMap& payload);
    void publishDeviceStatus();
    void publishEnvironmentCheck();
    [[nodiscard]] qsizetype profileIndex(const QString& profileId) const;

    QString m_launchState = QStringLiteral("Stopped");
    QString m_status = QStringLiteral("模拟后端已就绪");
    QString m_theme = QStringLiteral("gold");
    QString m_profileId = QStringLiteral("mock-profile");
    QVariantList m_profiles;
    QVariantMap m_settings;
    QStringList m_logs;
    QVariantMap m_progress;
    quint64 m_generation = 0;
    int m_startStage = 0;
    bool m_failNextStart = false;
    bool m_taskBusy = false;
    bool m_shutdownRequested = false;
    bool m_shutdownEmitted = false;
};
