#pragma once

#include "cj/business/models/bridge.hpp"
#include "cj/business/models/files.hpp"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>

namespace cj::business::models {

enum class ServiceMode {
    Offline,
    Online,
    Error,
    Conflict,
};

QString serviceModeName(ServiceMode mode);

struct ServiceResult {
    bool ok = false;
    ServiceMode mode = ServiceMode::Error;
    QJsonValue result = QJsonValue(QJsonValue::Null);
    QJsonValue identity = QJsonValue(QJsonValue::Null);
    QString error;
    QString code;
    bool uncertainWrite = false;
};

enum class ServiceEventKind {
    Started,
    Finished,
    Failed,
};

struct ServiceEvent {
    ServiceEventKind kind = ServiceEventKind::Started;
    QString environmentId;
    LibraryScope scope = LibraryScope::Lora;
    QString operation;
    ServiceMode mode = ServiceMode::Error;
    QString code;
};

using ServiceEventSink = std::function<void(const ServiceEvent&)>;

struct ServiceOptions {
    BridgeTimeouts timeouts;
    std::chrono::milliseconds serializationTimeout{130'000};
    bool requireExpectedIdentityForLoraWrites = false;
    ServiceEventSink eventSink;
};

class EnvironmentOperationGate final {
public:
    EnvironmentOperationGate();

    class Lease final {
    public:
        Lease() = default;
        Lease(Lease&& other) noexcept;
        Lease& operator=(Lease&& other) noexcept;
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        ~Lease();

        explicit operator bool() const;

    private:
        friend class EnvironmentOperationGate;
        Lease(std::shared_ptr<struct GateState> state, QString key);
        std::shared_ptr<struct GateState> state_;
        QString key_;
    };

    std::optional<Lease> acquire(const QString& key,
        std::chrono::milliseconds timeout,
        std::atomic_bool* cancel,
        QString* error);

private:
    std::shared_ptr<struct GateState> state_;
};

class ModelsService final {
public:
    ModelsService(ProcessPort& process,
        HttpPort& http,
        EnvironmentPort& environment,
        ServiceOptions options = {},
        std::shared_ptr<EnvironmentOperationGate> gate = {});

    ServiceResult execute(const BridgeEnvironment& environment,
        const BridgeRequest& request,
        std::atomic_bool* cancel = nullptr);

    ServiceResult executeLora(const BridgeEnvironment& environment,
        const BridgeRequest& request,
        std::atomic_bool* cancel = nullptr);

    ServiceResult executeModel(const BridgeEnvironment& environment,
        LibraryScope scope,
        const BridgeRequest& request,
        std::atomic_bool* cancel = nullptr);

    ServiceResult describe(const BridgeEnvironment& environment,
        LibraryScope scope,
        std::atomic_bool* cancel = nullptr);

    ServiceResult listLibrary(const BridgeEnvironment& environment,
        LibraryScope scope,
        const QJsonObject& query,
        const QJsonValue& expectedIdentity = QJsonValue(QJsonValue::Undefined),
        bool offlineAllowed = true,
        std::atomic_bool* cancel = nullptr);

    ServiceResult saveModelMetadata(const BridgeEnvironment& environment,
        LibraryScope scope,
        const QJsonObject& body,
        const QJsonValue& expectedIdentity,
        bool offlineAllowed = true,
        std::atomic_bool* cancel = nullptr);

    ServiceResult saveLoraMetadata(const BridgeEnvironment& environment,
        const QJsonObject& body,
        const QJsonValue& expectedIdentity,
        bool offlineAllowed = true,
        std::atomic_bool* cancel = nullptr);

    ServiceResult saveCategory(const BridgeEnvironment& environment,
        LibraryScope scope,
        const QJsonObject& body,
        const QJsonValue& expectedIdentity,
        bool offlineAllowed = true,
        std::atomic_bool* cancel = nullptr);

    ServiceResult uploadCover(const BridgeEnvironment& environment,
        LibraryScope scope,
        const QString& base64Data,
        const QJsonValue& expectedIdentity,
        bool offlineAllowed = true,
        std::atomic_bool* cancel = nullptr);

    ServiceResult readCover(const BridgeEnvironment& environment,
        LibraryScope scope,
        const QString& key,
        const QJsonValue& expectedIdentity = QJsonValue(QJsonValue::Undefined),
        bool offlineAllowed = true,
        std::atomic_bool* cancel = nullptr);

    ServiceResult prepareFolder(const BridgeEnvironment& environment,
        LibraryScope scope,
        const QJsonValue& category,
        const QJsonValue& expectedIdentity,
        bool offlineAllowed = true,
        std::atomic_bool* cancel = nullptr);

    ServiceResult moveDroppedFiles(const BridgeEnvironment& environment,
        LibraryScope scope,
        const QString& installationRoot,
        const QString& category,
        const QJsonValue& expectedIdentity,
        const QStringList& files,
        FileMoveBatch& batch,
        std::atomic_bool* cancel = nullptr);

private:
    struct PreparedCall {
        LibraryScope scope = LibraryScope::Lora;
        bool model = false;
        BridgeRequest request;
    };

    ServiceResult executePrepared(const BridgeEnvironment& environment,
        const PreparedCall& call,
        std::atomic_bool* cancel,
        bool gateHeld = false);
    ServiceResult executeLoraPrepared(const BridgeEnvironment& environment,
        const BridgeRequest& request,
        const QJsonValue& localIdentity,
        std::atomic_bool* cancel);
    ServiceResult fail(const BridgeEnvironment& environment,
        LibraryScope scope,
        const QString& operation,
        const QString& code,
        const QString& message,
        const QJsonValue& identity = QJsonValue(QJsonValue::Null),
        ServiceMode mode = ServiceMode::Error,
        bool uncertainWrite = false) const;
    ServiceResult finish(const BridgeEnvironment& environment,
        LibraryScope scope,
        const QString& operation,
        ServiceResult result) const;
    void publishEvent(ServiceEventKind kind,
        const BridgeEnvironment& environment,
        LibraryScope scope,
        const QString& operation,
        ServiceMode mode,
        const QString& code) const;
    ServiceResult fromBridge(const BridgeResponse& response,
        const QJsonValue& identity,
        bool writeOperation) const;

    BridgeClient client_;
    EnvironmentPort& environment_;
    ServiceOptions options_;
    std::shared_ptr<EnvironmentOperationGate> gate_;
};

} // namespace cj::business::models
