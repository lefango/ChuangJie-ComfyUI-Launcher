#include "cj/business/models/service.hpp"

#include <QDir>

#include <condition_variable>
#include <mutex>
#include <utility>

namespace cj::business::models {
namespace {

QString normalizedCode(const QString& value)
{
    return value.toLower();
}

QString errorCodeForBridge(const QString& bridgeCode)
{
    const QString code = normalizedCode(bridgeCode);
    if (code == QStringLiteral("conflict"))
        return QStringLiteral("conflict");
    return code.isEmpty() ? QStringLiteral("bridge_error") : code;
}

bool loraWriteOperation(const QString& operation)
{
    return isWriteOperation(operation);
}

bool modelWriteOperation(const QString& operation)
{
    return operation == QStringLiteral("model")
        || operation == QStringLiteral("category")
        || operation == QStringLiteral("covers")
        || operation == QStringLiteral("prepare-folder");
}

bool validScopeForOperation(const QString& operation, LibraryScope scope)
{
    if (scope == LibraryScope::Lora)
        return isReadOperation(operation) || isWriteOperation(operation);
    static const QStringList modelOperations = {
        QStringLiteral("describe"), QStringLiteral("library"), QStringLiteral("model"),
        QStringLiteral("category"), QStringLiteral("covers"), QStringLiteral("cover"),
        QStringLiteral("prepare-folder"),
    };
    return modelOperations.contains(operation);
}

} // namespace

struct GateState {
    std::mutex mutex;
    std::condition_variable condition;
    QString owner;
    int depth = 0;
};

QString serviceModeName(ServiceMode mode)
{
    switch (mode) {
    case ServiceMode::Offline: return QStringLiteral("offline");
    case ServiceMode::Online: return QStringLiteral("online");
    case ServiceMode::Error: return QStringLiteral("error");
    case ServiceMode::Conflict: return QStringLiteral("conflict");
    }
    return QStringLiteral("error");
}

EnvironmentOperationGate::EnvironmentOperationGate()
    : state_(std::make_shared<GateState>())
{
}

EnvironmentOperationGate::Lease::Lease(std::shared_ptr<GateState> state, QString key)
    : state_(std::move(state)), key_(std::move(key))
{
}

EnvironmentOperationGate::Lease::Lease(Lease&& other) noexcept
    : state_(std::move(other.state_)), key_(std::move(other.key_))
{
}

EnvironmentOperationGate::Lease& EnvironmentOperationGate::Lease::operator=(Lease&& other) noexcept
{
    if (this == &other)
        return *this;
    if (state_ != nullptr) {
        std::lock_guard lock(state_->mutex);
        if (!key_.isEmpty()) {
            --state_->depth;
            if (state_->depth == 0) {
                state_->owner.clear();
                state_->condition.notify_all();
            }
        }
    }
    state_ = std::move(other.state_);
    key_ = std::move(other.key_);
    return *this;
}

EnvironmentOperationGate::Lease::~Lease()
{
    if (state_ == nullptr)
        return;
    std::lock_guard lock(state_->mutex);
    if (!key_.isEmpty()) {
        --state_->depth;
        if (state_->depth == 0) {
            state_->owner.clear();
            state_->condition.notify_all();
        }
    }
}

EnvironmentOperationGate::Lease::operator bool() const
{
    return state_ != nullptr && !key_.isEmpty();
}

std::optional<EnvironmentOperationGate::Lease> EnvironmentOperationGate::acquire(
    const QString& key,
    std::chrono::milliseconds timeout,
    std::atomic_bool* cancel,
    QString* error)
{
    const QString normalizedKey = QDir::cleanPath(QDir::fromNativeSeparators(key)).toCaseFolded();
    std::unique_lock lock(state_->mutex);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            if (error != nullptr)
                *error = QStringLiteral("操作已取消。");
            return std::nullopt;
        }
        if (state_->owner.isEmpty() || state_->owner == normalizedKey) {
            state_->owner = normalizedKey;
            ++state_->depth;
            return Lease(state_, normalizedKey);
        }
        if (timeout.count() > 0 && std::chrono::steady_clock::now() >= deadline) {
            if (error != nullptr)
                *error = QStringLiteral("当前环境正在执行资料库操作，请稍后重试。");
            return std::nullopt;
        }
        state_->condition.wait_for(lock, std::chrono::milliseconds(50));
    }
}

