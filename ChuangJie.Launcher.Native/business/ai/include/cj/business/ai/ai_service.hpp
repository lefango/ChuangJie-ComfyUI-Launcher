#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QString>
#include <QVector>

#include <atomic>
#include <functional>
#include <optional>

namespace cj::ai {

struct AiError {
    QString code;
    QString message;
    bool ok = true;
};

struct AiProviderConfig {
    QString id;
    QString name;
    QString apiBase;
    QString model;
    QString apiKey;
    int timeout = 30;
    int maxTokens = 2048;
    double temperature = 0.7;
    QString systemPrompt;
    bool enabled = true;
};

struct AiProviderView {
    QString id;
    QString name;
    QString apiBase;
    QString model;
    int timeout = 30;
    int maxTokens = 2048;
    double temperature = 0.7;
    QString systemPrompt;
    bool enabled = true;
    bool apiKeySet = false;
};

struct AiSettings {
    QVector<AiProviderConfig> configs;
    std::optional<QString> defaultId;
};

struct AiChatMessage {
    QString role;
    QString content;
};

struct AiRequestOutcome {
    bool ok = false;
    QString content;
    QString error;
    int completionTokens = 0;
    bool tokensEstimated = false;
    qint64 elapsedMs = 0;
    QVector<QString> models;
};

struct AiConversationMessage {
    QString id;
    QString role;
    QString content;
    qint64 createdAt = 0;
};

struct AiConversation {
    QString id;
    QString title;
    QVector<AiConversationMessage> messages;
    qint64 createdAt = 0;
    qint64 updatedAt = 0;
};

struct AiPromptTemplate {
    QString id;
    QString name;
    QString category;
    QString content;
};

struct AiWorkspace {
    QVector<AiConversation> conversations;
    QString activeId;
};

struct AiUsageStats {
    QString conversationId;
    int tokens = 0;
    qint64 elapsedMs = 0;
    double tokensPerSecond = 0.0;
    bool estimated = false;
};

class AiPolicy final {
public:
    static constexpr int MaxConfigs = 50;
    static constexpr int MaxTemplatePromptLength = 20'000;
    static constexpr int MaxConversationMessages = 100;
    static constexpr int MaxConversationMessageLength = 20'000;
    static constexpr int MaxConversationContextLength = 200'000;
    static constexpr int MaxTemplates = 100;
    static constexpr int MaxTemplateNameLength = 100;
    static constexpr int MaxTemplateCategoryLength = 40;
    static constexpr const char* WorkspaceStorageKey = "chuangjie.agents.workspace.v1";
    static constexpr const char* TemplateStorageKey = "chuangjie.agents.prompt-templates.v1";

    static AiError materialize(const QJsonObject& input, const AiProviderConfig* previous,
        AiProviderConfig* config);
    static AiError merge(const AiSettings& existing, const QVector<QJsonObject>& inputs,
        const QString& defaultId, AiSettings* merged);
    static AiError reusePreviousKey(const QJsonObject& input, const AiProviderConfig* previous,
        AiProviderConfig* config);
    static AiError resolveEndpoint(const QString& apiBase, QString* endpoint);
    static AiError resolveModelsEndpoint(const QString& apiBase, QString* endpoint);
    static AiError normalizeMessages(const QVector<AiChatMessage>& messages,
        QVector<AiChatMessage>* normalized);
    static AiError normalizeTemplatePrompt(const QString& prompt, std::optional<QString>* normalized);
    static int estimateTokens(const QString& text);
    static QString redact(const QString& value, const QString& apiKey);
    static QJsonObject viewJson(const AiSettings& settings);
    static AiError settingsFromJson(const QJsonObject& root, AiSettings* settings);
    static QJsonObject settingsToJson(const AiSettings& settings);
    static AiError normalizeConversation(const QJsonObject& input, AiConversation* conversation);
    static AiError normalizeTemplate(const QJsonObject& input, AiPromptTemplate* promptTemplate);
    static QJsonObject conversationToJson(const AiConversation& conversation);
    static QJsonObject templateToJson(const AiPromptTemplate& promptTemplate);
};

class AiSettingsStore final {
public:
    explicit AiSettingsStore(const QString& settingsPath);

