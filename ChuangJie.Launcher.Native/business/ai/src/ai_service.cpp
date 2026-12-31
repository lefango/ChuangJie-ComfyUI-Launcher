#include "cj/business/ai/ai_service.hpp"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLockFile>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace cj::ai {
namespace {

constexpr qint64 MaxRequestBodyBytes = 256 * 1024;
constexpr qint64 MaxLocalStorageImportBytes = 16LL * 1024 * 1024;

AiError failure(const QString& code, const QString& message)
{
    return AiError{code, message, false};
}

QString jsonString(const QJsonObject& object, const QString& name, const QString& fallback = {})
{
    if (object.contains(name))
        return object.value(name).isString() ? object.value(name).toString() : fallback;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0)
            return it.value().isString() ? it.value().toString() : fallback;
    }
    return fallback;
}

QJsonValue jsonValue(const QJsonObject& object, const QString& name)
{
    if (object.contains(name))
        return object.value(name);
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0)
            return it.value();
    }
    return {};
}

QString cutText(QString value, int maximum)
{
    value = value.trimmed();
    if (value.size() <= maximum)
        return value;
    int length = maximum;
    if (length > 0 && value.at(length - 1).isHighSurrogate())
        --length;
    return value.left(length);
}

bool isCjk(QChar value)
{
    const ushort code = value.unicode();
    return (code >= 0x4E00 && code <= 0x9FFF) || (code >= 0x3400 && code <= 0x4DBF)
        || (code >= 0xF900 && code <= 0xFAFF);
}

QByteArray readAll(const QString& path, AiError* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = failure(QStringLiteral("io_error"), QStringLiteral("无法读取 AI 数据文件。"));
        return {};
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        *error = failure(QStringLiteral("io_error"), QStringLiteral("读取 AI 数据文件失败。"));
        return {};
    }
    return bytes;
}

bool writeJsonAtomic(const QString& path, const QJsonObject& object, QString* error)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        *error = QStringLiteral("无法创建 AI 数据目录。");
        return false;
    }
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = QStringLiteral("无法创建 AI 数据临时文件。");
        return false;
    }
    const QByteArray payload = QJsonDocument(object).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        *error = QStringLiteral("写入 AI 数据失败。");
        return false;
    }
    if (!file.commit()) {
        *error = QStringLiteral("提交 AI 数据失败。");
        return false;
    }
    return true;
}

bool writeJsonAtomic(const QString& path, const QJsonArray& array, QString* error)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        *error = QStringLiteral("无法创建 AI 数据目录。");
        return false;
    }
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = QStringLiteral("无法创建 AI 数据临时文件。");
        return false;
    }
    const QByteArray payload = QJsonDocument(array).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        *error = QStringLiteral("写入 AI 数据失败。");
        return false;
    }
    if (!file.commit()) {
        *error = QStringLiteral("提交 AI 数据失败。");
        return false;
    }
    return true;
}

bool backupExistingFile(const QString& path, QString* error)
{
    const QFileInfo info(path);
    if (!info.exists())
        return true;
    if (!info.isFile()) {
        *error = QStringLiteral("启动器配置路径不是普通文件。");
        return false;
    }
    const QString backup = path + QStringLiteral(".bak");
    QFile::remove(backup);
    if (!QFile::copy(path, backup)) {
        *error = QStringLiteral("无法备份启动器配置。");
        return false;
    }
    return true;
}

QString readErrorDetail(const QByteArray& body)
{
    const QJsonDocument document = QJsonDocument::fromJson(body);
    if (document.isObject()) {
        const QJsonObject root = document.object();
        const QJsonValue error = jsonValue(root, QStringLiteral("error"));
        if (error.isString())
            return cutText(error.toString(), 400);
        if (error.isObject())
            return cutText(jsonString(error.toObject(), QStringLiteral("message")), 400);
        const QString message = jsonString(root, QStringLiteral("message"));
        if (!message.isEmpty())
            return cutText(message, 400);
        return {};
    }
    return cutText(QString::fromUtf8(body), 400);
}

QString readMessageContent(const QJsonValue& message)
{
    if (!message.isObject())
        return {};
    const QJsonValue content = jsonValue(message.toObject(), QStringLiteral("content"));
    if (content.isString())
        return content.toString().trimmed();
    if (!content.isArray())
        return {};
    QStringList parts;
    for (const QJsonValue& part : content.toArray()) {
        if (part.isString())
            parts.append(part.toString());
        else if (part.isObject())
            parts.append(jsonString(part.toObject(), QStringLiteral("text")));
    }
    return parts.join(QString()).trimmed();
}

QString conversationTitle(const QString& text)
{
    const QString normalized = text.simplified();
    if (normalized.isEmpty())
        return QStringLiteral("新对话");
    return normalized.size() > 30 ? normalized.left(30) + QStringLiteral("…") : normalized;
}

AiError validateConversation(const AiConversation& conversation)
{
    if (conversation.id.trimmed().isEmpty() || conversation.id.size() > 160)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("会话标识无效。"));
    if (conversation.title.size() > 200)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("会话标题过长。"));
    if (conversation.messages.isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("会话至少需要一条消息。"));
    if (conversation.messages.size() > AiPolicy::MaxConversationMessages)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("单个会话最多保留 100 条消息。"));
    QSet<QString> ids;
    qsizetype totalLength = 0;
    for (const AiConversationMessage& message : conversation.messages) {
        if (message.id.trimmed().isEmpty() || message.id.size() > 160 || ids.contains(message.id))
            return failure(QStringLiteral("invalid_content"), QStringLiteral("会话消息标识无效。"));
        ids.insert(message.id);
        if (message.role != QStringLiteral("user") && message.role != QStringLiteral("assistant")
            && message.role != QStringLiteral("error"))
            return failure(QStringLiteral("invalid_content"), QStringLiteral("会话消息角色无效。"));
        if (message.content.trimmed().isEmpty())
            return failure(QStringLiteral("invalid_content"), QStringLiteral("会话消息不能为空。"));
        if (message.content.size() > AiPolicy::MaxConversationMessageLength)
            return failure(QStringLiteral("invalid_content"), QStringLiteral("单条会话消息不能超过 20000 个字符。"));
        totalLength += message.content.size();
        if (totalLength > AiPolicy::MaxConversationContextLength)
            return failure(QStringLiteral("invalid_content"), QStringLiteral("单个会话消息总长度不能超过 200000 个字符。"));
    }
    return {};
}

AiError validateTemplate(const AiPromptTemplate& promptTemplate)
{
    if (promptTemplate.id.trimmed().isEmpty() || promptTemplate.id.size() > 160)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("模板标识无效。"));
    if (promptTemplate.name.trimmed().isEmpty() || promptTemplate.name.size() > AiPolicy::MaxTemplateNameLength)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("模板名称不能为空且不能超过 100 个字符。"));
    if (promptTemplate.category.size() > AiPolicy::MaxTemplateCategoryLength)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("模板分类不能超过 40 个字符。"));
    if (promptTemplate.content.trimmed().isEmpty()
        || promptTemplate.content.size() > AiPolicy::MaxTemplatePromptLength)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("模板内容不能为空且不能超过 20000 个字符。"));
    return {};
}

} // namespace

AiError AiPolicy::materialize(const QJsonObject& input, const AiProviderConfig* previous,
    AiProviderConfig* config)
{
    if (!config)
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("AI 配置目标为空。"));
    AiProviderConfig result;
    result.id = jsonString(input, QStringLiteral("id")).trimmed();
    if (result.id.isEmpty() || result.id.size() > 64)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("AI 配置标识无效。"));
    const QJsonValue keyValue = jsonValue(input, QStringLiteral("apiKey"));
    if (keyValue.isUndefined() || keyValue.isNull())
        result.apiKey = previous ? previous->apiKey : QString();
    else if (keyValue.isString())
        result.apiKey = keyValue.toString().trimmed();
    else
        return failure(QStringLiteral("invalid_content"), QStringLiteral("API 密钥格式无效。"));
    if (result.apiKey.size() > 8192)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("API 密钥过长。"));
    result.name = cutText(jsonString(input, QStringLiteral("name")), 100);
    result.apiBase = cutText(jsonString(input, QStringLiteral("apiBase")), 500);
    result.model = cutText(jsonString(input, QStringLiteral("model")), 200);
    result.timeout = std::clamp(jsonValue(input, QStringLiteral("timeout")).toInt(30), 1, 600);
    result.maxTokens = std::clamp(jsonValue(input, QStringLiteral("maxTokens")).toInt(2048), 1, 1'000'000);
    const double temperature = jsonValue(input, QStringLiteral("temperature")).toDouble(0.7);
    result.temperature = std::round(std::clamp(temperature, 0.0, 2.0) * 10.0) / 10.0;
    result.systemPrompt = cutText(jsonString(input, QStringLiteral("systemPrompt")), 2000);
    const QJsonValue enabled = jsonValue(input, QStringLiteral("enabled"));
    result.enabled = enabled.isUndefined() ? true : enabled.toBool(true);
    *config = std::move(result);
    return {};
}

