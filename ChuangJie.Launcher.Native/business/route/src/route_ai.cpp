#include "business_router_impl.hpp"

#include <QDir>
#include <QJsonArray>

namespace cj::business::route::detail {
namespace {

struct AiCall final {
    cj::ai::AiError error;
    QJsonObject result;
};

QString aiSettingsPath(const cj::native::BusinessContext& context)
{
    if (!context.paths.settingsPath.trimmed().isEmpty())
        return context.paths.settingsPath;
    QString dataRoot = context.paths.dataRoot;
    if (dataRoot.isEmpty())
        dataRoot = QDir(context.paths.installationRoot).filePath(QStringLiteral("data"));
    return QDir(dataRoot).filePath(QStringLiteral("settings.json"));
}

QJsonObject emitAiFailure(const DispatchScope& scope, const QString& type,
    const QString& code, const QString& message)
{
    QJsonObject event = baseEvent(type, scope.requestId);
    event.insert(QStringLiteral("ok"), false);
    event.insert(QStringLiteral("error"), message);
    event.insert(QStringLiteral("code"), code);
    if (type == QStringLiteral("aiModels"))
        event.insert(QStringLiteral("models"), QJsonArray{});
    if (type == QStringLiteral("aiChatResult")) {
        event.insert(QStringLiteral("content"), QString());
        event.insert(QStringLiteral("completionTokens"), 0);
        event.insert(QStringLiteral("tokensEstimated"), false);
        event.insert(QStringLiteral("elapsedMs"), 0);
    }
    if (type == QStringLiteral("aiTestResult")) {
        event.insert(QStringLiteral("message"), message);
        event.insert(QStringLiteral("elapsedMs"), 0);
    }
    scope.publishEvent(event);
    QJsonObject response = failure(code, message);
    response.insert(QStringLiteral("event"), event);
    return response;
}

QJsonObject aiEventFromResult(const QString& type, const QString& requestId,
    const QJsonObject& result, const cj::ai::AiError& error)
{
    QJsonObject event = baseEvent(type, requestId);
    for (auto it = result.begin(); it != result.end(); ++it)
        event.insert(it.key(), it.value());
    if (!event.contains(QStringLiteral("ok")))
        event.insert(QStringLiteral("ok"), error.ok);
    if (!error.ok && !event.contains(QStringLiteral("error")))
        event.insert(QStringLiteral("error"), error.message);
    if (type == QStringLiteral("aiModels") && !event.contains(QStringLiteral("models")))
        event.insert(QStringLiteral("models"), QJsonArray{});
    if (type == QStringLiteral("aiTestResult") && !event.contains(QStringLiteral("message")))
        event.insert(QStringLiteral("message"), error.ok ? QStringLiteral("测试成功") : error.message);
    if (type == QStringLiteral("aiTestResult") && !event.contains(QStringLiteral("elapsedMs")))
        event.insert(QStringLiteral("elapsedMs"), 0);
    return event;
}

} // namespace

QJsonObject Impl::handleAi(const DispatchScope& scope, const cj::native::BusinessContext& context)
{
    const QJsonObject& payload = context.request.payload;
    if (scope.requestId.isEmpty() || scope.requestId.size() > 128)
        return emitAiFailure(scope, QStringLiteral("aiConfigs"),
            QStringLiteral("invalid_request"), QStringLiteral("AI 请求缺少编号。"));

    const QString& command = scope.command;
    QString eventType = QStringLiteral("aiConfigs");
    if (command == QStringLiteral("ai.models.list"))
        eventType = QStringLiteral("aiModels");
    else if (command == QStringLiteral("ai.config.test"))
        eventType = QStringLiteral("aiTestResult");
    else if (command == QStringLiteral("ai.chat"))
        eventType = QStringLiteral("aiChatResult");

    if (command == QStringLiteral("ai.configs.save")
        && !valueInsensitive(payload, QStringLiteral("configs")).isArray())
        return emitAiFailure(scope, eventType, QStringLiteral("invalid_content"),
            QStringLiteral("AI 配置列表格式无效。"));
    if ((command == QStringLiteral("ai.models.list") || command == QStringLiteral("ai.config.test"))
        && !valueInsensitive(payload, QStringLiteral("config")).isObject())
        return emitAiFailure(scope, eventType, QStringLiteral("invalid_content"),
            QStringLiteral("AI 测试配置格式无效。"));
    if (command == QStringLiteral("ai.chat")
        && (!valueInsensitive(payload, QStringLiteral("messages")).isArray()
            || stringValue(payload, QStringLiteral("configId")).isEmpty()))
        return emitAiFailure(scope, eventType, QStringLiteral("invalid_content"),
            QStringLiteral("对话消息或配置标识无效。"));

    WriteLease lease;
    if (command == QStringLiteral("ai.configs.save")) {
        lease = acquireWriteLease(context, false);
        if (!lease.held)
            return emitAiFailure(scope, eventType, QStringLiteral("busy"), lease.error);
    }

    const QString settingsPath = aiSettingsPath(context);
    const std::shared_ptr<std::atomic_bool> cancel = scope.flag;
    AiCall call = qt().invoke([command, payload, settingsPath, cancel]() -> AiCall {
        AiCall outcome;
        cj::ai::AiService service(settingsPath);
        if (command == QStringLiteral("ai.configs.get"))
            outcome.error = service.readConfigs(&outcome.result);
        else if (command == QStringLiteral("ai.configs.save"))
            outcome.error = service.saveConfigs(payload, &outcome.result);
        else if (command == QStringLiteral("ai.models.list"))
            outcome.error = service.listModels(payload, &outcome.result, cancel.get());
        else if (command == QStringLiteral("ai.config.test"))
            outcome.error = service.testConfig(payload, &outcome.result, cancel.get());
        else if (command == QStringLiteral("ai.chat"))
            outcome.error = service.chat(payload, &outcome.result, cancel.get());
        else
            outcome.error = cj::ai::AiError{QStringLiteral("unsupported_command"),
                QStringLiteral("未知的 AI 命令。"), false};
        return outcome;
    });

    QJsonObject event = aiEventFromResult(eventType, scope.requestId, call.result, call.error);
    if (!call.error.ok && event.value(QStringLiteral("ok")).toBool(true))
        event.insert(QStringLiteral("ok"), false);
    if (!call.error.ok)
        event.insert(QStringLiteral("code"), call.error.code);
    scope.publishEvent(event);
    return event;
}

QJsonObject Impl::handleAiAgents(const DispatchScope& scope, const cj::native::BusinessContext& context)
{
    const QJsonObject& payload = context.request.payload;
    if (scope.requestId.isEmpty() || scope.requestId.size() > 128)
        return emitAiFailure(scope, QStringLiteral("aiAgents"),
            QStringLiteral("invalid_request"), QStringLiteral("AI 请求缺少编号。"));

    const QString& command = scope.command;
    const bool write = command == QStringLiteral("ai.agents.save")
        || command == QStringLiteral("ai.agents.delete")
        || command == QStringLiteral("ai.agents.message")
        || command == QStringLiteral("ai.templates.save")
        || command == QStringLiteral("ai.templates.delete")
        || command == QStringLiteral("ai.agents.importLocalStorage");
    WriteLease lease;
    if (write) {
        lease = acquireWriteLease(context, false);
        if (!lease.held)
            return emitAiFailure(scope, QStringLiteral("aiAgents"),
                QStringLiteral("busy"), lease.error);
    }

    const QString root = context.paths.installationRoot;
    const QString dataRoot = context.paths.dataRoot;
    struct AgentCall final {
        cj::ai::AiError error;
        QString type;
        QJsonObject result;
    };
    AgentCall call = qt().invoke([command, payload, root, dataRoot]() -> AgentCall {
        AgentCall outcome;
        cj::ai::AiAgentStore store = dataRoot.trimmed().isEmpty()
            ? cj::ai::AiAgentStore(root) : cj::ai::AiAgentStore(root, dataRoot);
        if (command == QStringLiteral("ai.agents.list")) {
            outcome.type = QStringLiteral("aiAgentConversations");
            outcome.error = store.listConversations(&outcome.result);
        } else if (command == QStringLiteral("ai.agents.get")) {
            outcome.type = QStringLiteral("aiAgent");
            cj::ai::AiConversation conversation;
            outcome.error = store.getConversation(
                stringValue(payload, QStringLiteral("id")), &conversation);
            if (outcome.error.ok)
                outcome.result.insert(QStringLiteral("conversation"),
                    cj::ai::AiPolicy::conversationToJson(conversation));
        } else if (command == QStringLiteral("ai.agents.save")) {
            outcome.type = QStringLiteral("aiAgent");
            QJsonObject body = objectValue(payload, QStringLiteral("conversation"));
            if (body.isEmpty())
                body = payload;
            cj::ai::AiConversation conversation;
            outcome.error = store.upsertConversation(body, &conversation);
            if (outcome.error.ok)
                outcome.result.insert(QStringLiteral("conversation"),
                    cj::ai::AiPolicy::conversationToJson(conversation));
        } else if (command == QStringLiteral("ai.agents.delete")) {
            outcome.type = QStringLiteral("aiAgentDeleted");
            bool removed = false;
            outcome.error = store.deleteConversation(
                stringValue(payload, QStringLiteral("id")), &removed);
            outcome.result.insert(QStringLiteral("removed"), removed);
        } else if (command == QStringLiteral("ai.agents.message")) {
            outcome.type = QStringLiteral("aiAgent");
            const QString conversationId = stringValue(payload, QStringLiteral("conversationId"));
            QJsonObject message = objectValue(payload, QStringLiteral("message"));
            if (message.isEmpty())
                message = objectValue(payload, QStringLiteral("body"));
            cj::ai::AiConversation conversation;
            outcome.error = store.appendMessage(conversationId, message, &conversation);
            if (outcome.error.ok)
                outcome.result.insert(QStringLiteral("conversation"),
                    cj::ai::AiPolicy::conversationToJson(conversation));
        } else if (command == QStringLiteral("ai.templates.list")) {
            outcome.type = QStringLiteral("aiTemplates");
            QVector<cj::ai::AiPromptTemplate> templates;
            outcome.error = store.loadTemplates(&templates);
            QJsonArray items;
            for (const cj::ai::AiPromptTemplate& item : templates)
                items.append(cj::ai::AiPolicy::templateToJson(item));
            outcome.result.insert(QStringLiteral("templates"), items);
        } else if (command == QStringLiteral("ai.templates.save")) {
            outcome.type = QStringLiteral("aiTemplate");
            QJsonObject body = objectValue(payload, QStringLiteral("template"));
            if (body.isEmpty())
                body = payload;
            cj::ai::AiPromptTemplate promptTemplate;
            outcome.error = store.upsertTemplate(body, &promptTemplate);
            if (outcome.error.ok)
                outcome.result.insert(QStringLiteral("template"),
                    cj::ai::AiPolicy::templateToJson(promptTemplate));
        } else if (command == QStringLiteral("ai.templates.delete")) {
            outcome.type = QStringLiteral("aiTemplateDeleted");
            bool removed = false;
            outcome.error = store.deleteTemplate(
                stringValue(payload, QStringLiteral("id")), &removed);
            outcome.result.insert(QStringLiteral("removed"), removed);
        } else if (command == QStringLiteral("ai.agents.importLocalStorage")) {
            outcome.type = QStringLiteral("aiAgentsImported");
            outcome.error = store.importLocalStorage(payload, &outcome.result);
        } else if (command == QStringLiteral("ai.agents.exportLocalStorage")) {
            outcome.type = QStringLiteral("aiAgentsExported");
            outcome.error = store.exportLocalStorage(&outcome.result);
        } else {
            outcome.type = QStringLiteral("aiAgents");
            outcome.error = cj::ai::AiError{QStringLiteral("unsupported_command"),
                QStringLiteral("未知的 AI 智能体命令。"), false};
        }
        return outcome;
    });

    QJsonObject event = baseEvent(call.type, scope.requestId);
    for (auto it = call.result.begin(); it != call.result.end(); ++it)
        event.insert(it.key(), it.value());
    event.insert(QStringLiteral("ok"), call.error.ok);
    if (!call.error.ok) {
        event.insert(QStringLiteral("error"), call.error.message);
        event.insert(QStringLiteral("code"), call.error.code);
    }
    scope.publishEvent(event);
    return event;
}

} // namespace cj::business::route::detail