    QString settingsPath() const { return settingsPath_; }
    QString settingsLockPath() const;
    AiError load(AiSettings* settings, QJsonObject* legacyLocalAi = nullptr) const;
    AiError save(const AiSettings& settings);
    AiError saveMerged(const QVector<QJsonObject>& inputs, const QString& defaultId,
        AiSettings* committed, QJsonObject* view);
    AiError testConnection(const AiProviderConfig& probe, AiRequestOutcome* outcome,
        std::atomic_bool* cancel = nullptr) const;
    AiError listModels(const AiProviderConfig& probe, AiRequestOutcome* outcome,
        std::atomic_bool* cancel = nullptr) const;

    void setProxy(const QNetworkProxy& proxy) { proxy_ = proxy; }
    void setRequestHandlerForTests(std::function<AiError(const QString&, const QByteArray&,
        QByteArray*, int*, QNetworkReply::NetworkError, QString*)> handler)
    {
        requestHandler_ = std::move(handler);
    }

private:
    friend class AiService;
    AiError performRequest(const QByteArray& method, const QString& url,
        const QByteArray& body, const QString& apiKey, int timeoutSeconds,
        QByteArray* responseBody, int* statusCode, std::atomic_bool* cancel = nullptr) const;
    AiError readDocument(AiSettings* settings, QJsonObject* root, bool* exists) const;

    QString settingsPath_;
    QNetworkProxy proxy_ = QNetworkProxy(QNetworkProxy::DefaultProxy);
    std::function<AiError(const QString&, const QByteArray&, QByteArray*, int*,
        QNetworkReply::NetworkError, QString*)> requestHandler_;
};

class AiAgentStore final {
public:
    explicit AiAgentStore(const QString& installationRoot);
    // Explicit data root for installations that keep user data outside the
    // portable installation directory. The AI workspace lives in <dataRoot>/ai.
    AiAgentStore(const QString& installationRoot, const QString& dataRoot);

    QString storageDirectory() const { return storageDirectory_; }
    QString workspacePath() const;
    QString templatesPath() const;

    AiError loadWorkspace(AiWorkspace* workspace) const;
    AiError saveWorkspace(const AiWorkspace& workspace) const;
    AiError listConversations(QJsonObject* result) const;
    AiError getConversation(const QString& id, AiConversation* conversation) const;
    AiError upsertConversation(const QJsonObject& body, AiConversation* conversation) const;
    AiError deleteConversation(const QString& id, bool* removed) const;
    AiError appendMessage(const QString& conversationId, const QJsonObject& message,
        AiConversation* conversation) const;

    AiError loadTemplates(QVector<AiPromptTemplate>* templates) const;
    AiError saveTemplates(const QVector<AiPromptTemplate>& templates) const;
    AiError upsertTemplate(const QJsonObject& body, AiPromptTemplate* promptTemplate) const;
    AiError deleteTemplate(const QString& id, bool* removed) const;

    AiError importLocalStorage(const QJsonObject& payload, QJsonObject* result) const;
    AiError exportLocalStorage(QJsonObject* payload) const;

private:
    QString storageDirectory_;
};

class AiService final {
public:
    explicit AiService(const QString& settingsPath);

    AiError readConfigs(QJsonObject* result) const;
    AiError saveConfigs(const QJsonObject& payload, QJsonObject* result);
    AiError listModels(const QJsonObject& payload, QJsonObject* result) const;
    AiError listModels(const QJsonObject& payload, QJsonObject* result,
        std::atomic_bool* cancel) const;
    AiError testConfig(const QJsonObject& payload, QJsonObject* result) const;
    AiError chat(const QJsonObject& payload, QJsonObject* result) const;
    AiError testConfig(const QJsonObject& payload, QJsonObject* result,
        std::atomic_bool* cancel) const;
    AiError chat(const QJsonObject& payload, QJsonObject* result,
        std::atomic_bool* cancel) const;
    AiError chatWithProvider(const AiProviderConfig& config, const QVector<AiChatMessage>& messages,
        const QString& templatePrompt, AiRequestOutcome* outcome,
        std::atomic_bool* cancel = nullptr) const;
    AiError recordUsage(const QString& conversationId, const AiRequestOutcome& outcome) const;
    AiError usageStats(const QString& conversationId, AiUsageStats* stats) const;

    AiSettingsStore& settingsStore() { return store_; }
    const AiSettingsStore& settingsStore() const { return store_; }

private:
    AiError resolveProvider(const QJsonObject& payload, AiProviderConfig* provider,
        bool allowFallback) const;
    AiError requestChat(const AiProviderConfig& config, const QVector<AiChatMessage>& messages,
        const QString& templatePrompt, AiRequestOutcome* outcome,
        std::atomic_bool* cancel) const;

    AiSettingsStore store_;
};

} // namespace cj::ai