AiError AiPolicy::merge(const AiSettings& existing, const QVector<QJsonObject>& inputs,
    const QString& defaultId, AiSettings* merged)
{
    if (!merged)
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("AI 配置目标为空。"));
    if (inputs.size() > MaxConfigs)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("在线 AI 配置最多保留 50 个。"));
    QHash<QString, AiProviderConfig> previous;
    for (const AiProviderConfig& config : existing.configs)
        previous.insert(config.id, config);
    QSet<QString> ids;
    AiSettings result;
    for (const QJsonObject& input : inputs) {
        const QString id = jsonString(input, QStringLiteral("id")).trimmed();
        const AiProviderConfig* old = previous.contains(id) ? &previous[id] : nullptr;
        AiProviderConfig config;
        if (auto error = materialize(input, old, &config); !error.ok)
            return error;
        if (auto error = reusePreviousKey(input, old, &config); !error.ok)
            return error;
        const QJsonValue rawKey = jsonValue(input, QStringLiteral("apiKey"));
        if (old && rawKey.isString() && rawKey.toString().trimmed().isEmpty())
            config.apiKey.clear();
        if (ids.contains(config.id))
            return failure(QStringLiteral("invalid_content"), QStringLiteral("AI 配置标识重复。"));
        ids.insert(config.id);
        result.configs.append(std::move(config));
    }
    const QString wanted = defaultId.trimmed();
    const auto selected = std::find_if(result.configs.cbegin(), result.configs.cend(),
        [&](const AiProviderConfig& config) { return config.id == wanted && config.enabled; });
    const auto firstEnabled = std::find_if(result.configs.cbegin(), result.configs.cend(),
        [](const AiProviderConfig& config) { return config.enabled; });
    if (selected != result.configs.cend())
        result.defaultId = selected->id;
    else if (firstEnabled != result.configs.cend())
        result.defaultId = firstEnabled->id;
    *merged = std::move(result);
    return {};
}

AiError AiPolicy::reusePreviousKey(const QJsonObject& input, const AiProviderConfig* previous,
    AiProviderConfig* config)
{
    if (!previous || !config)
        return {};
    const QJsonValue keyValue = jsonValue(input, QStringLiteral("apiKey"));
    // Explicitly sending any string (including empty, which clears the old key)
    // replaces the stored value and never falls back to the previous key.
    if (keyValue.isString())
        return {};
    if (!keyValue.isUndefined() && !keyValue.isNull())
        return {};
    if (previous->apiKey.trimmed().isEmpty())
        return {};
    QString currentEndpoint;
    QString previousEndpoint;
    const bool currentValid = AiPolicy::resolveEndpoint(config->apiBase, &currentEndpoint).ok;
    const bool previousValid = AiPolicy::resolveEndpoint(previous->apiBase, &previousEndpoint).ok;
    if (!currentValid || !previousValid
        || QUrl(currentEndpoint) != QUrl(previousEndpoint))
        return failure(QStringLiteral("invalid_content"),
            QStringLiteral("API 地址已更改，请填写此服务的 API 密钥后再保存或测试。"));
    return {};
}

AiError AiPolicy::resolveEndpoint(const QString& apiBase, QString* endpoint)
{
    const QString trimmed = apiBase.trimmed();
    const QUrl url(trimmed);
    if (trimmed.isEmpty() || !url.isValid()
        || (url.scheme() != QStringLiteral("http") && url.scheme() != QStringLiteral("https"))
        || url.host().trimmed().isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("API 地址必须是有效的 http 或 https 绝对地址。"));
    if (!url.userInfo().isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("API 地址不能包含用户名或密码。"));
    QString path = url.path();
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    if (!path.endsWith(QStringLiteral("/chat/completions"), Qt::CaseInsensitive)) {
        path += path.endsWith(QStringLiteral("/v1"), Qt::CaseInsensitive)
            ? QStringLiteral("/chat/completions") : QStringLiteral("/v1/chat/completions");
    }
    QUrl result = url;
    result.setPath(path);
    result.setQuery(QString());
    result.setFragment(QString());
    *endpoint = result.toString(QUrl::FullyEncoded);
    return {};
}

AiError AiPolicy::resolveModelsEndpoint(const QString& apiBase, QString* endpoint)
{
    QString chatEndpoint;
    if (auto error = resolveEndpoint(apiBase, &chatEndpoint); !error.ok)
        return error;
    QUrl url(chatEndpoint);
    QString path = url.path();
    const QString suffix = QStringLiteral("/chat/completions");
    if (!path.endsWith(suffix, Qt::CaseInsensitive))
        return failure(QStringLiteral("invalid_content"), QStringLiteral("API 地址无法转换为模型列表地址。"));
    path.chop(suffix.size());
    url.setPath(path + QStringLiteral("/models"));
    url.setQuery(QString());
    url.setFragment(QString());
    *endpoint = url.toString(QUrl::FullyEncoded);
    return {};
}

AiError AiPolicy::normalizeMessages(const QVector<AiChatMessage>& messages,
    QVector<AiChatMessage>* normalized)
{
    if (messages.isEmpty() || messages.size() > MaxConversationMessages)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("对话消息数量必须在 1 到 100 之间。"));
    QVector<AiChatMessage> result;
    int total = 0;
    for (const AiChatMessage& message : messages) {
        const QString role = message.role.trimmed().toLower();
        if (role != QStringLiteral("user") && role != QStringLiteral("assistant"))
            return failure(QStringLiteral("invalid_content"), QStringLiteral("对话消息角色无效。"));
        const QString content = message.content.trimmed();
        if (content.isEmpty())
            return failure(QStringLiteral("invalid_content"), QStringLiteral("对话消息不能为空。"));
        if (content.size() > MaxConversationMessageLength)
            return failure(QStringLiteral("invalid_content"), QStringLiteral("单条对话消息不能超过 20000 个字符。"));
        total += content.size();
        if (total > MaxConversationContextLength)
            return failure(QStringLiteral("invalid_content"), QStringLiteral("对话上下文过长，请清空或缩短后再试。"));
        result.append(AiChatMessage{role, content});
    }
    if (result.constLast().role != QStringLiteral("user"))
        return failure(QStringLiteral("invalid_content"), QStringLiteral("最后一条对话消息必须是用户消息。"));
    *normalized = std::move(result);
    return {};
}

AiError AiPolicy::normalizeTemplatePrompt(const QString& prompt, std::optional<QString>* normalized)
{
    const QString value = prompt.trimmed();
    if (value.isEmpty()) {
        *normalized = std::nullopt;
        return {};
    }
    if (value.size() > MaxTemplatePromptLength)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("提示词模板不能超过 20000 个字符。"));
    *normalized = value;
    return {};
}

int AiPolicy::estimateTokens(const QString& text)
{
    if (text.isEmpty())
        return 0;
    int cjk = 0;
    int words = 0;
    int other = 0;
    for (qsizetype index = 0; index < text.size(); ++index) {
        const QChar value = text.at(index);
        if (isCjk(value)) {
            ++cjk;
        } else if (value.isLetterOrNumber()) {
            if (index == 0 || !text.at(index - 1).isLetterOrNumber())
                ++words;
        } else if (!value.isSpace()) {
            ++other;
        }
    }
    return std::max(1, static_cast<int>(std::lround(cjk * 0.65 + words * 0.75 + other * 0.25)));
}

QString AiPolicy::redact(const QString& value, const QString& apiKey)
{
    QString result = value;
    const QString trimmedKey = apiKey.trimmed();
    if (!trimmedKey.isEmpty())
        result.replace(trimmedKey, QStringLiteral("[已隐藏]"), Qt::CaseSensitive);
    static const QRegularExpression bearer(QStringLiteral(R"(Bearer\s+\S+)"), QRegularExpression::CaseInsensitiveOption);
    result.replace(bearer, QStringLiteral("Bearer [已隐藏]"));
    return result;
}

QJsonObject AiPolicy::viewJson(const AiSettings& settings)
{
    QJsonArray configs;
    for (const AiProviderConfig& config : settings.configs) {
        configs.append(QJsonObject{
            {QStringLiteral("id"), config.id},
            {QStringLiteral("name"), config.name},
            {QStringLiteral("apiBase"), config.apiBase},
            {QStringLiteral("model"), config.model},
            {QStringLiteral("timeout"), config.timeout},
            {QStringLiteral("maxTokens"), config.maxTokens},
            {QStringLiteral("temperature"), config.temperature},
            {QStringLiteral("systemPrompt"), config.systemPrompt},
            {QStringLiteral("enabled"), config.enabled},
            {QStringLiteral("apiKeySet"), !config.apiKey.trimmed().isEmpty()},
        });
    }
    QString defaultId = settings.defaultId.value_or(QString());
    const bool exists = std::any_of(settings.configs.cbegin(), settings.configs.cend(),
        [&](const AiProviderConfig& config) { return config.id == defaultId; });
    return QJsonObject{
        {QStringLiteral("configs"), configs},
        {QStringLiteral("defaultId"), exists ? QJsonValue(defaultId) : QJsonValue::Null},
    };
}