ModelsService::ModelsService(ProcessPort& process,
    HttpPort& http,
    EnvironmentPort& environment,
    ServiceOptions options,
    std::shared_ptr<EnvironmentOperationGate> gate)
    : client_(process, http, environment, options.timeouts),
      environment_(environment),
      options_(std::move(options)),
      gate_(gate ? std::move(gate) : std::make_shared<EnvironmentOperationGate>())
{
}

ServiceResult ModelsService::execute(const BridgeEnvironment& environment,
    const BridgeRequest& request,
    std::atomic_bool* cancel)
{
    LibraryScope scope = LibraryScope::Lora;
    const QJsonValue scopeValue = request.query.value(QStringLiteral("scope"));
    if (!scopeValue.isUndefined()) {
        if (!scopeValue.isString() || !parseScope(scopeValue.toString(), &scope))
            return fail(environment, scope, request.operation,
                QStringLiteral("invalid_scope"), QStringLiteral("模型库类型无效。"));
    }
    if (scope == LibraryScope::Lora)
        return executeLora(environment, request, cancel);
    return executeModel(environment, scope, request, cancel);
}

ServiceResult ModelsService::executeLora(const BridgeEnvironment& environment,
    const BridgeRequest& request,
    std::atomic_bool* cancel)
{
    PreparedCall call;
    call.scope = LibraryScope::Lora;
    call.model = false;
    call.request = request;
    return executePrepared(environment, call, cancel);
}

ServiceResult ModelsService::executeModel(const BridgeEnvironment& environment,
    LibraryScope scope,
    const BridgeRequest& request,
    std::atomic_bool* cancel)
{
    if (scope == LibraryScope::Lora)
        return executeLora(environment, request, cancel);
    if (!request.query.value(QStringLiteral("scope")).isUndefined()) {
        const QJsonValue queryScope = request.query.value(QStringLiteral("scope"));
        if (!queryScope.isString() || queryScope.toString() != scopeName(scope)) {
            return fail(environment, scope, request.operation,
                QStringLiteral("invalid_scope"), QStringLiteral("模型库类型无效。"));
        }
    }
    PreparedCall call;
    call.scope = scope;
    call.model = true;
    call.request = request;
    call.request.query.insert(QStringLiteral("scope"), scopeName(scope));
    if (request.body.contains(QStringLiteral("scope"))) {
        const QJsonValue bodyScope = request.body.value(QStringLiteral("scope"));
        if (bodyScope.isString() && bodyScope.toString() != QStringLiteral("model")
            && bodyScope.toString() != scopeName(scope)) {
            return fail(environment, scope, request.operation,
                QStringLiteral("invalid"), QStringLiteral("分类所属库无效。"));
        }
    }
    return executePrepared(environment, call, cancel);
}

ServiceResult ModelsService::describe(const BridgeEnvironment& environment,
    LibraryScope scope,
    std::atomic_bool* cancel)
{
    BridgeRequest request;
    request.environmentId = environment.id;
    request.operation = QStringLiteral("describe");
    if (scope != LibraryScope::Lora)
        request.query.insert(QStringLiteral("scope"), scopeName(scope));
    return scope == LibraryScope::Lora
        ? executeLora(environment, request, cancel)
        : executeModel(environment, scope, request, cancel);
}

