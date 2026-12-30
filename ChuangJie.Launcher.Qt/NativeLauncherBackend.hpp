#pragma once

#include "LauncherBackend.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QLibrary>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include <atomic>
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
    void refreshActiveProfile();
    [[nodiscard]] bool saveSettings(const QJsonObject& candidate, QString& error);
    void publishSnapshot();
    void startLaunch();
    void pollSession();
    void stopAndRelease(bool stopProcess = true);
    void finishRelease(const QString& sessionId, const QJsonObject& stopResponse,
                       const QJsonObject& releaseResponse, const QJsonArray& entries,
                       qint64 nextLogCursor, bool naturalExit);
    void applySessionStatus(const QJsonObject& response);
    void handleReleaseFailure(const QString& message);
    [[nodiscard]] static QJsonArray fetchLogs(const std::shared_ptr<NativeLibrary>& library,
                                              const QString& sessionId, qint64& cursor, bool& ok);
    void fail(const QString& message);
    void rejectUnsupported(const QString& command, const QVariantMap& payload);
    void rejectSetting(const QString& message, const QString& code, const QVariantMap& payload);
    void rejectEnvironment(const QString& message, const QString& code, const QVariantMap& payload);
    void emitToast(const QString& message, bool error, const QString& code = {},
                   const QString& command = {});
    void appendLogLines(const QJsonArray& entries);
    void emitProgressDone();
    void updateProgress(int percent, const QString& detail, bool cancellable);
    void maybeOpenAfterLaunch();
    void openComfyAddress();
    void saveConsoleLogs(const QUrl& destination);
    void appendDailyLog(const QStringList& lines);
    void openFolderPath(const QString& path);
    void postDeviceStatus();

    QString m_dataRoot;
    QString m_settingsPath;
    std::shared_ptr<NativeLibrary> m_library;
    std::shared_ptr<std::atomic_bool> m_destroying;
    QString m_startupError;
    QJsonObject m_settings;
    QJsonObject m_profile;
    QString m_sessionId;
    QString m_status;
    QString m_launchState = QStringLiteral("Stopped");
    QString m_comfyAddress;
    QStringList m_logs;
    bool m_dailyLogWriteFailed = false;
    QVariantMap m_progress;
    QString m_pendingReleaseError;
    qint64 m_logCursor = 0;
    QTimer m_pollTimer;
    QThreadPool m_workerPool;
    bool m_launchPending = false;
    bool m_releasing = false;
    bool m_running = false;
    bool m_taskBusy = false;
    bool m_stopRequested = false;
    bool m_shutdownRequested = false;
    bool m_shutdownEmitted = false;
};