AiError AiPolicy::settingsFromJson(const QJsonObject& root, AiSettings* settings)
{
    AiSettings result;
    const QJsonValue aiValue = jsonValue(root, QStringLiteral("Ai"));
    if (aiValue.isUndefined() || aiValue.isNull()) {
        *settings = {};
        return {};
    }
    if (!aiValue.isObject())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("AI 配置格式无效。"));
    const QJsonObject ai = aiValue.toObject();
    const QJsonValue configsValue = jsonValue(ai, QStringLiteral("Configs"));
    if (!configsValue.isUndefined() && !configsValue.isNull() && !configsValue.isArray())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("AI 配置列表格式无效。"));
    if (configsValue.isArray()) {
        for (const QJsonValue& value : configsValue.toArray()) {
            if (!value.isObject())
                continue;
            const QJsonObject object = value.toObject();
            AiProviderConfig config;
            config.id = jsonString(object, QStringLiteral("Id"), jsonString(object, QStringLiteral("id")));
            config.name = jsonString(object, QStringLiteral("Name"), jsonString(object, QStringLiteral("name")));
            config.apiBase = jsonString(object, QStringLiteral("ApiBase"), jsonString(object, QStringLiteral("apiBase")));
            config.model = jsonString(object, QStringLiteral("Model"), jsonString(object, QStringLiteral("model")));
            config.apiKey = jsonString(object, QStringLiteral("ApiKey"), jsonString(object, QStringLiteral("apiKey")));
            config.timeout = jsonValue(object, QStringLiteral("Timeout")).toInt(30);
            config.maxTokens = jsonValue(object, QStringLiteral("MaxTokens")).toInt(2048);
            config.temperature = jsonValue(object, QStringLiteral("Temperature")).toDouble(0.7);
            config.systemPrompt = jsonString(object, QStringLiteral("SystemPrompt"),
                jsonString(object, QStringLiteral("systemPrompt")));
            config.enabled = jsonValue(object, QStringLiteral("Enabled")).toBool(true);
            if (!config.id.trimmed().isEmpty())
                result.configs.append(std::move(config));
        }
    }
    const QJsonValue defaultValue = jsonValue(ai, QStringLiteral("DefaultId"));
    if (defaultValue.isString() && !defaultValue.toString().trimmed().isEmpty())
        result.defaultId = defaultValue.toString().trimmed();
    *settings = std::move(result);
    return {};
}

QJsonObject AiPolicy::settingsToJson(const AiSettings& settings)
{
    QJsonArray configs;
    for (const AiProviderConfig& config : settings.configs) {
        configs.append(QJsonObject{
            {QStringLiteral("Id"), config.id},
            {QStringLiteral("Name"), config.name},
            {QStringLiteral("ApiBase"), config.apiBase},
            {QStringLiteral("Model"), config.model},
            {QStringLiteral("ApiKey"), config.apiKey},
            {QStringLiteral("Timeout"), config.timeout},
            {QStringLiteral("MaxTokens"), config.maxTokens},
            {QStringLiteral("Temperature"), config.temperature},
            {QStringLiteral("SystemPrompt"), config.systemPrompt},
            {QStringLiteral("Enabled"), config.enabled},
        });
    }
    QJsonObject ai{
        {QStringLiteral("Configs"), configs},
        {QStringLiteral("DefaultId"), settings.defaultId.has_value()
                ? QJsonValue(*settings.defaultId) : QJsonValue::Null},
    };
    return ai;
}

AiError AiPolicy::normalizeConversation(const QJsonObject& input, AiConversation* conversation)
{
    if (!conversation)
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("会话目标为空。"));
    AiConversation result;
    result.id = jsonString(input, QStringLiteral("id")).trimmed();
    if (result.id.isEmpty())
        result.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QJsonValue messagesValue = jsonValue(input, QStringLiteral("messages"));
    if (messagesValue.isArray()) {
        for (const QJsonValue& value : messagesValue.toArray()) {
            if (!value.isObject())
                continue;
            const QJsonObject raw = value.toObject();
            const QString role = jsonString(raw, QStringLiteral("role")).trimmed();
            const QString content = jsonString(raw, QStringLiteral("content")).trimmed();
            if ((role != QStringLiteral("user") && role != QStringLiteral("assistant")
                    && role != QStringLiteral("error")) || content.isEmpty())
                continue;
            QString id = jsonString(raw, QStringLiteral("id")).trimmed();
            if (id.isEmpty())
                id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            const qint64 createdAt = static_cast<qint64>(
                jsonValue(raw, QStringLiteral("createdAt")).toDouble(
                    static_cast<double>(QDateTime::currentMSecsSinceEpoch())));
            result.messages.append(AiConversationMessage{
                id, role, content, createdAt > 0 ? createdAt : QDateTime::currentMSecsSinceEpoch()});
        }
    }
    if (result.messages.isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("会话没有有效消息。"));
    const qint64 firstTime = result.messages.first().createdAt;
    const qint64 lastTime = result.messages.last().createdAt;
    result.createdAt = static_cast<qint64>(jsonValue(input, QStringLiteral("createdAt")).toDouble(
        static_cast<double>(firstTime)));
    if (result.createdAt <= 0)
        result.createdAt = firstTime;
    result.updatedAt = static_cast<qint64>(jsonValue(input, QStringLiteral("updatedAt")).toDouble(
        static_cast<double>(result.createdAt)));
    result.updatedAt = std::max(result.updatedAt, lastTime);
    const QString firstPrompt = [&]() {
        for (const AiConversationMessage& message : result.messages) {
            if (message.role == QStringLiteral("user"))
                return message.content;
        }
        return QStringLiteral("新对话");
    }();
    result.title = cutText(jsonString(input, QStringLiteral("title")), 200);
    if (result.title.isEmpty())
        result.title = conversationTitle(firstPrompt);
    if (auto error = validateConversation(result); !error.ok)
        return error;
    *conversation = std::move(result);
    return {};
}

AiError AiPolicy::normalizeTemplate(const QJsonObject& input, AiPromptTemplate* promptTemplate)
{
    if (!promptTemplate)
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("模板目标为空。"));
    AiPromptTemplate result;
    result.id = jsonString(input, QStringLiteral("id")).trimmed();
    if (result.id.isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("模板标识无效。"));
    result.name = cutText(jsonString(input, QStringLiteral("name")), MaxTemplateNameLength);
    result.category = cutText(jsonString(input, QStringLiteral("category")), MaxTemplateCategoryLength);
    if (result.category.isEmpty())
        result.category = QStringLiteral("未分类");
    result.content = cutText(jsonString(input, QStringLiteral("content")), MaxTemplatePromptLength);
    if (auto error = validateTemplate(result); !error.ok)
        return error;
    *promptTemplate = std::move(result);
    return {};
}

QJsonObject AiPolicy::conversationToJson(const AiConversation& conversation)
{
    QJsonArray messages;
    for (const AiConversationMessage& message : conversation.messages) {
        messages.append(QJsonObject{
            {QStringLiteral("id"), message.id},
            {QStringLiteral("role"), message.role},
            {QStringLiteral("content"), message.content},
            {QStringLiteral("createdAt"), static_cast<double>(message.createdAt)},
        });
    }
    return QJsonObject{
        {QStringLiteral("id"), conversation.id},
        {QStringLiteral("title"), conversation.title},
        {QStringLiteral("messages"), messages},
        {QStringLiteral("createdAt"), static_cast<double>(conversation.createdAt)},
        {QStringLiteral("updatedAt"), static_cast<double>(conversation.updatedAt)},
    };
}

QJsonObject AiPolicy::templateToJson(const AiPromptTemplate& promptTemplate)
{
    return QJsonObject{
        {QStringLiteral("id"), promptTemplate.id},
        {QStringLiteral("name"), promptTemplate.name},
        {QStringLiteral("category"), promptTemplate.category},
        {QStringLiteral("content"), promptTemplate.content},
    };
}

AiSettingsStore::AiSettingsStore(const QString& settingsPath)
    : settingsPath_(QFileInfo(settingsPath).absoluteFilePath())
{
}

QString AiSettingsStore::settingsLockPath() const
{
    return settingsPath_ + QStringLiteral(".lock");
}

AiError AiSettingsStore::readDocument(AiSettings* settings, QJsonObject* root, bool* exists) const
{
    QJsonObject document;
    *exists = false;
    QFile file(settingsPath_);
    if (!file.exists()) {
        if (auto error = AiPolicy::settingsFromJson({}, settings); !error.ok)
            return error;
        *root = {};
        return {};
    }
    if (!file.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法读取启动器配置。"));
    QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return failure(QStringLiteral("io_error"), QStringLiteral("读取启动器配置失败。"));
    if (bytes.startsWith(QByteArrayLiteral("\xEF\xBB\xBF")))
        bytes.remove(0, 3);
    QJsonParseError parseError;
    const QJsonDocument parsed = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !parsed.isObject())
        return failure(QStringLiteral("invalid_content"),
            QStringLiteral("启动器配置不是有效 JSON，原文件已保留。"));
    document = parsed.object();
    if (jsonValue(document, QStringLiteral("SchemaVersion")).toInt(1) != 1)
        return failure(QStringLiteral("invalid_content"),
            QStringLiteral("不支持的启动器配置版本，原文件已保留。"));
    if (auto error = AiPolicy::settingsFromJson(document, settings); !error.ok)
        return error;
    *root = document;
    *exists = true;
    return {};
}