ServiceResult ModelsService::listLibrary(const BridgeEnvironment& environment,
    LibraryScope scope,
    const QJsonObject& query,
    const QJsonValue& expectedIdentity,
    bool offlineAllowed,
    std::atomic_bool* cancel)
{
    BridgeRequest request;
    request.environmentId = environment.id;
    request.operation = QStringLiteral("library");
    request.body = {};
    request.query = query;
    request.expectedIdentity = expectedIdentity;
    request.offlineAllowed = offlineAllowed;
    return scope == LibraryScope::Lora
        ? executeLora(environment, request, cancel)
        : executeModel(environment, scope, request, cancel);
}

ServiceResult ModelsService::saveModelMetadata(const BridgeEnvironment& environment,
    LibraryScope scope,
    const QJsonObject& body,
    const QJsonValue& expectedIdentity,
    bool offlineAllowed,
    std::atomic_bool* cancel)
{
    if (scope == LibraryScope::Lora)
        return saveLoraMetadata(environment, body, expectedIdentity, offlineAllowed, cancel);
    BridgeRequest request;
    request.environmentId = environment.id;
    request.operation = QStringLiteral("model");
    request.body = body;
    request.expectedIdentity = expectedIdentity;
    request.offlineAllowed = offlineAllowed;
    return executeModel(environment, scope, request, cancel);
}

ServiceResult ModelsService::saveLoraMetadata(const BridgeEnvironment& environment,
    const QJsonObject& body,
    const QJsonValue& expectedIdentity,
    bool offlineAllowed,
    std::atomic_bool* cancel)
{
    BridgeRequest request;
    request.environmentId = environment.id;
    request.operation = QStringLiteral("lora");
    request.body = body;
    request.expectedIdentity = expectedIdentity;
    request.offlineAllowed = offlineAllowed;
    return executeLora(environment, request, cancel);
}

ServiceResult ModelsService::saveCategory(const BridgeEnvironment& environment,
    LibraryScope scope,
    const QJsonObject& body,
    const QJsonValue& expectedIdentity,
    bool offlineAllowed,
    std::atomic_bool* cancel)
{
    BridgeRequest request;
    request.environmentId = environment.id;
    request.operation = QStringLiteral("category");
    request.body = body;
    request.expectedIdentity = expectedIdentity;
    request.offlineAllowed = offlineAllowed;
    return scope == LibraryScope::Lora
        ? executeLora(environment, request, cancel)
        : executeModel(environment, scope, request, cancel);
}

ServiceResult ModelsService::uploadCover(const BridgeEnvironment& environment,
    LibraryScope scope,
    const QString& base64Data,
    const QJsonValue& expectedIdentity,
    bool offlineAllowed,
    std::atomic_bool* cancel)
{
    BridgeRequest request;
    request.environmentId = environment.id;
    request.operation = QStringLiteral("covers");
    request.body = QJsonObject{{QStringLiteral("data"), base64Data}};
    request.expectedIdentity = expectedIdentity;
    request.offlineAllowed = offlineAllowed;
    return scope == LibraryScope::Lora
        ? executeLora(environment, request, cancel)
        : executeModel(environment, scope, request, cancel);
}

ServiceResult ModelsService::readCover(const BridgeEnvironment& environment,
    LibraryScope scope,
    const QString& key,
    const QJsonValue& expectedIdentity,
    bool offlineAllowed,
    std::atomic_bool* cancel)
{
    BridgeRequest request;
    request.environmentId = environment.id;
    request.operation = QStringLiteral("cover");
    request.body = QJsonObject{{QStringLiteral("key"), key}};
    request.expectedIdentity = expectedIdentity;
    request.offlineAllowed = offlineAllowed;
    return scope == LibraryScope::Lora
        ? executeLora(environment, request, cancel)
        : executeModel(environment, scope, request, cancel);
}

