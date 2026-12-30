#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>

namespace cj::business::extensions {

inline constexpr char kExtensionProtocol[] = "cj-extensions/1";

struct ExtensionHostOptions {
    QString executablePath;
    QString extensionsRoot;
    QString dataRoot;
    QString temporaryRoot;
    QStringList allowedAssemblies;
    std::chrono::milliseconds startupTimeout{10'000};
    std::chrono::milliseconds requestTimeout{30'000};
    std::chrono::milliseconds cancelGrace{1'500};
    int maxFrameBytes = 1024 * 1024;
    int maxAssemblies = 128;
    bool lazyRestart = true;
    std::function<void(const QJsonObject&)> eventSink;
};

enum class ExtensionHookEvent {
    BeforeLaunch,
    AfterReady,
    BeforeStop,
};

QString extensionHookEventName(ExtensionHookEvent event);
bool parseExtensionHookEvent(const QString& name, ExtensionHookEvent* event);

struct ExtensionPage {
    QString id;
    QString title;
    QString description;
    QString extensionId;
};

struct ExtensionCommand {
    QString id;
    QString pageId;
    QString title;
    QString extensionId;
};

struct ExtensionHook {
    QString id;
    ExtensionHookEvent event = ExtensionHookEvent::BeforeLaunch;
    QString extensionId;
};

struct ExtensionArgumentProvider {
    QString id;
    QString extensionId;
};

struct ExtensionService {
    QString id;
    QString extensionId;
    QJsonValue value;
    bool serialized = false;
    QString error;
};

struct ExtensionDescriptor {
    QString id;
    QString assembly;
    QStringList pageIds;
    QStringList commandIds;
    QStringList hookIds;
    QStringList argumentProviderIds;
    QStringList serviceIds;
};

struct ExtensionFailure {
    QString file;
    QString extensionId;
    QString code;
    QString error;
};

struct ExtensionServiceError {
    QString serviceId;
    QString extensionId;
    QString error;
};

struct ExtensionCatalog {
    QString protocol;
    qint64 hostPid = 0;
    QVector<ExtensionDescriptor> extensions;
    QVector<ExtensionPage> pages;
    QVector<ExtensionCommand> commands;
    QVector<ExtensionHook> hooks;
    QVector<ExtensionArgumentProvider> argumentProviders;
    QVector<ExtensionService> services;
    QVector<ExtensionServiceError> serviceErrors;
    QVector<ExtensionFailure> failures;

    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject& json, ExtensionCatalog* catalog, QString* error);
};

struct ExtensionCallResult {
    bool ok = false;
    bool cancelled = false;
    bool timedOut = false;
    QString code;
    QString error;
    QJsonValue result = QJsonValue(QJsonValue::Null);
    QStringList logs;
};

struct ExtensionHookResult : ExtensionCallResult {
    QStringList hookIds;
};

struct ExtensionArgumentsResult {
    bool ok = false;
    bool cancelled = false;
    bool timedOut = false;
    QString code;
    QString error;
    QStringList providerIds;
    QStringList arguments;
    QStringList logs;
};

class ExtensionManager final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ isRunning NOTIFY runningChanged)
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    Q_PROPERTY(QJsonObject catalog READ catalogJson NOTIFY catalogChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(qint64 hostPid READ hostPid NOTIFY runningChanged)

public:
    explicit ExtensionManager(ExtensionHostOptions options, QObject* parent = nullptr);
    ~ExtensionManager() override;

    ExtensionManager(const ExtensionManager&) = delete;
    ExtensionManager& operator=(const ExtensionManager&) = delete;

    bool start(QString* error = nullptr);
    bool restart(QString* error = nullptr);
    bool isRunning() const;
    QString state() const;
    QString lastError() const;
    qint64 hostPid() const;
    ExtensionCatalog catalog() const;
    QJsonObject catalogJson() const;

    ExtensionCallResult executeCommand(const QString& commandId,
        const QJsonValue& profile = QJsonValue(QJsonValue::Null),
        std::atomic_bool* cancel = nullptr);
    ExtensionHookResult invokeHooks(ExtensionHookEvent event,
        const QJsonValue& profile = QJsonValue(QJsonValue::Null),
        std::atomic_bool* cancel = nullptr);
    ExtensionArgumentsResult collectArguments(const QJsonObject& profile,
        std::atomic_bool* cancel = nullptr);

    QJsonObject dispatch(QJsonObject request, std::atomic_bool* cancel = nullptr);

    Q_INVOKABLE QString request(const QJsonObject& request);
    Q_INVOKABLE QString executeCommandAsync(const QString& commandId, const QJsonValue& profile);
    Q_INVOKABLE QString invokeHooksAsync(const QString& event, const QJsonValue& profile);
    Q_INVOKABLE QString collectArgumentsAsync(const QJsonObject& profile);
    Q_INVOKABLE void cancelRequest(const QString& requestId);
    Q_INVOKABLE void stop();
    Q_INVOKABLE bool restartHost();

signals:
    void runningChanged();
    void stateChanged();
    void catalogChanged();
    void lastErrorChanged();
    void eventReceived(const QJsonObject& event);
    void requestFinished(const QString& requestId, const QJsonObject& response);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cj::business::extensions