AiError AiSettingsStore::load(AiSettings* settings, QJsonObject* legacyLocalAi) const
{
    QJsonObject root;
    bool exists = false;
    if (auto error = readDocument(settings, &root, &exists); !error.ok)
        return error;
    if (legacyLocalAi) {
        const QJsonValue legacy = jsonValue(root, QStringLiteral("LocalAi"));
        *legacyLocalAi = legacy.isObject() ? legacy.toObject() : QJsonObject{};
    }
    return {};
}

AiError AiSettingsStore::save(const AiSettings& settings)
{
    if (!QDir().mkpath(QFileInfo(settingsPath_).absolutePath()))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法创建启动器配置目录。"));
    QLockFile lock(settingsLockPath());
    if (!lock.tryLock(5000))
        return failure(QStringLiteral("busy"), QStringLiteral("启动器配置正在保存，请稍后重试。"));
    QJsonObject root;
    AiSettings ignored;
    bool exists = false;
    if (auto error = readDocument(&ignored, &root, &exists); !error.ok)
        return error;
    if (!exists) {
        root = QJsonObject{
            {QStringLiteral("SchemaVersion"), 1},
            {QStringLiteral("Profiles"), QJsonArray{}},
            {QStringLiteral("Network"), QJsonObject{}},
        };
    }
    root.insert(QStringLiteral("Ai"), AiPolicy::settingsToJson(settings));
    QString writeError;
    if (!backupExistingFile(settingsPath_, &writeError))
        return failure(QStringLiteral("backup_failed"), writeError);
    if (!writeJsonAtomic(settingsPath_, root, &writeError))
        return failure(QStringLiteral("io_error"), writeError);
    return {};
}

AiError AiSettingsStore::saveMerged(const QVector<QJsonObject>& inputs, const QString& defaultId,
    AiSettings* committed, QJsonObject* view)
{
    if (!QDir().mkpath(QFileInfo(settingsPath_).absolutePath()))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法创建启动器配置目录。"));
    QLockFile lock(settingsLockPath());
    if (!lock.tryLock(5000))
        return failure(QStringLiteral("busy"), QStringLiteral("启动器配置正在保存，请稍后重试。"));
    AiSettings existing;
    QJsonObject root;
    bool exists = false;
    if (auto error = readDocument(&existing, &root, &exists); !error.ok)
        return error;
    AiSettings merged;
    if (auto error = AiPolicy::merge(existing, inputs, defaultId, &merged); !error.ok)
        return error;
    if (!exists) {
        root = QJsonObject{
            {QStringLiteral("SchemaVersion"), 1},
            {QStringLiteral("Profiles"), QJsonArray{}},
            {QStringLiteral("Network"), QJsonObject{}},
        };
    }
    root.insert(QStringLiteral("Ai"), AiPolicy::settingsToJson(merged));
    QString writeError;
    if (!backupExistingFile(settingsPath_, &writeError))
        return failure(QStringLiteral("backup_failed"), writeError);
    if (!writeJsonAtomic(settingsPath_, root, &writeError))
        return failure(QStringLiteral("io_error"), writeError);
    if (committed)
        *committed = merged;
    if (view)
        *view = AiPolicy::viewJson(merged);
    return {};
}

AiError AiSettingsStore::performRequest(const QByteArray& method, const QString& url,
    const QByteArray& body, const QString& apiKey, int timeoutSeconds,
    QByteArray* responseBody, int* statusCode, std::atomic_bool* cancel) const
{
    if (body.size() > MaxRequestBodyBytes)
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("AI 请求超过 256 KiB 上限。"));
    if (cancel && cancel->load(std::memory_order_relaxed))
        return failure(QStringLiteral("cancelled"), QStringLiteral("AI 请求已取消。"));
    if (requestHandler_) {
        QString errorText;
        return requestHandler_(QString::fromLatin1(method), body, responseBody, statusCode,
            QNetworkReply::NoError, &errorText);
    }

    QNetworkAccessManager manager;
    manager.setProxy(proxy_);
    QNetworkRequest request{QUrl(url)};
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("User-Agent", "ChuangJie-Launcher/0.9.3");
    if (!apiKey.trimmed().isEmpty())
        request.setRawHeader("Authorization", QByteArrayLiteral("Bearer ") + apiKey.trimmed().toUtf8());

    QNetworkReply* reply = nullptr;
    if (method == QByteArrayLiteral("GET"))
        reply = manager.get(request);
    else if (method == QByteArrayLiteral("POST"))
        reply = manager.post(request, body);
    else
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("不支持的 AI HTTP 方法。"));

    QEventLoop loop;
    QTimer timer;
    QTimer cancelPoll;
    timer.setSingleShot(true);
    bool timedOut = false;
    bool wasCancelled = false;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
        timedOut = true;
        reply->abort();
        loop.quit();
    });
    if (cancel) {
        cancelPoll.setInterval(50);
        QObject::connect(&cancelPoll, &QTimer::timeout, &loop, [&]() {
            if (cancel->load(std::memory_order_relaxed)) {
                wasCancelled = true;
                reply->abort();
                loop.quit();
            }
        });
        cancelPoll.start();
    }
    timer.start(std::max(1, timeoutSeconds) * 1000);
    loop.exec();
    cancelPoll.stop();
    timer.stop();

    *responseBody = reply->readAll();
    *statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError networkError = reply->error();
    const QString errorText = wasCancelled
        ? QStringLiteral("请求已取消")
        : (timedOut ? QStringLiteral("请求超时")
                    : (networkError == QNetworkReply::NoError ? QString() : reply->errorString()));
    reply->deleteLater();
    if (wasCancelled)
        return failure(QStringLiteral("cancelled"), QStringLiteral("AI 请求已取消。"));
    if (timedOut)
        return failure(QStringLiteral("timeout"), QStringLiteral("请求超时"));
    if (networkError != QNetworkReply::NoError && *statusCode == 0)
        return failure(QStringLiteral("network_error"),
            AiPolicy::redact(errorText, apiKey));
    return {};
}

AiError AiSettingsStore::testConnection(const AiProviderConfig& probe, AiRequestOutcome* outcome,
    std::atomic_bool* cancel) const
{
    if (outcome)
        *outcome = {};
    QVector<AiChatMessage> messages{AiChatMessage{QStringLiteral("user"), QStringLiteral("你好")}};
    AiProviderConfig config = probe;
    config.maxTokens = std::clamp(config.maxTokens, 1, 512);
    QString endpoint;
    if (auto error = AiPolicy::resolveEndpoint(config.apiBase, &endpoint); !error.ok)
        return error;
    if (config.model.trimmed().isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("请先填写模型名称。"));
    const QJsonObject body{
        {QStringLiteral("model"), config.model.trimmed()},
        {QStringLiteral("messages"), QJsonArray{QJsonObject{
             {QStringLiteral("role"), QStringLiteral("user")},
             {QStringLiteral("content"), QStringLiteral("你好")}}}},
        {QStringLiteral("max_tokens"), config.maxTokens},
        {QStringLiteral("temperature"), config.temperature},
        {QStringLiteral("stream"), false},
    };
    QElapsedTimer timer;
    timer.start();
    QByteArray responseBody;
    int status = 0;
    AiRequestOutcome local;
    if (auto error = performRequest(QByteArrayLiteral("POST"), endpoint,
            QJsonDocument(body).toJson(QJsonDocument::Compact), config.apiKey,
            config.timeout, &responseBody, &status, cancel); !error.ok) {
        local.error = AiPolicy::redact(error.message, config.apiKey);
        local.elapsedMs = timer.elapsed();
        if (outcome)
            *outcome = local;
        return error;
    }
    local.elapsedMs = timer.elapsed();
    if (status < 200 || status >= 300) {
        const QString detail = readErrorDetail(responseBody);
        local.error = AiPolicy::redact(
            QStringLiteral("HTTP %1：%2").arg(status).arg(detail.isEmpty() ? QStringLiteral("请求失败") : detail),
            config.apiKey);
        if (outcome)
            *outcome = local;
        return failure(QStringLiteral("http_error"), local.error);
    }
    const QJsonDocument document = QJsonDocument::fromJson(responseBody);
    if (!document.isObject()) {
        local.error = QStringLiteral("接口返回内容不是有效的 JSON。");
        if (outcome)
            *outcome = local;
        return failure(QStringLiteral("protocol_error"), local.error);
    }
    const QJsonObject root = document.object();
    const QJsonValue apiError = jsonValue(root, QStringLiteral("error"));
    if (!apiError.isUndefined() && !apiError.isNull()) {
        local.error = AiPolicy::redact(
            apiError.isString() ? apiError.toString() : readErrorDetail(responseBody), config.apiKey);
        if (outcome)
            *outcome = local;
        return failure(QStringLiteral("provider_error"), local.error);
    }
    const QJsonValue choices = jsonValue(root, QStringLiteral("choices"));
    if (!choices.isArray() || choices.toArray().isEmpty()) {
        local.error = QStringLiteral("接口未返回 choices。");
        if (outcome)
            *outcome = local;
        return failure(QStringLiteral("protocol_error"), local.error);
    }
    const QJsonObject choice = choices.toArray().first().toObject();
    local.content = readMessageContent(jsonValue(choice, QStringLiteral("message")));
    if (local.content.isEmpty())
        local.content = jsonString(choice, QStringLiteral("text")).trimmed();
    if (local.content.isEmpty()) {
        local.error = QStringLiteral("接口未返回回复内容。");
        if (outcome)
            *outcome = local;
        return failure(QStringLiteral("protocol_error"), local.error);
    }
    const QJsonValue usage = jsonValue(root, QStringLiteral("usage"));
    if (usage.isObject() && jsonValue(usage.toObject(), QStringLiteral("completion_tokens")).isDouble()) {
        local.completionTokens = jsonValue(usage.toObject(), QStringLiteral("completion_tokens")).toInt();
        local.tokensEstimated = false;
    } else {
        local.completionTokens = AiPolicy::estimateTokens(local.content);
        local.tokensEstimated = true;
    }
    local.ok = true;
    if (outcome)
        *outcome = local;
    return {};
}

