#include "business_router_impl.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>

namespace cj::business::route::detail {
namespace {

QStringList profileExtraArguments(const QJsonObject& profile)
{
    QStringList result;
    const QJsonObject launch = pathOrObject(profile, QStringLiteral("Launch"));
    const QJsonValue value = valueInsensitive(launch, QStringLiteral("ExtraArguments"));
    if (value.isArray()) {
        for (const QJsonValue& entry : value.toArray()) {
            if (entry.isString())
                result.append(entry.toString());
        }
    }
    return result;
}

QStringList withSharedModsArguments(const cj::native::BusinessContext& context,
    QStringList arguments, QString* error)
{
    QString ensureError;
    if (!cj::business::models::shared::ensure(context.paths.installationRoot, &ensureError)) {
        if (error != nullptr)
            *error = ensureError;
        return arguments;
    }
    // PrepareLauncherProfile owns the output directory; strip a conflicting
    // --output-directory so the bridge sees the launcher-managed location.
    QStringList filtered;
    for (qsizetype index = 0; index < arguments.size(); ++index) {
        const QString& argument = arguments.at(index);
        if (argument == QStringLiteral("--output-directory")) {
            if (index + 1 < arguments.size())
                ++index;
            continue;
        }
        if (argument.startsWith(QStringLiteral("--output-directory=")))
            continue;
        filtered.append(argument);
    }
    const QString config = cj::business::models::shared::configPath(context.paths.installationRoot);
    bool attached = false;
    for (qsizetype index = 0; index < filtered.size(); ++index) {
        if (filtered.at(index) != QStringLiteral("--extra-model-paths-config")
            || index + 1 >= filtered.size())
            continue;
        const QString value = filtered.at(index + 1);
        if (QFileInfo(value).absoluteFilePath().compare(
                QFileInfo(config).absoluteFilePath(), Qt::CaseInsensitive) == 0) {
            attached = true;
            break;
        }
    }
    if (!attached) {
        filtered.append(QStringLiteral("--extra-model-paths-config"));
        filtered.append(config);
    }
    return filtered;
}

bool buildEnvironment(const cj::native::BusinessContext& context, bool lora,
    cj::business::models::BridgeEnvironment* environment, QString* error)
{
    const QJsonObject profile = profileForContext(context);
    if (profile.isEmpty()) {
        if (error != nullptr)
            *error = QStringLiteral("请先在环境维护中选择 ComfyUI 环境。");
        return false;
    }
    const QString id = profileId(profile);
    const QString comfyPath = stringValue(profile, QStringLiteral("ComfyPath"));
    const QString pythonPath = stringValue(profile, QStringLiteral("PythonPath"));
    if (id.isEmpty() || comfyPath.isEmpty() || pythonPath.isEmpty()) {
        if (error != nullptr)
            *error = QStringLiteral("当前环境缺少标识、ComfyUI 目录或 Python 解释器。");
        return false;
    }
    const QJsonObject launch = pathOrObject(profile, QStringLiteral("Launch"));
    QString ensureError;
    const QStringList arguments = withSharedModsArguments(
        context, profileExtraArguments(profile), &ensureError);
    if (!ensureError.isEmpty()) {
        if (error != nullptr)
            *error = ensureError;
        return false;
    }

    environment->id = id;
    environment->comfyPath = QDir::cleanPath(comfyPath);
    environment->pythonPath = QDir::cleanPath(pythonPath);
    environment->userId = QStringLiteral("default");
    environment->host = stringValue(launch, QStringLiteral("Host"), QStringLiteral("127.0.0.1"));
    const int port = intValue(launch, QStringLiteral("Port"), 8188);
    environment->port = port > 0 && port <= 65535 ? port : 8188;
    QString outputDirectory = stringValue(launch, QStringLiteral("OutputDirectory"));
    if (outputDirectory.isEmpty()) {
        outputDirectory = QDir(context.paths.installationRoot)
            .filePath(QStringLiteral("materials/output_images"));
    }
    environment->outputDirectory = QDir::cleanPath(outputDirectory);
    environment->extraModelPaths = valueInsensitive(launch, QStringLiteral("ExtraModelPaths"));
    if (environment->extraModelPaths.isUndefined() || environment->extraModelPaths.isNull())
        environment->extraModelPaths = QJsonValue::Null;
    environment->extraArguments = QJsonArray::fromStringList(arguments);
    environment->bridgePath = resolveBridgePath(context, lora);
    return true;
}

bool allowedOperations(const QString& scope)
{
    return scope == QStringLiteral("lora") || scope == QStringLiteral("model")
        || scope == QStringLiteral("clip") || scope == QStringLiteral("vae");
}

bool knownOperation(const QString& scope, const QString& operation)
{
    static const QStringList loraOperations{
        QStringLiteral("describe"), QStringLiteral("library"), QStringLiteral("previews"),
        QStringLiteral("cover"), QStringLiteral("covers"), QStringLiteral("preset-read"),
        QStringLiteral("apply"), QStringLiteral("sync"), QStringLiteral("prepare-folder"),
        QStringLiteral("lora"), QStringLiteral("category"), QStringLiteral("preset"),
        QStringLiteral("delete"), QStringLiteral("delete-empty-category"),
        QStringLiteral("delete-lora-file"), QStringLiteral("relink"),
        QStringLiteral("organize"), QStringLiteral("organize-preview"),
    };
    static const QStringList modelOperations{
        QStringLiteral("describe"), QStringLiteral("library"), QStringLiteral("cover"),
        QStringLiteral("covers"), QStringLiteral("prepare-folder"), QStringLiteral("model"),
        QStringLiteral("category"),
    };
    return scope == QStringLiteral("lora")
        ? loraOperations.contains(operation)
        : modelOperations.contains(operation);
}

bool requiresConfirmation(const QString& scope, const QString& operation)
{
    if (scope != QStringLiteral("lora")) {
        return operation == QStringLiteral("model") || operation == QStringLiteral("category")
            || operation == QStringLiteral("covers");
    }
    return operation == QStringLiteral("lora") || operation == QStringLiteral("category")
        || operation == QStringLiteral("preset") || operation == QStringLiteral("delete")
        || operation == QStringLiteral("delete-empty-category")
        || operation == QStringLiteral("delete-lora-file") || operation == QStringLiteral("relink")
        || operation == QStringLiteral("organize") || operation == QStringLiteral("organize-preview");
}

bool environmentMatches(const DispatchScope& scope, const QString& profileIdValue)
{
    return !scope.environmentId.isEmpty() && profileIdValue == scope.environmentId;
}

QJsonObject resultExtra(const cj::business::models::ServiceResult& result)
{
    return QJsonObject{
        {QStringLiteral("result"), result.result.isUndefined() ? QJsonValue::Null : result.result},
        {QStringLiteral("error"), result.error},
        {QStringLiteral("code"), result.code},
        {QStringLiteral("mode"), cj::business::models::serviceModeName(result.mode).toLower()},
        {QStringLiteral("identity"), result.identity.isUndefined() ? QJsonValue::Null : result.identity},
        {QStringLiteral("uncertainWrite"), result.uncertainWrite},
    };
}

QJsonObject emitModelFailure(const DispatchScope& scope, const QString& type,
    const QString& code, const QString& message)
{
    QJsonObject extra{
        {QStringLiteral("result"), QJsonValue::Null},
        {QStringLiteral("error"), message},
        {QStringLiteral("code"), code},
        {QStringLiteral("mode"), QStringLiteral("error")},
        {QStringLiteral("identity"), QJsonValue::Null},
    };
    scope.publishEvent(modelEvent(type, scope, false, extra));
    QJsonObject response = failure(code, message);
    response.insert(QStringLiteral("type"), type);
    return response;
}

} // namespace

QJsonObject Impl::handleLora(const DispatchScope& scope, const cj::native::BusinessContext& context)
{
    const QJsonObject& payload = context.request.payload;
    const QString scopeNameValue = stringValue(payload, QStringLiteral("scope"), QStringLiteral("lora"));
    const QString type = scopeNameValue == QStringLiteral("lora")
        ? QStringLiteral("lora.result") : QStringLiteral("model.result");
    if (!allowedOperations(scopeNameValue))
        return emitModelFailure(scope, type, QStringLiteral("invalid_scope"),
            QStringLiteral("模型库类型无效。"));
    cj::business::models::LibraryScope libraryScope = cj::business::models::LibraryScope::Lora;
    if (!cj::business::models::parseScope(scopeNameValue, &libraryScope))
        return emitModelFailure(scope, type, QStringLiteral("invalid_scope"),
            QStringLiteral("模型库类型无效。"));

    if (scope.requestId.isEmpty() || scope.requestId.size() > 128)
        return emitModelFailure(scope, type, QStringLiteral("invalid_request"),
            QStringLiteral("模型资料请求标识无效。"));
    if (scope.environmentId.isEmpty())
        return emitModelFailure(scope, type, QStringLiteral("environment_mismatch"),
            QStringLiteral("模型资料请求缺少环境标识。"));

    const QString operation = stringValue(payload, QStringLiteral("operation"));
    if (!knownOperation(scopeNameValue, operation))
        return emitModelFailure(scope, type, QStringLiteral("invalid_operation"),
            QStringLiteral("未知的模型资料操作：") + operation);

    const QJsonObject profile = profileForContext(context);
    if (profile.isEmpty() || !environmentMatches(scope, profileId(profile)))
        return emitModelFailure(scope, type, QStringLiteral("environment_mismatch"),
            QStringLiteral("当前环境已切换；未执行此操作，请返回原环境恢复草稿。"));

    const bool write = cj::business::models::isWriteOperation(operation);
    const QJsonValue expectedIdentity = valueInsensitive(payload, QStringLiteral("expectedIdentity"));
    const bool hasExpectedIdentity = expectedIdentity.isObject();
    if (write && operation != QStringLiteral("prepare-folder") && !hasExpectedIdentity)
        return emitModelFailure(scope, type, QStringLiteral("invalid_request"),
            QStringLiteral("请先读取当前资料库，再保存资料；草稿仍保留。"));
    if (write && requiresConfirmation(scopeNameValue, operation)
        && !boolValue(payload, QStringLiteral("confirmed"), false))
        return emitModelFailure(scope, type, QStringLiteral("invalid_request"),
            QStringLiteral("请先确认本次资料及本地目录变更。"));

    cj::business::models::BridgeEnvironment environment;
    QString environmentError;
    if (!buildEnvironment(context, scopeNameValue == QStringLiteral("lora"), &environment,
            &environmentError))
        return emitModelFailure(scope, type, QStringLiteral("invalid_environment"), environmentError);
    if (environment.id != scope.environmentId)
        return emitModelFailure(scope, type, QStringLiteral("environment_mismatch"),
            QStringLiteral("环境配置已切换或修改；未执行此操作，请返回原环境恢复草稿。"));

    WriteLease writeLease;
    if (write) {
        writeLease = acquireWriteLease(context, scopeNameValue != QStringLiteral("lora"));
        if (!writeLease.held)
            return emitModelFailure(scope, type, QStringLiteral("server_running"), writeLease.error);
    }

    const bool leaseHeld = writeLease.held;
    cj::business::models::DefaultProcessPort process;
    cj::business::models::DefaultHttpPort http;
    cj::business::models::LocalEnvironment localEnvironment([leaseHeld] { return leaseHeld; });
    cj::business::models::ServiceOptions options;
    options.requireExpectedIdentityForLoraWrites = true;

    std::lock_guard modelLock(modelMutex);
    cj::business::models::ModelsService service(process, http, localEnvironment, options);
    cj::business::models::BridgeRequest request;
    request.environmentId = environment.id;
    request.operation = operation;
    request.body = pathOrObject(payload, QStringLiteral("body"));
    request.query = pathOrObject(payload, QStringLiteral("query"));
    if (request.query.value(QStringLiteral("scope")).isUndefined()
        && scopeNameValue != QStringLiteral("lora"))
        request.query.insert(QStringLiteral("scope"), scopeNameValue);
    const QJsonValue bodyScope = valueInsensitive(request.body, QStringLiteral("scope"));
    if (bodyScope.isString()) {
        const QString bodyScopeName = bodyScope.toString().trimmed();
        const bool matchesModelCategory = scopeNameValue != QStringLiteral("lora")
            && bodyScopeName == QStringLiteral("model");
        if (bodyScopeName != scopeNameValue && !matchesModelCategory) {
            return emitModelFailure(scope, type, QStringLiteral("invalid_scope"),
                QStringLiteral("请求体中的模型库类型与顶层 scope 不一致。"));
        }
    } else if (!bodyScope.isUndefined() && !bodyScope.isNull()) {
        return emitModelFailure(scope, type, QStringLiteral("invalid_scope"),
            QStringLiteral("请求体中的模型库类型无效。"));
    }
    if (hasExpectedIdentity)
        request.expectedIdentity = expectedIdentity;
    request.offlineAllowed = true;

    cj::business::models::ServiceResult serviceResult;
    try {
        serviceResult = service.execute(environment, request, scope.flag.get());
    } catch (const std::exception& error) {
        return emitModelFailure(scope, type, QStringLiteral("request_error"),
            QString::fromUtf8(error.what()));
    }

    // Model libraries missing shared folders are completed lazily, matching
    // the legacy host, but only while the environment is provably stopped.
    if (serviceResult.ok && scopeNameValue != QStringLiteral("lora")
        && operation == QStringLiteral("library") && serviceResult.result.isObject()) {
        const QJsonObject libraryResult = serviceResult.result.toObject();
        if (libraryResult.value(QStringLiteral("missingFolders")).toBool(false)
            && !scope.cancelled()) {
            WriteLease prepareLease = acquireWriteLease(context, true);
            if (prepareLease.held) {
                const QJsonValue category = valueInsensitive(request.query, QStringLiteral("category"));
                const cj::business::models::ServiceResult prepared = service.prepareFolder(
                    environment, libraryScope,
                    category.isUndefined() ? QJsonValue::Null : category,
                    serviceResult.identity, true, scope.flag.get());
                if (!prepared.ok)
                    scope.logLine(QStringLiteral("模型列表已读取，未补齐共享分类目录：") + prepared.error);
            }
        }
    }

    const QJsonObject event = modelEvent(type, scope, serviceResult.ok, resultExtra(serviceResult));
    scope.publishEvent(event);

    QJsonObject response{
        {QStringLiteral("ok"), serviceResult.ok},
        {QStringLiteral("result"), serviceResult.result.isUndefined() ? QJsonValue::Null : serviceResult.result},
        {QStringLiteral("error"), serviceResult.error},
        {QStringLiteral("code"), serviceResult.code},
        {QStringLiteral("mode"), cj::business::models::serviceModeName(serviceResult.mode).toLower()},
        {QStringLiteral("identity"), serviceResult.identity.isUndefined() ? QJsonValue::Null : serviceResult.identity},
        {QStringLiteral("event"), event},
    };
    return response;
}

QJsonObject Impl::handleModelsMove(const DispatchScope& scope, const cj::native::BusinessContext& context)
{
    const QJsonObject& payload = context.request.payload;
    const QString scopeNameValue = stringValue(payload, QStringLiteral("scope"));
    if (!allowedOperations(scopeNameValue))
        return failure(QStringLiteral("invalid_scope"), QStringLiteral("模型库类型无效。"));
    cj::business::models::LibraryScope libraryScope = cj::business::models::LibraryScope::Lora;
    if (!cj::business::models::parseScope(scopeNameValue, &libraryScope))
        return failure(QStringLiteral("invalid_scope"), QStringLiteral("模型库类型无效。"));

    QStringList files = stringListValue(payload, QStringLiteral("files"));
    if (files.isEmpty())
        files = stringListValue(payload, QStringLiteral("paths"));
    if (files.size() < 1 || files.size() > 100)
        return failure(QStringLiteral("invalid_request"),
            QStringLiteral("每次请拖入 1 到 100 个模型文件。"));

    const QJsonObject profile = profileForContext(context);
    if (profile.isEmpty() || !environmentMatches(scope, profileId(profile)))
        return failure(QStringLiteral("environment_mismatch"),
            QStringLiteral("当前环境已切换或正在执行任务，请稍后再试。"));
    const QJsonValue expectedIdentity = valueInsensitive(payload, QStringLiteral("expectedIdentity"));
    if (!expectedIdentity.isObject())
        return failure(QStringLiteral("invalid_request"),
            QStringLiteral("请先读取当前资料库，再导入模型文件。"));

    WriteLease lease = acquireWriteLease(context, true);
    if (!lease.held)
        return failure(QStringLiteral("server_running"), lease.error);

    cj::business::models::BridgeEnvironment environment;
    QString environmentError;
    if (!buildEnvironment(context, scopeNameValue == QStringLiteral("lora"), &environment,
            &environmentError))
        return failure(QStringLiteral("invalid_environment"), environmentError);

    cj::business::models::DefaultProcessPort process;
    cj::business::models::DefaultHttpPort http;
    cj::business::models::LocalEnvironment localEnvironment([lease = lease.held] {
        return lease;
    });
    cj::business::models::ModelsService service(process, http, localEnvironment, {});
    cj::business::models::FileMoveBatch batch;
    const QString category = stringValue(payload, QStringLiteral("category"));

    std::lock_guard modelLock(modelMutex);
    const cj::business::models::ServiceResult serviceResult = service.moveDroppedFiles(
        environment, libraryScope, context.paths.installationRoot, category,
        expectedIdentity, files, batch, scope.flag.get());

    QJsonArray outcomes;
    for (const cj::business::models::FileMoveOutcome& outcome : batch.outcomes) {
        outcomes.append(QJsonObject{
            {QStringLiteral("source"), outcome.source},
            {QStringLiteral("destination"), outcome.destination},
            {QStringLiteral("moved"), outcome.moved},
            {QStringLiteral("error"), outcome.error},
        });
    }
    QStringList failures;
    for (const cj::business::models::FileMoveOutcome& outcome : batch.outcomes) {
        if (!outcome.moved)
            failures.append(QFileInfo(outcome.source).fileName() + QStringLiteral(" · ") + outcome.error);
    }
    // Keep the legacy toast as well as the machine-readable models.moved event.
    QString toastMessage = QStringLiteral("已移动 %1/%2 个文件。").arg(batch.moved).arg(files.size());
    if (!failures.isEmpty())
        toastMessage += failures.mid(0, 3).join(QStringLiteral("，"));
    scope.publishEvent(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("toast")},
        {QStringLiteral("requestId"), scope.requestId},
        {QStringLiteral("message"), toastMessage},
    });

    QJsonObject movedEvent = baseEvent(QStringLiteral("models.moved"), scope.requestId);
    movedEvent.insert(QStringLiteral("environmentId"), scope.environmentId);
    movedEvent.insert(QStringLiteral("scope"), scopeNameValue);
    movedEvent.insert(QStringLiteral("category"), category);
    movedEvent.insert(QStringLiteral("ok"), serviceResult.ok);
    movedEvent.insert(QStringLiteral("moved"), batch.moved);
    movedEvent.insert(QStringLiteral("outcomes"), outcomes);
    if (!serviceResult.ok) {
        movedEvent.insert(QStringLiteral("error"), serviceResult.error);
        movedEvent.insert(QStringLiteral("code"), serviceResult.code);
    }
    scope.publishEvent(movedEvent);

    QJsonObject response{
        {QStringLiteral("ok"), serviceResult.ok},
        {QStringLiteral("moved"), batch.moved},
        {QStringLiteral("outcomes"), outcomes},
        {QStringLiteral("error"), serviceResult.error},
        {QStringLiteral("code"), serviceResult.code},
    };
    return response;
}

} // namespace cj::business::route::detail
