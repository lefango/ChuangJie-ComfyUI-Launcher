#pragma once

#include "LauncherBackend.hpp"
#include "LauncherMediaBridge.hpp"

#include <QAbstractListModel>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class LauncherLogModel final : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Role { LineRole = Qt::UserRole + 1 };
    Q_ENUM(Role)

    explicit LauncherLogModel(QObject* parent = nullptr);
    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    void replace(const QStringList& lines);
    void append(const QString& line);
    [[nodiscard]] QStringList lines() const;

private:
    QStringList m_lines;
};

class LauncherLocalStore;

class LauncherAdapter final : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("LauncherAdapter is provided by the application")

    Q_PROPERTY(QString launchState READ launchState NOTIFY launchStateChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(bool taskBusy READ taskBusy NOTIFY taskBusyChanged)
    Q_PROPERTY(QString comfyAddress READ comfyAddress NOTIFY comfyAddressChanged)
    Q_PROPERTY(QString currentProfileId READ currentProfileId NOTIFY currentProfileIdChanged)
    Q_PROPERTY(QString environmentName READ environmentName NOTIFY environmentNameChanged)
    Q_PROPERTY(QString theme READ theme NOTIFY themeChanged)
    Q_PROPERTY(QVariantMap progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)
    Q_PROPERTY(bool canStart READ canStart NOTIFY canStartChanged)
    Q_PROPERTY(bool canStop READ canStop NOTIFY canStopChanged)
    Q_PROPERTY(bool canCancel READ canCancel NOTIFY canCancelChanged)
    Q_PROPERTY(QAbstractItemModel* logs READ logs CONSTANT)
    Q_PROPERTY(bool closing READ closing NOTIFY closingChanged)
    Q_PROPERTY(bool shutdownComplete READ shutdownComplete NOTIFY shutdownCompleteChanged)
    Q_PROPERTY(QVariantMap snapshot READ snapshot NOTIFY snapshotChanged)
    Q_PROPERTY(QString backendLabel READ backendLabel CONSTANT)
    Q_PROPERTY(QObject* localStore READ localStore CONSTANT)
    Q_PROPERTY(LauncherMediaBridge* mediaBridge READ mediaBridge CONSTANT)

public:
    explicit LauncherAdapter(LauncherBackend& backend, LauncherLocalStore* localStore = nullptr,
                             LauncherMediaBridge* mediaBridge = nullptr, QObject* parent = nullptr);

    [[nodiscard]] QString launchState() const;
    [[nodiscard]] QString status() const;
    [[nodiscard]] bool running() const noexcept;
    [[nodiscard]] bool taskBusy() const noexcept;
    [[nodiscard]] QString comfyAddress() const;
    [[nodiscard]] QString currentProfileId() const;
    [[nodiscard]] QString environmentName() const;
    [[nodiscard]] QString theme() const;
    [[nodiscard]] QVariantMap progress() const;
    [[nodiscard]] QString errorText() const;
    [[nodiscard]] bool canStart() const noexcept;
    [[nodiscard]] bool canStop() const noexcept;
    [[nodiscard]] bool canCancel() const noexcept;
    [[nodiscard]] QAbstractItemModel* logs() noexcept;
    [[nodiscard]] bool closing() const noexcept;
    [[nodiscard]] bool shutdownComplete() const noexcept;
    [[nodiscard]] QVariantMap snapshot() const;
    [[nodiscard]] QString backendLabel() const;
    [[nodiscard]] QObject* localStore() const;
    [[nodiscard]] LauncherMediaBridge* mediaBridge() const;

    void initialize();
    Q_INVOKABLE bool sendCommand(const QString& command, const QVariantMap& payload = {});
    Q_INVOKABLE bool submitFiles(const QString& command, const QVariantMap& payload, const QVariantList& urls);
    Q_INVOKABLE void requestShutdown();
    [[nodiscard]] bool ingestRawJson(const QByteArray& json);
    void replayEvent(const QVariantMap& event);

signals:
    void launchStateChanged();
    void statusChanged();
    void runningChanged();
    void taskBusyChanged();
    void comfyAddressChanged();
    void currentProfileIdChanged();
    void environmentNameChanged();
    void themeChanged();
    void progressChanged();
    void errorTextChanged();
    void canStartChanged();
    void canStopChanged();
    void canCancelChanged();
    void closingChanged();
    void shutdownCompleteChanged();
    void snapshotChanged();
    void eventReceived(const QVariantMap& event);
    void windowActionRequested(const QString& action);

private:
    void showToast(const QString& message, bool isError = true, const QString& code = {},
                   const QString& requestId = {});
    [[nodiscard]] bool validateCommandPayload(const QString& command, const QVariantMap& payload);
    [[nodiscard]] bool validateFileCommandPayload(const QString& command, const QVariantMap& payload);
    void applyRuntimeState(const QVariantMap& state);
    void applySnapshot(const QVariantMap& state);
    void applyStatus(const QVariantMap& event);
    void setClosing(bool closing);
    void setShutdownComplete(bool complete);
    void updateDerivedSignals(bool previousCanStart, bool previousCanStop, bool previousCanCancel);
    [[nodiscard]] bool onBackendThread() const noexcept;

    LauncherBackend& m_backend;
    LauncherLocalStore* m_localStore = nullptr;
    LauncherMediaBridge* m_mediaBridge = nullptr;
    LauncherLogModel m_logs;
    QVariantMap m_snapshot;
    QString m_launchState = QStringLiteral("Stopped");
    QString m_status = QStringLiteral("正在连接宿主…");
    QString m_comfyAddress;
    QString m_currentProfileId;
    QString m_environmentName;
    QString m_theme = QStringLiteral("gold");
    QVariantMap m_progress;
    QString m_errorText;
    bool m_running = false;
    bool m_taskBusy = false;
    bool m_closing = false;
    bool m_shutdownComplete = false;
    bool m_initialized = false;
    bool m_environmentSwitching = false;
    bool m_snapshotReceived = false;
};