AiError AiSettingsStore::listModels(const AiProviderConfig& probe, AiRequestOutcome* outcome,
    std::atomic_bool* cancel) const
{
    if (outcome)
        *outcome = {};
    QString endpoint;
    if (auto error = AiPolicy::resolveModelsEndpoint(probe.apiBase, &endpoint); !error.ok)
        return error;
    QElapsedTimer timer;
    timer.start();
    QByteArray responseBody;
    int status = 0;
    AiRequestOutcome local;
    if (auto error = performRequest(QByteArrayLiteral("GET"), endpoint, {},
            probe.apiKey, probe.timeout, &responseBody, &status, cancel); !error.ok) {
        local.error = AiPolicy::redact(error.message, probe.apiKey);
        local.elapsedMs = timer.elapsed();
        if (outcome)
            *outcome = local;
        return error;
    }
    local.elapsedMs = timer.elapsed();
    if (status < 200 || status >= 300) {
        const QString detail = readErrorDetail(responseBody);
        local.error = AiPolicy::redact(
            QStringLiteral("HTTP %1：%2").arg(status).arg(detail.isEmpty() ? QStringLiteral("请求失败") : detail),
            probe.apiKey);
        if (outcome)
            *outcome = local;
        return failure(QStringLiteral("http_error"), local.error);
    }
    const QJsonDocument document = QJsonDocument::fromJson(responseBody);
    if (!document.isObject()) {
        local.error = QStringLiteral("接口返回内容不是有效的 JSON。");
        if (outcome)
            *outcome = local;
        return failure(QStringLiteral("protocol_error"), local.error);
    }
    const QJsonObject root = document.object();
    const QJsonValue errorValue = jsonValue(root, QStringLiteral("error"));
    if (!errorValue.isUndefined() && !errorValue.isNull()) {
        local.error = AiPolicy::redact(readErrorDetail(responseBody), probe.apiKey);
        if (outcome)
            *outcome = local;
        return failure(QStringLiteral("provider_error"), local.error);
    }
    const QJsonValue data = jsonValue(root, QStringLiteral("data"));
    if (!data.isArray()) {
        local.error = QStringLiteral("接口未返回有效的模型列表。");
        if (outcome)
            *outcome = local;
        return failure(QStringLiteral("protocol_error"), local.error);
    }
    QSet<QString> seen;
    for (const QJsonValue& value : data.toArray()) {
        if (!value.isObject())
            continue;
        const QString id = jsonString(value.toObject(), QStringLiteral("id")).trimmed();
        if (id.isEmpty() || id.size() > 200 || seen.contains(id))
            continue;
        seen.insert(id);
        local.models.append(id);
        if (local.models.size() == 500)
            break;
    }
    if (local.models.isEmpty()) {
        local.error = QStringLiteral("接口没有返回可用的模型。");
        if (outcome)
            *outcome = local;
        return failure(QStringLiteral("protocol_error"), local.error);
    }
    local.ok = true;
    if (outcome)
        *outcome = local;
    return {};
}

AiAgentStore::AiAgentStore(const QString& installationRoot)
    : storageDirectory_(QDir(QFileInfo(installationRoot).absoluteFilePath()).filePath(QStringLiteral("data/ai")))
{
}

AiAgentStore::AiAgentStore(const QString& installationRoot, const QString& dataRoot)
    : storageDirectory_(dataRoot.trimmed().isEmpty()
            ? QDir(QFileInfo(installationRoot).absoluteFilePath()).filePath(QStringLiteral("data/ai"))
            : QDir(QFileInfo(dataRoot).absoluteFilePath()).filePath(QStringLiteral("ai")))
{
}

QString AiAgentStore::workspacePath() const
{
    return QDir(storageDirectory_).filePath(QStringLiteral("agents-workspace.json"));
}

QString AiAgentStore::templatesPath() const
{
    return QDir(storageDirectory_).filePath(QStringLiteral("prompt-templates.json"));
}

