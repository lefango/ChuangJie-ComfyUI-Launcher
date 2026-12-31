#pragma once

#include "LauncherBackend.hpp"
#include "cj/native/launcher_paths.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QLibrary>
#include <QHash>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include <atomic>
#include <memory>

class NativeLauncherBackend final : public LauncherBackend
{
    Q_OBJECT

public:
    NativeLauncherBackend(cj::native::RoutePaths paths, bool skipLauncherUpdateOnce,
                          QObject* parent = nullptr);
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
                   const QString& command = {}, const QString& requestId = {});
    void appendLogLines(const QJsonArray& entries);
    void emitProgressDone();
    void updateProgress(int percent, const QString& detail, bool cancellable);
    void maybeOpenAfterLaunch();
    void openComfyAddress();
    void saveConsoleLogs(const QUrl& destination);
    void appendDailyLog(const QStringList& lines);
    void openFolderPath(const QString& path);
    void postDeviceStatus();
    void drainNativeEvents();
    void forwardNativeEvent(const QJsonObject& event);
    void handleBusinessCommand(const QString& command, const QVariantMap& payload);
    void finishBusinessCommand(const QString& command, const QString& requestId,
                               const QJsonObject& response);
    [[nodiscard]] bool isNativeCoreCommand(const QString& command) const;
    void handleCoreCommand(const QString& command, const QVariantMap& payload);
    void finishCoreCommand(const QString& command, const QString& requestId,
                           const QJsonObject& response);
    void cancelNativeTask(const QString& requestId, const QString& operationId = {});
    void maybeCompleteShutdown();
    [[nodiscard]] QJsonObject nativeRequestEnvelope(const QString& command,
                                                    const QVariantMap& payload,
                                                    QString* requestId) const;
    void observeNativeEvent(const QJsonObject& event);
    void requestLauncherUpdateCheck();
    void requestLauncherUpdateInstall();
    [[nodiscard]] bool canApplyUpdateNow() const;

    cj::native::RoutePaths m_paths;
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
    QTimer m_eventTimer;
    QThreadPool m_workerPool;
    QThreadPool m_businessPool;
    QThreadPool m_corePool;
    bool m_skipLauncherUpdateOnce = false;
    class LauncherUpdate* m_update = nullptr;
    bool m_updateCheckStarted = false;
    int m_businessInFlight = 0;
    QHash<QString, std::shared_ptr<std::atomic_bool>> m_coreRequests;
    QStringList m_coreQueue;
    QString m_pluginVersionRequest;
    std::shared_ptr<std::atomic_bool> m_closing = std::make_shared<std::atomic_bool>(false);
    QString m_settingsRevision;
    QString m_launchRequestId;
    QString m_launchOperationId;
    QVariantList m_versions;
    QVariantList m_plugins;
    QVariantList m_packages;
    QVariantMap m_componentPages;
    QVariantMap m_attention;
    QVariantList m_diagnostics;
    QVariantList m_extensions;
    QVariantList m_mirrorSamples;
    QVariantMap m_environmentSnapshot;
    bool m_launchPending = false;
    bool m_releasing = false;
    bool m_running = false;
    bool m_stopRequested = false;
    bool m_shutdownRequested = false;
    bool m_shutdownEmitted = false;
};
