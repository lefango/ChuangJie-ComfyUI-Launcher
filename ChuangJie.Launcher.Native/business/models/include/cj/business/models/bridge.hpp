#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>

namespace cj::business::models {

enum class LibraryScope {
    Lora,
    Model,
    Clip,
    Vae,
};

QString scopeName(LibraryScope scope);
bool parseScope(const QString& value, LibraryScope* scope);
QStringList scopeFolderNames(LibraryScope scope);

struct BridgeEnvironment {
    QString id;
    QString comfyPath;
    QString pythonPath;
    QString userId = QStringLiteral("default");
    QString host = QStringLiteral("127.0.0.1");
    int port = 8188;
    QString outputDirectory;
    QJsonValue extraModelPaths = QJsonValue(QJsonValue::Undefined);
    QJsonArray extraArguments;
    QString bridgePath;
};

struct BridgeRequest {
    QString environmentId;
    QString operation;
    QJsonObject body;
    QJsonObject query;
    QJsonValue expectedIdentity = QJsonValue(QJsonValue::Undefined);
    bool offlineAllowed = true;
};

struct BridgeTimeouts {
    std::chrono::milliseconds read{25'000};
    std::chrono::milliseconds write{120'000};
    std::chrono::milliseconds http{45'000};
    qint64 maxRequestBytes = 12LL * 1024 * 1024;
    qint64 maxResponseBytes = 32LL * 1024 * 1024;
    qint64 maxCoverBytes = 2LL * 1024 * 1024;
};

struct ProcessInvocation {
    QString executable;
    QStringList arguments;
    QString workingDirectory;
    QMap<QString, QString> environment;
    QByteArray standardInput;
    bool cancelOnRequest = false;
};

struct ProcessOutcome {
    int exitCode = -1;
    QByteArray standardOutput;
    QByteArray standardError;
    bool timedOut = false;
    bool cancelled = false;
    bool startFailed = false;
    bool outputTooLarge = false;
    QString error;
};

class ProcessPort {
public:
    virtual ~ProcessPort() = default;
    virtual ProcessOutcome run(const ProcessInvocation& invocation,
        std::atomic_bool* cancel,
        std::chrono::milliseconds timeout) = 0;
};

struct HttpRequest {
    QUrl url;
    QByteArray method = QByteArrayLiteral("GET");
    QVector<QPair<QByteArray, QByteArray>> headers;
    QByteArray body;
};

struct HttpOutcome {
    int status = 0;
    QByteArray body;
    QString error;
    bool timedOut = false;
    bool cancelled = false;
    bool transportFailed = false;
};

class HttpPort {
public:
    virtual ~HttpPort() = default;
    virtual HttpOutcome send(const HttpRequest& request,
        std::atomic_bool* cancel,
        std::chrono::milliseconds timeout) = 0;
};

class EnvironmentLease {
public:
    virtual ~EnvironmentLease() = default;
};

class EnvironmentPort {
public:
    virtual ~EnvironmentPort() = default;
    virtual int currentProcessId() const = 0;
    virtual bool canProvideOfflineProof(const QString& comfyPath) const = 0;
    virtual bool isListening(const QString& host, int port, QString* error) const = 0;
    virtual std::unique_ptr<EnvironmentLease> acquireEnvironmentLease(
        const QString& comfyPath,
        std::chrono::milliseconds timeout,
        std::atomic_bool* cancel,
        QString* error) = 0;
};

struct BridgeResponse {
    bool ok = false;
    QJsonValue result = QJsonValue(QJsonValue::Null);
    QString error;
    QString code;
    int httpStatus = 0;
    bool timedOut = false;
    bool cancelled = false;
    bool transportFailed = false;
    bool uncertainWrite = false;
};

bool isWriteOperation(const QString& operation);
bool isReadOperation(const QString& operation);
bool sameIdentity(const QJsonValue& left, const QJsonValue& right, bool includeScope);
QByteArray identityHeader(const QJsonValue& identity);

bool resolveLocalHost(const QString& host, QString* resolved, QString* error);

class BridgeClient final {
public:
    BridgeClient(ProcessPort& process,
        HttpPort& http,
        EnvironmentPort& environment,
        BridgeTimeouts timeouts = {});

    BridgeResponse invokeLocal(const BridgeEnvironment& environment,
        const BridgeRequest& request,
        std::atomic_bool* cancel = nullptr) const;
    BridgeResponse invokeHttp(const BridgeEnvironment& environment,
        const QString& operation,
        const QJsonObject& body,
        const QJsonObject& query,
        const QJsonValue& identity,
        std::atomic_bool* cancel = nullptr) const;
    QString resolvedHost(const BridgeEnvironment& environment, QString* error = nullptr) const;

private:
    ProcessPort& process_;
    HttpPort& http_;
    EnvironmentPort& environment_;
    BridgeTimeouts timeouts_;
};

class DefaultProcessPort final : public ProcessPort {
public:
    ProcessOutcome run(const ProcessInvocation& invocation,
        std::atomic_bool* cancel,
        std::chrono::milliseconds timeout) override;
};

class DefaultHttpPort final : public HttpPort {
public:
    HttpOutcome send(const HttpRequest& request,
        std::atomic_bool* cancel,
        std::chrono::milliseconds timeout) override;
};

class LocalEnvironment final : public EnvironmentPort {
public:
    explicit LocalEnvironment(std::function<bool()> offlineAccess = {});

    int currentProcessId() const override;
    bool canProvideOfflineProof(const QString& comfyPath) const override;
    bool isListening(const QString& host, int port, QString* error) const override;
    std::unique_ptr<EnvironmentLease> acquireEnvironmentLease(
        const QString& comfyPath,
        std::chrono::milliseconds timeout,
        std::atomic_bool* cancel,
        QString* error) override;

private:
    std::function<bool()> offlineAccess_;
};

} // namespace cj::business::models