AiError AiAgentStore::loadWorkspace(AiWorkspace* workspace) const
{
    *workspace = {};
    QFile file(workspacePath());
    if (!file.exists())
        return {};
    if (!file.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法读取智能体会话。"));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("智能体会话文件损坏，原文件已保留。"));
    const QJsonObject root = document.object();
    const QJsonValue conversationsValue = jsonValue(root, QStringLiteral("conversations"));
    if (conversationsValue.isArray()) {
        for (const QJsonValue& value : conversationsValue.toArray()) {
            if (!value.isObject())
                continue;
            AiConversation conversation;
            if (AiPolicy::normalizeConversation(value.toObject(), &conversation).ok)
                workspace->conversations.append(std::move(conversation));
        }
    }
    const QString requested = jsonString(root, QStringLiteral("activeId"));
    if (std::any_of(workspace->conversations.cbegin(), workspace->conversations.cend(),
            [&](const AiConversation& conversation) { return conversation.id == requested; }))
        workspace->activeId = requested;
    return {};
}

AiError AiAgentStore::saveWorkspace(const AiWorkspace& workspace) const
{
    QJsonArray conversations;
    QSet<QString> ids;
    for (const AiConversation& conversation : workspace.conversations) {
        if (auto error = validateConversation(conversation); !error.ok)
            return error;
        if (ids.contains(conversation.id))
            return failure(QStringLiteral("invalid_content"), QStringLiteral("会话标识重复。"));
        ids.insert(conversation.id);
        conversations.append(AiPolicy::conversationToJson(conversation));
    }
    const QJsonObject root{
        {QStringLiteral("conversations"), conversations},
        {QStringLiteral("activeId"), workspace.activeId},
    };
    QString writeError;
    if (!writeJsonAtomic(workspacePath(), root, &writeError))
        return failure(QStringLiteral("io_error"), writeError);
    return {};
}

AiError AiAgentStore::listConversations(QJsonObject* result) const
{
    AiWorkspace workspace;
    if (auto error = loadWorkspace(&workspace); !error.ok)
        return error;
    std::sort(workspace.conversations.begin(), workspace.conversations.end(),
        [](const AiConversation& left, const AiConversation& right) {
            return left.updatedAt > right.updatedAt;
        });
    QJsonArray conversations;
    for (const AiConversation& conversation : workspace.conversations)
        conversations.append(AiPolicy::conversationToJson(conversation));
    *result = QJsonObject{
        {QStringLiteral("conversations"), conversations},
        {QStringLiteral("activeId"), workspace.activeId},
    };
    return {};
}

AiError AiAgentStore::getConversation(const QString& id, AiConversation* conversation) const
{
    AiWorkspace workspace;
    if (auto error = loadWorkspace(&workspace); !error.ok)
        return error;
    const auto found = std::find_if(workspace.conversations.cbegin(), workspace.conversations.cend(),
        [&](const AiConversation& item) { return item.id == id; });
    if (found == workspace.conversations.cend())
        return failure(QStringLiteral("not_found"), QStringLiteral("会话不存在。"));
    *conversation = *found;
    return {};
}

AiError AiAgentStore::upsertConversation(const QJsonObject& body, AiConversation* conversation) const
{
    AiWorkspace workspace;
    if (auto error = loadWorkspace(&workspace); !error.ok)
        return error;
    AiConversation normalized;
    if (auto error = AiPolicy::normalizeConversation(body, &normalized); !error.ok)
        return error;
    auto found = std::find_if(workspace.conversations.begin(), workspace.conversations.end(),
        [&](const AiConversation& item) { return item.id == normalized.id; });
    if (found == workspace.conversations.end())
        workspace.conversations.append(normalized);
    else
        *found = normalized;
    workspace.activeId = normalized.id;
    if (auto error = saveWorkspace(workspace); !error.ok)
        return error;
    *conversation = std::move(normalized);
    return {};
}

AiError AiAgentStore::deleteConversation(const QString& id, bool* removed) const
{
    AiWorkspace workspace;
    if (auto error = loadWorkspace(&workspace); !error.ok)
        return error;
    const qsizetype before = workspace.conversations.size();
    workspace.conversations.erase(std::remove_if(workspace.conversations.begin(), workspace.conversations.end(),
                                      [&](const AiConversation& item) { return item.id == id; }),
        workspace.conversations.end());
    *removed = workspace.conversations.size() != before;
    if (workspace.activeId == id)
        workspace.activeId = workspace.conversations.isEmpty() ? QString() : workspace.conversations.first().id;
    if (*removed)
        return saveWorkspace(workspace);
    return {};
}

AiError AiAgentStore::appendMessage(const QString& conversationId, const QJsonObject& message,
    AiConversation* conversation) const
{
    AiWorkspace workspace;
    if (auto error = loadWorkspace(&workspace); !error.ok)
        return error;
    auto found = std::find_if(workspace.conversations.begin(), workspace.conversations.end(),
        [&](const AiConversation& item) { return item.id == conversationId; });
    if (found == workspace.conversations.end())
        return failure(QStringLiteral("not_found"), QStringLiteral("会话不存在。"));
    const QString messageId = jsonString(message, QStringLiteral("id")).trimmed();
    if (!messageId.isEmpty() && std::any_of(found->messages.cbegin(), found->messages.cend(),
            [&](const AiConversationMessage& item) { return item.id == messageId; })) {
        *conversation = *found;
        return {};
    }
    QJsonObject conversationObject = AiPolicy::conversationToJson(*found);
    QJsonArray messages = jsonValue(conversationObject, QStringLiteral("messages")).toArray();
    messages.append(message);
    conversationObject.insert(QStringLiteral("messages"), messages);
    AiConversation updated;
    if (auto error = AiPolicy::normalizeConversation(conversationObject, &updated); !error.ok)
        return error;
    updated.updatedAt = QDateTime::currentMSecsSinceEpoch();
    *found = updated;
    if (auto error = saveWorkspace(workspace); !error.ok)
        return error;
    *conversation = std::move(updated);
    return {};
}

AiError AiAgentStore::loadTemplates(QVector<AiPromptTemplate>* templates) const
{
    templates->clear();
    QFile file(templatesPath());
    if (!file.exists())
        return {};
    if (!file.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法读取提示词模板。"));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isArray())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("提示词模板文件损坏，原文件已保留。"));
    QSet<QString> ids;
    for (const QJsonValue& value : document.array()) {
        if (!value.isObject())
            continue;
        AiPromptTemplate item;
        if (!AiPolicy::normalizeTemplate(value.toObject(), &item).ok || ids.contains(item.id))
            continue;
        ids.insert(item.id);
        templates->append(std::move(item));
        if (templates->size() == AiPolicy::MaxTemplates)
            break;
    }
    return {};
}

AiError AiAgentStore::saveTemplates(const QVector<AiPromptTemplate>& templates) const
{
    if (templates.size() > AiPolicy::MaxTemplates)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("最多保存 100 个提示词模板。"));
    QJsonArray array;
    QSet<QString> ids;
    for (const AiPromptTemplate& item : templates) {
        if (auto error = validateTemplate(item); !error.ok)
            return error;
        if (ids.contains(item.id))
            return failure(QStringLiteral("invalid_content"), QStringLiteral("模板标识重复，请重试。"));
        ids.insert(item.id);
        array.append(AiPolicy::templateToJson(item));
    }
    QString writeError;
    if (!writeJsonAtomic(templatesPath(), array, &writeError))
        return failure(QStringLiteral("io_error"), writeError);
    return {};
}

AiError AiAgentStore::upsertTemplate(const QJsonObject& body, AiPromptTemplate* promptTemplate) const
{
    AiPromptTemplate normalized;
    if (auto error = AiPolicy::normalizeTemplate(body, &normalized); !error.ok)
        return error;
    QVector<AiPromptTemplate> templates;
    if (auto error = loadTemplates(&templates); !error.ok)
        return error;
    auto found = std::find_if(templates.begin(), templates.end(),
        [&](const AiPromptTemplate& item) { return item.id == normalized.id; });
    if (found == templates.end()) {
        if (templates.size() >= AiPolicy::MaxTemplates)
            return failure(QStringLiteral("invalid_content"), QStringLiteral("最多保存 100 个提示词模板。"));
        templates.append(normalized);
    } else {
        *found = normalized;
    }
    if (auto error = saveTemplates(templates); !error.ok)
        return error;
    *promptTemplate = std::move(normalized);
    return {};
}

AiError AiAgentStore::deleteTemplate(const QString& id, bool* removed) const
{
    QVector<AiPromptTemplate> templates;
    if (auto error = loadTemplates(&templates); !error.ok)
        return error;
    const qsizetype before = templates.size();
    templates.erase(std::remove_if(templates.begin(), templates.end(),
                        [&](const AiPromptTemplate& item) { return item.id == id; }),
        templates.end());
    *removed = templates.size() != before;
    if (*removed)
        return saveTemplates(templates);
    return {};
}

AiError AiAgentStore::importLocalStorage(const QJsonObject& payload, QJsonObject* result) const
{
    if (!result)
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("导入结果目标为空。"));
    if (QJsonDocument(payload).toJson(QJsonDocument::Compact).size() > MaxLocalStorageImportBytes)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("旧版 localStorage 数据超过 16 MiB 上限。"));
    AiWorkspace workspace;
    if (auto error = loadWorkspace(&workspace); !error.ok)
        return error;
    QVector<AiPromptTemplate> templates;
    if (auto error = loadTemplates(&templates); !error.ok)
        return error;

    int importedConversations = 0;
    int importedTemplates = 0;
    int skipped = 0;
    QString requestedActiveId;
    const QJsonValue workspaceRaw = jsonValue(payload, QStringLiteral("workspace"));
    if (workspaceRaw.isString()) {
        const QJsonDocument document = QJsonDocument::fromJson(workspaceRaw.toString().toUtf8());
        if (document.isObject()) {
            const QJsonValue conversationsValue = jsonValue(document.object(), QStringLiteral("conversations"));
            if (conversationsValue.isArray()) {
                for (const QJsonValue& value : conversationsValue.toArray()) {
                    if (!value.isObject()) {
                        ++skipped;
                        continue;
                    }
                    AiConversation conversation;
                    if (!AiPolicy::normalizeConversation(value.toObject(), &conversation).ok) {
                        ++skipped;
                        continue;
                    }
                    const bool exists = std::any_of(workspace.conversations.cbegin(), workspace.conversations.cend(),
                        [&](const AiConversation& item) { return item.id == conversation.id; });
                    if (exists) {
                        ++skipped;
                        continue;
                    }
                    workspace.conversations.append(std::move(conversation));
                    ++importedConversations;
                }
            }
            requestedActiveId = jsonString(document.object(), QStringLiteral("activeId"));
        }
    } else if (workspaceRaw.isObject()) {
        const QJsonObject object = workspaceRaw.toObject();
        const QJsonValue conversationsValue = jsonValue(object, QStringLiteral("conversations"));
        if (conversationsValue.isArray()) {
            for (const QJsonValue& value : conversationsValue.toArray()) {
                if (!value.isObject()) {
                    ++skipped;
                    continue;
                }
                AiConversation conversation;
                if (!AiPolicy::normalizeConversation(value.toObject(), &conversation).ok) {
                    ++skipped;
                    continue;
                }
                const bool exists = std::any_of(workspace.conversations.cbegin(), workspace.conversations.cend(),
                    [&](const AiConversation& item) { return item.id == conversation.id; });
                if (exists) {
                    ++skipped;
                    continue;
                }
                workspace.conversations.append(std::move(conversation));
                ++importedConversations;
            }
        }
        requestedActiveId = jsonString(object, QStringLiteral("activeId"));
    }

    const QJsonValue templatesRaw = jsonValue(payload, QStringLiteral("templates"));
    QJsonArray templateArray;
    if (templatesRaw.isString()) {
        const QJsonDocument document = QJsonDocument::fromJson(templatesRaw.toString().toUtf8());
        if (document.isArray())
            templateArray = document.array();
    } else if (templatesRaw.isArray()) {
        templateArray = templatesRaw.toArray();
    }
    for (const QJsonValue& value : templateArray) {
        if (!value.isObject()) {
            ++skipped;
            continue;
        }
        AiPromptTemplate promptTemplate;
        if (!AiPolicy::normalizeTemplate(value.toObject(), &promptTemplate).ok) {
            ++skipped;
            continue;
        }
        const bool exists = std::any_of(templates.cbegin(), templates.cend(),
            [&](const AiPromptTemplate& item) { return item.id == promptTemplate.id; });
        if (exists || templates.size() >= AiPolicy::MaxTemplates) {
            ++skipped;
            continue;
        }
        templates.append(std::move(promptTemplate));
        ++importedTemplates;
    }

    if (workspace.activeId.isEmpty() && !requestedActiveId.isEmpty()
        && std::any_of(workspace.conversations.cbegin(), workspace.conversations.cend(),
            [&](const AiConversation& item) { return item.id == requestedActiveId; }))
        workspace.activeId = requestedActiveId;

    if (auto error = saveWorkspace(workspace); !error.ok)
        return error;
    if (auto error = saveTemplates(templates); !error.ok)
        return error;
    *result = QJsonObject{
        {QStringLiteral("importedConversations"), importedConversations},
        {QStringLiteral("importedTemplates"), importedTemplates},
        {QStringLiteral("skipped"), skipped},
        {QStringLiteral("workspace"), [&]() {
             QJsonArray conversations;
             for (const AiConversation& conversation : workspace.conversations)
                 conversations.append(AiPolicy::conversationToJson(conversation));
             return QJsonObject{{QStringLiteral("conversations"), conversations},
                 {QStringLiteral("activeId"), workspace.activeId}};
         }()},
        {QStringLiteral("templates"), [&]() {
             QJsonArray items;
             for (const AiPromptTemplate& item : templates)
                 items.append(AiPolicy::templateToJson(item));
             return items;
         }()},
    };
    return {};
}