ServiceResult ModelsService::prepareFolder(const BridgeEnvironment& environment,
    LibraryScope scope,
    const QJsonValue& category,
    const QJsonValue& expectedIdentity,
    bool offlineAllowed,
    std::atomic_bool* cancel)
{
    BridgeRequest request;
    request.environmentId = environment.id;
    request.operation = QStringLiteral("prepare-folder");
    request.body = QJsonObject{{QStringLiteral("category"), category}};
    request.expectedIdentity = expectedIdentity;
    request.offlineAllowed = offlineAllowed;
    return scope == LibraryScope::Lora
        ? executeLora(environment, request, cancel)
        : executeModel(environment, scope, request, cancel);
}

ServiceResult ModelsService::executePrepared(const BridgeEnvironment& environment,
    const PreparedCall& call,
    std::atomic_bool* cancel)
{
    const BridgeRequest& request = call.request;
    const bool model = call.model;
    const bool write = model ? modelWriteOperation(request.operation) : loraWriteOperation(request.operation);
    const bool valid = model
        ? validScopeForOperation(request.operation, call.scope)
        : validScopeForOperation(request.operation, LibraryScope::Lora);
    if (!valid) {
        return fail(environment, call.scope, request.operation,
            QStringLiteral("invalid_operation"), QStringLiteral("不支持的操作。"));
    }
    if (!request.body.isEmpty() && request.operation == QStringLiteral("describe")) {
        return fail(environment, call.scope, request.operation,
            QStringLiteral("invalid"), QStringLiteral("describe 不接受 body。"));
    }
    if (write && !model
        && (options_.requireExpectedIdentityForLoraWrites
            || request.operation != QStringLiteral("prepare-folder"))
        && (request.expectedIdentity.isUndefined() || request.expectedIdentity.isNull())) {
        return fail(environment, call.scope, request.operation,
            QStringLiteral("identity_mismatch"), QStringLiteral("请先读取当前资料库，再保存资料。"));
    }
    if (write && model
        && (request.expectedIdentity.isUndefined() || request.expectedIdentity.isNull())) {
        return fail(environment, call.scope, request.operation,
            QStringLiteral("identity_mismatch"), QStringLiteral("请先读取当前模型资料库，再保存资料。"));
    }

    publishEvent(ServiceEventKind::Started, environment, call.scope, request.operation, ServiceMode::Offline, {});
    BridgeRequest describeRequest;
    describeRequest.environmentId = environment.id;
    describeRequest.operation = QStringLiteral("describe");
    describeRequest.body = {};
    describeRequest.query = request.query;
    describeRequest.offlineAllowed = request.offlineAllowed;
    if (model)
        describeRequest.query.insert(QStringLiteral("scope"), scopeName(call.scope));
    else
        describeRequest.query.remove(QStringLiteral("scope"));

    const BridgeResponse described = client_.invokeLocal(environment, describeRequest, cancel);
    if (!described.ok) {
        return finish(environment, call.scope, request.operation,
            fromBridge(described, QJsonValue(QJsonValue::Null), false));
    }
    const QJsonValue identity = described.result;
    if (model) {
        if (!identity.isObject()
            || identity.toObject().value(QStringLiteral("scope")).toString() != scopeName(call.scope)) {
            return finish(environment, call.scope, request.operation,
                fail(environment, call.scope, request.operation,
                    QStringLiteral("identity_mismatch"),
                    QStringLiteral("模型资料库位置或类型已变化；本次未写入，原环境草稿已保留。"),
                    identity));
        }
    }
    if (!request.expectedIdentity.isUndefined() && !request.expectedIdentity.isNull()
        && !sameIdentity(request.expectedIdentity, identity, model)) {
        return finish(environment, call.scope, request.operation,
            fail(environment, call.scope, request.operation,
                QStringLiteral("identity_mismatch"),
                QStringLiteral("资料库位置已变化；本次未写入，原环境草稿已保留。"),
                identity));
    }
    if (request.operation == QStringLiteral("describe"))
        return finish(environment, call.scope, request.operation,
            ServiceResult{true, ServiceMode::Offline, identity, identity, {}, {}, false});

    QString listenError;
    const bool listening = environment_.isListening(environment.host, environment.port, &listenError);
    if (!listenError.isEmpty()) {
        return finish(environment, call.scope, request.operation,
            fail(environment, call.scope, request.operation,
                QStringLiteral("connection_error"),
                QStringLiteral("无法确认所选环境端口状态：") + listenError,
                identity));
    }
    if (model && write && listening) {
        return finish(environment, call.scope, request.operation,
            fail(environment, call.scope, request.operation,
                QStringLiteral("server_running"),
                QStringLiteral("所选 ComfyUI 正在运行。请先停止环境，再创建分类、修改资料或移动模型文件；当前页面仍可只读浏览。"),
                identity));
    }

    std::optional<EnvironmentOperationGate::Lease> serializationLease;
    std::unique_ptr<EnvironmentLease> environmentLease;
    auto acquireEnvironmentLease = [&]() -> std::optional<ServiceResult> {
        if (environmentLease)
            return std::nullopt;
        QString leaseError;
        environmentLease = environment_.acquireEnvironmentLease(environment.comfyPath,
            options_.serializationTimeout, cancel, &leaseError);
        if (environmentLease)
            return std::nullopt;
        const bool cancelled = cancel != nullptr && cancel->load(std::memory_order_relaxed);
        const bool busy = leaseError.contains(QStringLiteral("尚未结束"))
            || leaseError.contains(QStringLiteral("正在启动"))
            || leaseError.contains(QStringLiteral("正在运行"));
        return finish(environment, call.scope, request.operation,
            fail(environment, call.scope, request.operation,
                cancelled ? QStringLiteral("cancelled")
                          : (busy ? QStringLiteral("busy")
                                  : QStringLiteral("connection_error")),
                cancelled ? QStringLiteral("操作已取消。")
                          : (leaseError.isEmpty()
                                  ? QStringLiteral("无法取得资料库环境锁。")
                                  : leaseError),
                identity));
    };
    if (write) {
        QString gateError;
        serializationLease = gate_->acquire(environment.comfyPath,
            options_.serializationTimeout, cancel, &gateError);
        if (!serializationLease) {
            const bool cancelled = cancel != nullptr && cancel->load(std::memory_order_relaxed);
            return finish(environment, call.scope, request.operation,
                fail(environment, call.scope, request.operation,
                    cancelled ? QStringLiteral("cancelled") : QStringLiteral("busy"),
                    cancelled ? QStringLiteral("操作已取消。")
                              : (gateError.isEmpty()
                                      ? QStringLiteral("当前环境正在执行资料库操作，请稍后重试。")
                                      : gateError),
                    identity));
        }
        if (model || !listening) {
            if (const auto failure = acquireEnvironmentLease())
                return *failure;
        }
    }

    if (!model && listening) {
        return finish(environment, call.scope, request.operation,
            executeLoraPrepared(environment, request, identity, cancel));
    }

    BridgeRequest operationRequest = request;
    if (model)
        operationRequest.query.insert(QStringLiteral("scope"), scopeName(call.scope));
    operationRequest.expectedIdentity = identity;
    const BridgeResponse response = client_.invokeLocal(environment, operationRequest, cancel);
    return finish(environment, call.scope, request.operation,
        fromBridge(response, identity, write));
}