AiError AiAgentStore::exportLocalStorage(QJsonObject* payload) const
{
    AiWorkspace workspace;
    if (auto error = loadWorkspace(&workspace); !error.ok)
        return error;
    QVector<AiPromptTemplate> templates;
    if (auto error = loadTemplates(&templates); !error.ok)
        return error;
    QJsonArray conversations;
    for (const AiConversation& conversation : workspace.conversations)
        conversations.append(AiPolicy::conversationToJson(conversation));
    QJsonArray templateArray;
    for (const AiPromptTemplate& item : templates)
        templateArray.append(AiPolicy::templateToJson(item));
    *payload = QJsonObject{
        {QStringLiteral("workspaceStorageKey"), QString::fromLatin1(AiPolicy::WorkspaceStorageKey)},
        {QStringLiteral("workspace"), QJsonObject{
             {QStringLiteral("conversations"), conversations},
             {QStringLiteral("activeId"), workspace.activeId}}},
        {QStringLiteral("templateStorageKey"), QString::fromLatin1(AiPolicy::TemplateStorageKey)},
        {QStringLiteral("templates"), templateArray},
    };
    return {};
}

AiService::AiService(const QString& settingsPath)
    : store_(settingsPath)
{
}

AiError AiService::readConfigs(QJsonObject* result) const
{
    AiSettings settings;
    if (auto error = store_.load(&settings); !error.ok)
        return error;
    *result = AiPolicy::viewJson(settings);
    return {};
}

AiError AiService::saveConfigs(const QJsonObject& payload, QJsonObject* result)
{
    const QJsonValue configsValue = jsonValue(payload, QStringLiteral("configs"));
    if (!configsValue.isArray())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("AI 配置列表格式无效。"));
    QVector<QJsonObject> inputs;
    for (const QJsonValue& value : configsValue.toArray()) {
        if (!value.isObject())
            return failure(QStringLiteral("invalid_content"), QStringLiteral("AI 配置项格式无效。"));
        inputs.append(value.toObject());
    }
    const QString defaultId = jsonString(payload, QStringLiteral("defaultId"));
    AiSettings committed;
    QJsonObject view;
    if (auto error = store_.saveMerged(inputs, defaultId, &committed, &view); !error.ok)
        return error;
    *result = view;
    return {};
}

AiError AiService::resolveProvider(const QJsonObject& payload, AiProviderConfig* provider,
    bool allowFallback) const
{
    AiSettings settings;
    if (auto error = store_.load(&settings); !error.ok)
        return error;
    const QString configId = jsonString(payload, QStringLiteral("configId")).trimmed();
    const AiProviderConfig* found = nullptr;
    if (!configId.isEmpty()) {
        const auto it = std::find_if(settings.configs.cbegin(), settings.configs.cend(),
            [&](const AiProviderConfig& config) { return config.id == configId && config.enabled; });
        if (it != settings.configs.cend())
            found = &*it;
    } else if (allowFallback) {
        if (settings.defaultId.has_value()) {
            const auto it = std::find_if(settings.configs.cbegin(), settings.configs.cend(),
                [&](const AiProviderConfig& config) {
                    return config.id == *settings.defaultId && config.enabled;
                });
            if (it != settings.configs.cend())
                found = &*it;
        }
        if (!found) {
            const auto it = std::find_if(settings.configs.cbegin(), settings.configs.cend(),
                [](const AiProviderConfig& config) { return config.enabled; });
            if (it != settings.configs.cend())
                found = &*it;
        }
    }
    if (!found)
        return failure(QStringLiteral("not_found"), QStringLiteral("请先在 AI 设置中添加并启用在线模型。"));
    *provider = *found;
    return {};
}

AiError AiService::listModels(const QJsonObject& payload, QJsonObject* result) const
{
    return listModels(payload, result, nullptr);
}

AiError AiService::listModels(const QJsonObject& payload, QJsonObject* result,
    std::atomic_bool* cancel) const
{
    const QJsonValue configValue = jsonValue(payload, QStringLiteral("config"));
    if (!configValue.isObject())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("AI 模型列表请求格式无效。"));
    const QJsonObject input = configValue.toObject();
    AiSettings settings;
    if (auto error = store_.load(&settings); !error.ok)
        return error;
    const QString id = jsonString(input, QStringLiteral("id")).trimmed();
    const auto previousIt = std::find_if(settings.configs.cbegin(), settings.configs.cend(),
        [&](const AiProviderConfig& config) { return config.id == id; });
    const AiProviderConfig* previous = previousIt == settings.configs.cend() ? nullptr : &*previousIt;
    AiProviderConfig config;
    if (auto error = AiPolicy::materialize(input, previous, &config); !error.ok)
        return error;
    if (auto error = AiPolicy::reusePreviousKey(input, previous, &config); !error.ok)
        return error;
    const QJsonValue rawKey = jsonValue(input, QStringLiteral("apiKey"));
    if (previous && rawKey.isString() && rawKey.toString().trimmed().isEmpty())
        config.apiKey.clear();
    if (cancel && cancel->load(std::memory_order_relaxed))
        return failure(QStringLiteral("cancelled"), QStringLiteral("AI 请求已取消。"));
    AiRequestOutcome outcome;
    const AiError error = store_.listModels(config, &outcome, cancel);
    *result = QJsonObject{
        {QStringLiteral("ok"), error.ok},
        {QStringLiteral("models"), [&]() {
             QJsonArray models;
             for (const QString& model : outcome.models)
                 models.append(model);
             return models;
         }()},
        {QStringLiteral("error"), outcome.error.isEmpty() ? error.message : outcome.error},
        {QStringLiteral("elapsedMs"), static_cast<double>(outcome.elapsedMs)},
    };
    return {};
}

AiError AiService::testConfig(const QJsonObject& payload, QJsonObject* result) const
{
    return testConfig(payload, result, nullptr);
}

AiError AiService::testConfig(const QJsonObject& payload, QJsonObject* result,
    std::atomic_bool* cancel) const
{
    const QJsonValue configValue = jsonValue(payload, QStringLiteral("config"));
    if (!configValue.isObject())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("AI 测试配置格式无效。"));
    const QJsonObject input = configValue.toObject();
    AiSettings settings;
    if (auto error = store_.load(&settings); !error.ok)
        return error;
    const QString id = jsonString(input, QStringLiteral("id")).trimmed();
    const auto previousIt = std::find_if(settings.configs.cbegin(), settings.configs.cend(),
        [&](const AiProviderConfig& config) { return config.id == id; });
    const AiProviderConfig* previous = previousIt == settings.configs.cend() ? nullptr : &*previousIt;
    AiProviderConfig probe;
    if (auto error = AiPolicy::materialize(input, previous, &probe); !error.ok)
        return error;
    if (auto error = AiPolicy::reusePreviousKey(input, previous, &probe); !error.ok)
        return error;
    AiRequestOutcome outcome;
    const AiError error = store_.testConnection(probe, &outcome, cancel);
    *result = QJsonObject{
        {QStringLiteral("ok"), error.ok},
        {QStringLiteral("message"), error.ok ? QStringLiteral("测试成功")
                                             : (outcome.error.isEmpty() ? error.message : outcome.error)},
        {QStringLiteral("elapsedMs"), static_cast<double>(outcome.elapsedMs)},
    };
    return {};
}

AiError AiService::requestChat(const AiProviderConfig& config, const QVector<AiChatMessage>& messages,
    const QString& templatePrompt, AiRequestOutcome* outcome, std::atomic_bool* cancel) const
{
    *outcome = {};
    const QString model = config.model.trimmed();
    if (model.isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("请先填写模型名称。"));
    QVector<AiChatMessage> normalized;
    if (auto error = AiPolicy::normalizeMessages(messages, &normalized); !error.ok)
        return error;
    std::optional<QString> selectedTemplate;
    if (auto error = AiPolicy::normalizeTemplatePrompt(templatePrompt, &selectedTemplate); !error.ok)
        return error;

    QJsonArray requestMessages;
    const QString configuredPrompt = config.systemPrompt.trimmed();
    if (!configuredPrompt.isEmpty())
        requestMessages.append(QJsonObject{
            {QStringLiteral("role"), QStringLiteral("system")},
            {QStringLiteral("content"), configuredPrompt}});
    if (selectedTemplate.has_value())
        requestMessages.append(QJsonObject{
            {QStringLiteral("role"), QStringLiteral("system")},
            {QStringLiteral("content"), *selectedTemplate}});
    for (const AiChatMessage& message : normalized)
        requestMessages.append(QJsonObject{
            {QStringLiteral("role"), message.role},
            {QStringLiteral("content"), message.content}});
    const QJsonObject body{
        {QStringLiteral("model"), model},
        {QStringLiteral("messages"), requestMessages},
        {QStringLiteral("max_tokens"), config.maxTokens},
        {QStringLiteral("temperature"), config.temperature},
        {QStringLiteral("stream"), false},
    };
    const QByteArray bodyBytes = QJsonDocument(body).toJson(QJsonDocument::Compact);
    if (bodyBytes.size() > MaxRequestBodyBytes)
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("AI 对话请求超过 256 KiB 上限。"));
    QString endpoint;
    if (auto error = AiPolicy::resolveEndpoint(config.apiBase, &endpoint); !error.ok)
        return error;

    QElapsedTimer timer;
    timer.start();
    QByteArray responseBody;
    int status = 0;
    if (auto error = store_.performRequest(QByteArrayLiteral("POST"), endpoint, bodyBytes,
            config.apiKey, config.timeout, &responseBody, &status, cancel); !error.ok) {
        outcome->error = AiPolicy::redact(error.message, config.apiKey);
        outcome->elapsedMs = timer.elapsed();
        return failure(QStringLiteral("network_error"), outcome->error);
    }
    outcome->elapsedMs = timer.elapsed();
    if (status < 200 || status >= 300) {
        const QString detail = readErrorDetail(responseBody);
        outcome->error = AiPolicy::redact(
            QStringLiteral("HTTP %1：%2").arg(status).arg(detail.isEmpty() ? QStringLiteral("请求失败") : detail),
            config.apiKey);
        return failure(QStringLiteral("http_error"), outcome->error);
    }
    const QJsonDocument document = QJsonDocument::fromJson(responseBody);
    if (!document.isObject()) {
        outcome->error = QStringLiteral("接口返回内容不是有效的 JSON。");
        return failure(QStringLiteral("protocol_error"), outcome->error);
    }
    const QJsonObject root = document.object();
    const QJsonValue apiError = jsonValue(root, QStringLiteral("error"));
    if (!apiError.isUndefined() && !apiError.isNull()) {
        outcome->error = AiPolicy::redact(readErrorDetail(responseBody), config.apiKey);
        return failure(QStringLiteral("provider_error"), outcome->error);
    }
    const QJsonValue choices = jsonValue(root, QStringLiteral("choices"));
    if (!choices.isArray() || choices.toArray().isEmpty()) {
        outcome->error = QStringLiteral("接口未返回 choices。");
        return failure(QStringLiteral("protocol_error"), outcome->error);
    }
    const QJsonObject choice = choices.toArray().first().toObject();
    outcome->content = readMessageContent(jsonValue(choice, QStringLiteral("message")));
    if (outcome->content.isEmpty())
        outcome->content = jsonString(choice, QStringLiteral("text")).trimmed();
    if (outcome->content.isEmpty()) {
        outcome->error = QStringLiteral("接口未返回回复内容。");
        return failure(QStringLiteral("protocol_error"), outcome->error);
    }
    const QJsonValue usage = jsonValue(root, QStringLiteral("usage"));
    const QJsonValue completion = usage.isObject()
        ? jsonValue(usage.toObject(), QStringLiteral("completion_tokens")) : QJsonValue();
    if (completion.isDouble() && completion.toInt() >= 0) {
        outcome->completionTokens = completion.toInt();
        outcome->tokensEstimated = false;
    } else {
        outcome->completionTokens = AiPolicy::estimateTokens(outcome->content);
        outcome->tokensEstimated = true;
    }
    outcome->ok = true;
    return {};
}

AiError AiService::chatWithProvider(const AiProviderConfig& config, const QVector<AiChatMessage>& messages,
    const QString& templatePrompt, AiRequestOutcome* outcome, std::atomic_bool* cancel) const
{
    return requestChat(config, messages, templatePrompt, outcome, cancel);
}

AiError AiService::chat(const QJsonObject& payload, QJsonObject* result) const
{
    return chat(payload, result, nullptr);
}

AiError AiService::chat(const QJsonObject& payload, QJsonObject* result,
    std::atomic_bool* cancel) const
{
    AiProviderConfig provider;
    if (auto error = resolveProvider(payload, &provider, true); !error.ok)
        return error;
    const QJsonValue messagesValue = jsonValue(payload, QStringLiteral("messages"));
    if (!messagesValue.isArray())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("对话消息格式无效。"));
    QVector<AiChatMessage> messages;
    for (const QJsonValue& value : messagesValue.toArray()) {
        if (!value.isObject())
            return failure(QStringLiteral("invalid_content"), QStringLiteral("对话消息格式无效。"));
        const QJsonObject message = value.toObject();
        messages.append(AiChatMessage{
            jsonString(message, QStringLiteral("role")),
            jsonString(message, QStringLiteral("content"))});
    }
    QVector<AiChatMessage> normalized;
    if (auto error = AiPolicy::normalizeMessages(messages, &normalized); !error.ok)
        return error;
    const QJsonValue templateValue = jsonValue(payload, QStringLiteral("templatePrompt"));
    if (!templateValue.isUndefined() && !templateValue.isNull() && !templateValue.isString())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("提示词模板格式无效。"));
    const QString templatePrompt = templateValue.isString() ? templateValue.toString() : QString();
    AiRequestOutcome outcome;
    const AiError error = requestChat(provider, normalized, templatePrompt, &outcome, cancel);
    *result = QJsonObject{
        {QStringLiteral("ok"), error.ok},
        {QStringLiteral("content"), outcome.content},
        {QStringLiteral("completionTokens"), outcome.completionTokens},
        {QStringLiteral("tokensEstimated"), outcome.tokensEstimated},
        {QStringLiteral("elapsedMs"), static_cast<double>(outcome.elapsedMs)},
        {QStringLiteral("error"), outcome.error.isEmpty() ? error.message : outcome.error},
    };
    return {};
}

AiError AiService::recordUsage(const QString& conversationId, const AiRequestOutcome& outcome) const
{
    if (conversationId.trimmed().isEmpty())
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("令牌统计缺少会话标识。"));
    const QString path = QDir(QFileInfo(store_.settingsPath()).absolutePath())
        .filePath(QStringLiteral("ai-usage.json"));
    QJsonObject root;
    QFile file(path);
    if (file.exists()) {
        if (file.open(QIODevice::ReadOnly)) {
            const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
            if (document.isObject())
                root = document.object();
        }
    }
    QJsonObject stats = root.value(QStringLiteral("conversations")).toObject();
    const QJsonObject previous = stats.value(conversationId).toObject();
    const double previousTokens = previous.value(QStringLiteral("tokens")).toDouble(0);
    const double previousElapsed = previous.value(QStringLiteral("elapsedMs")).toDouble(0);
    const double tokens = previousTokens + outcome.completionTokens;
    const double elapsed = previousElapsed + outcome.elapsedMs;
    stats.insert(conversationId, QJsonObject{
        {QStringLiteral("conversationId"), conversationId},
        {QStringLiteral("tokens"), tokens},
        {QStringLiteral("elapsedMs"), elapsed},
        {QStringLiteral("tokensPerSecond"), elapsed > 0 ? tokens / (elapsed / 1000.0) : 0.0},
        {QStringLiteral("estimated"), previous.value(QStringLiteral("estimated")).toBool(false) || outcome.tokensEstimated},
    });
    root.insert(QStringLiteral("conversations"), stats);
    QString writeError;
    if (!writeJsonAtomic(path, root, &writeError))
        return failure(QStringLiteral("io_error"), writeError);
    return {};
}

AiError AiService::usageStats(const QString& conversationId, AiUsageStats* stats) const
{
    if (!stats)
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("令牌统计目标为空。"));
    *stats = {};
    if (conversationId.trimmed().isEmpty())
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("令牌统计缺少会话标识。"));
    const QString path = QDir(QFileInfo(store_.settingsPath()).absolutePath())
        .filePath(QStringLiteral("ai-usage.json"));
    QFile file(path);
    if (!file.exists())
        return {};
    if (!file.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法读取令牌统计。"));
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("令牌统计文件损坏。"));
    const QJsonObject previous = document.object().value(QStringLiteral("conversations")).toObject()
        .value(conversationId).toObject();
    stats->conversationId = conversationId;
    stats->tokens = previous.value(QStringLiteral("tokens")).toInt(0);
    stats->elapsedMs = static_cast<qint64>(previous.value(QStringLiteral("elapsedMs")).toDouble(0));
    stats->tokensPerSecond = previous.value(QStringLiteral("tokensPerSecond")).toDouble(0);
    stats->estimated = previous.value(QStringLiteral("estimated")).toBool(false);
    return {};
}

} // namespace cj::ai