ServiceResult ModelsService::executeLoraPrepared(const BridgeEnvironment& environment,
    const BridgeRequest& request,
    const QJsonValue& localIdentity,
    std::atomic_bool* cancel)
{
    if (!localIdentity.isObject()) {
        return fail(environment, LibraryScope::Lora, request.operation,
            QStringLiteral("identity_mismatch"),
            QStringLiteral("资料库位置已变化；本次未写入，原环境草稿已保留。"));
    }

    const BridgeResponse remoteIdentity = client_.invokeHttp(environment,
        QStringLiteral("identity"), {}, {}, QJsonValue(QJsonValue::Undefined), cancel);
    if (remoteIdentity.timedOut || remoteIdentity.cancelled || remoteIdentity.transportFailed) {
        return fail(environment, LibraryScope::Lora, request.operation,
            QStringLiteral("connection_error"),
            QStringLiteral("无法核对在线资料库身份，未写入；草稿已保留。"),
            localIdentity);
    }
    if (!remoteIdentity.ok || remoteIdentity.httpStatus != 200) {
        return fail(environment, LibraryScope::Lora, request.operation,
            QStringLiteral("identity_mismatch"),
            QStringLiteral("当前端口服务与所选环境的 LoRA 资料库不匹配，或共享服务需要升级。未写入；草稿已保留。"),
            localIdentity);
    }
    if (!sameIdentity(localIdentity, remoteIdentity.result, false)) {
        return fail(environment, LibraryScope::Lora, request.operation,
            QStringLiteral("identity_mismatch"),
            QStringLiteral("当前端口服务与所选环境的 LoRA 资料库不匹配，或共享服务需要升级。未写入；草稿已保留。"),
            localIdentity);
    }
    if (request.operation == QStringLiteral("describe"))
        return ServiceResult{true, ServiceMode::Online, localIdentity, localIdentity, {}, {}, false};

    const BridgeResponse response = client_.invokeHttp(environment,
        request.operation,
        request.body,
        request.query,
        remoteIdentity.result,
        cancel);
    if (response.ok)
        return ServiceResult{true, ServiceMode::Online, response.result, localIdentity, {}, {}, false};
    const bool conflict = response.httpStatus == 409 || response.code == QStringLiteral("conflict");
    return ServiceResult{
        false,
        conflict ? ServiceMode::Conflict : ServiceMode::Error,
        QJsonValue(QJsonValue::Null),
        localIdentity,
        response.error,
        response.code,
        response.uncertainWrite,
    };
}

ServiceResult ModelsService::fail(const BridgeEnvironment& environment,
    LibraryScope scope,
    const QString& operation,
    const QString& code,
    const QString& message,
    const QJsonValue& identity,
    ServiceMode mode,
    bool uncertainWrite) const
{
    Q_UNUSED(environment);
    Q_UNUSED(operation);
    ServiceResult result;
    result.ok = false;
    result.mode = mode;
    result.error = message;
    result.code = code;
    result.identity = identity;
    result.uncertainWrite = uncertainWrite;
    return result;
}

ServiceResult ModelsService::finish(const BridgeEnvironment& environment,
    LibraryScope scope,
    const QString& operation,
    ServiceResult result) const
{
    publishEvent(result.ok ? ServiceEventKind::Finished : ServiceEventKind::Failed,
        environment, scope, operation, result.mode, result.code);
    return result;
}

void ModelsService::publishEvent(ServiceEventKind kind,
    const BridgeEnvironment& environment,
    LibraryScope scope,
    const QString& operation,
    ServiceMode mode,
    const QString& code) const
{
    if (!options_.eventSink)
        return;
    options_.eventSink(ServiceEvent{kind, environment.id, scope, operation, mode, code});
}

ServiceResult ModelsService::fromBridge(const BridgeResponse& response,
    const QJsonValue& identity,
    bool writeOperation) const
{
    if (response.ok) {
        return ServiceResult{
            true,
            ServiceMode::Offline,
            response.result,
            identity,
            {},
            {},
            false,
        };
    }
    const bool conflict = normalizedCode(response.code) == QStringLiteral("conflict");
    return ServiceResult{
        false,
        conflict ? ServiceMode::Conflict : ServiceMode::Error,
        QJsonValue(QJsonValue::Null),
        identity,
        response.error,
        errorCodeForBridge(response.code),
        response.uncertainWrite || writeOperation && (response.timedOut || response.transportFailed),
    };
}

} // namespace cj::business::models
