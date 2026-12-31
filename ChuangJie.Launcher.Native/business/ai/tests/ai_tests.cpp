#include "cj/business/ai/ai_service.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>

using namespace cj::ai;

namespace {

void require(bool condition, const QString& message)
{
    if (!condition)
        throw std::runtime_error(message.toStdString());
}

QString dataPath(const QString& root)
{
    return QDir(root).filePath(QStringLiteral("settings.json"));
}

void writeFile(const QString& path, const QByteArray& bytes)
{
    require(QDir().mkpath(QFileInfo(path).absolutePath()), QStringLiteral("mkdir failed"));
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate), QStringLiteral("open failed: ") + path);
    require(file.write(bytes) == bytes.size(), QStringLiteral("write failed"));
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), QStringLiteral("read failed: ") + path);
    return file.readAll();
}

struct FixtureRequest {
    QByteArray method;
    QByteArray path;
    QByteArray authorization;
    QByteArray body;
};

class LocalHttpFixture final {
public:
    using Responder = std::function<void(const FixtureRequest&, QTcpSocket*, const std::function<void()>&)>;

    explicit LocalHttpFixture(Responder responder)
        : responder_(std::move(responder))
    {
        thread_ = std::thread([this]() { acceptLoop(); });
        std::unique_lock lock(mutex_);
        ready_.wait(lock, [this]() { return port_ != 0 || listenFailed_; });
        require(!listenFailed_, QStringLiteral("fixture listen failed"));
    }

    ~LocalHttpFixture()
    {
        stop_ = true;
        if (thread_.joinable())
            thread_.join();
    }

    QString baseUrl() const
    {
        return QStringLiteral("http://127.0.0.1:%1").arg(port_);
    }

    QVector<FixtureRequest> requests() const
    {
        std::lock_guard lock(mutex_);
        return requests_;
    }

private:
    void acceptLoop()
    {
        QTcpServer server;
        if (!server.listen(QHostAddress::LocalHost, 0)) {
            {
                std::lock_guard lock(mutex_);
                listenFailed_ = true;
            }
            ready_.notify_all();
            return;
        }
        {
            std::lock_guard lock(mutex_);
            port_ = server.serverPort();
        }
        ready_.notify_all();
        while (!stop_) {
            if (!server.waitForNewConnection(100))
                continue;
            std::unique_ptr<QTcpSocket> socket(server.nextPendingConnection());
            if (!socket)
                continue;
            serve(socket.get());
        }
    }

    void serve(QTcpSocket* socket)
    {
        QByteArray raw;
        while (!raw.contains("\r\n\r\n") && socket->waitForReadyRead(2000))
            raw += socket->readAll();
        const int headerEnd = raw.indexOf("\r\n\r\n");
        if (headerEnd < 0) {
            socket->deleteLater();
            return;
        }
        const QList<QByteArray> lines = raw.left(headerEnd).split('\n');
        FixtureRequest request;
        if (!lines.isEmpty()) {
            const QList<QByteArray> first = lines.first().trimmed().split(' ');
            if (first.size() >= 2) {
                request.method = first[0];
                request.path = first[1];
            }
        }
        int contentLength = 0;
        for (const QByteArray& line : lines.mid(1)) {
            const QByteArray trimmed = line.trimmed();
            if (trimmed.toLower().startsWith("content-length:"))
                contentLength = trimmed.mid(15).trimmed().toInt();
            if (trimmed.toLower().startsWith("authorization:"))
                request.authorization = trimmed.mid(14).trimmed();
        }
        request.body = raw.mid(headerEnd + 4);
        while (request.body.size() < contentLength && socket->waitForReadyRead(2000))
            request.body += socket->readAll();
        {
            std::lock_guard lock(mutex_);
            requests_.append(request);
        }
        responder_(request, socket, []() {});
        socket->disconnectFromHost();
        socket->waitForDisconnected(500);
    }

    Responder responder_;
    std::thread thread_;
    std::atomic_bool stop_{false};
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    quint16 port_ = 0;
    bool listenFailed_ = false;
    QVector<FixtureRequest> requests_;
};

void respondJson(QTcpSocket* socket, int status, const QByteArray& body)
{
    const QByteArray reason = status == 200 ? "OK" : (status == 401 ? "Unauthorized" : "Error");
    const QByteArray payload = "HTTP/1.1 " + QByteArray::number(status) + " " + reason
        + "\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size())
        + "\r\nConnection: close\r\n\r\n" + body;
    socket->write(payload);
    socket->flush();
}

AiProviderConfig baseConfig(const QString& base)
{
    AiProviderConfig config;
    config.id = QStringLiteral("fixture");
    config.name = QStringLiteral("Fixture");
    config.apiBase = base;
    config.model = QStringLiteral("fixture-model");
    config.apiKey = QStringLiteral("fixture-key");
    config.timeout = 5;
    config.maxTokens = 128;
    config.temperature = 0.2;
    config.enabled = true;
    return config;
}

void testPolicy()
{
    QString endpoint;
    require(AiPolicy::resolveEndpoint(QStringLiteral("https://api.example.com"), &endpoint).ok
        && endpoint == QStringLiteral("https://api.example.com/v1/chat/completions"), QStringLiteral("base endpoint"));
    require(AiPolicy::resolveEndpoint(QStringLiteral("https://api.example.com/v1/"), &endpoint).ok
        && endpoint == QStringLiteral("https://api.example.com/v1/chat/completions"), QStringLiteral("v1 endpoint"));
    require(AiPolicy::resolveEndpoint(QStringLiteral("https://api.example.com/openai"), &endpoint).ok
        && endpoint == QStringLiteral("https://api.example.com/openai/v1/chat/completions"), QStringLiteral("openai endpoint"));
    require(AiPolicy::resolveEndpoint(QStringLiteral("https://api.example.com/v1/chat/completions"), &endpoint).ok
        && endpoint == QStringLiteral("https://api.example.com/v1/chat/completions"), QStringLiteral("complete endpoint"));
    require(!AiPolicy::resolveEndpoint(QStringLiteral("ftp://api.example.com"), &endpoint).ok, QStringLiteral("reject ftp"));
    require(!AiPolicy::resolveEndpoint(QStringLiteral("https://user:pass@api.example.com"), &endpoint).ok,
        QStringLiteral("reject userinfo"));
    require(AiPolicy::resolveModelsEndpoint(QStringLiteral("https://api.example.com/openai"), &endpoint).ok
        && endpoint == QStringLiteral("https://api.example.com/openai/v1/models"), QStringLiteral("models endpoint"));

    AiProviderConfig previous;
    previous.id = QStringLiteral("a");
    previous.apiKey = QStringLiteral("secret");
    previous.apiBase = QStringLiteral("https://api.example.com");
    previous.enabled = true;
    AiProviderConfig materialized;
    require(AiPolicy::materialize(QJsonObject{{QStringLiteral("id"), QStringLiteral("a")},
                                      {QStringLiteral("apiKey"), QJsonValue::Null},
                                      {QStringLiteral("timeout"), 0},
                                      {QStringLiteral("maxTokens"), 99999999},
                                      {QStringLiteral("temperature"), 4}},
                   &previous, &materialized).ok, QStringLiteral("materialize"));
    require(materialized.apiKey == QStringLiteral("secret"), QStringLiteral("preserve key"));
    require(materialized.timeout == 1 && materialized.maxTokens == 1000000
        && materialized.temperature == 2.0, QStringLiteral("clamp config"));

    AiSettings existing;
    existing.configs.append(previous);
    existing.defaultId = QStringLiteral("a");
    AiSettings merged;
    require(AiPolicy::merge(existing,
        {QJsonObject{{QStringLiteral("id"), QStringLiteral("a")},
            {QStringLiteral("name"), QStringLiteral("New")},
            {QStringLiteral("apiBase"), QStringLiteral("https://api.example.com")},
            {QStringLiteral("model"), QStringLiteral("fixture")},
            {QStringLiteral("apiKey"), QJsonValue::Null}}},
        QString(), &merged).ok, QStringLiteral("merge"));
    require(merged.defaultId == QStringLiteral("a") && merged.configs.first().apiKey == QStringLiteral("secret"),
        QStringLiteral("merge keeps default and key"));
    const QJsonObject view = AiPolicy::viewJson(merged);
    require(view.value(QStringLiteral("configs")).toArray().first().toObject()
                .value(QStringLiteral("apiKeySet")).toBool(), QStringLiteral("apiKeySet"));
    require(!QJsonDocument(view).toJson().contains("secret"), QStringLiteral("view omits key"));
    require(AiPolicy::merge(existing,
        {QJsonObject{{QStringLiteral("id"), QStringLiteral("a")}, {QStringLiteral("apiKey"), QString()}}},
        QString(), &merged).ok && merged.configs.first().apiKey.isEmpty(), QStringLiteral("empty clears key"));
    require(!AiPolicy::merge(existing,
        {QJsonObject{{QStringLiteral("id"), QStringLiteral("a")},
            {QStringLiteral("apiBase"), QStringLiteral("https://other.example.com")},
            {QStringLiteral("model"), QStringLiteral("fixture")}}},
        QString(), &merged).ok, QStringLiteral("missing key cannot move to another endpoint"));
    require(AiPolicy::merge(existing,
        {QJsonObject{{QStringLiteral("id"), QStringLiteral("a")},
            {QStringLiteral("apiBase"), QStringLiteral("https://api.example.com/other")},
            {QStringLiteral("model"), QStringLiteral("fixture")},
            {QStringLiteral("apiKey"), QStringLiteral("new-secret")}}},
        QString(), &merged).ok && merged.configs.first().apiKey == QStringLiteral("new-secret"),
        QStringLiteral("explicit key may move endpoint"));
    require(AiPolicy::merge(existing,
        {QJsonObject{{QStringLiteral("id"), QStringLiteral("a")},
            {QStringLiteral("apiBase"), QStringLiteral("https://api.example.com")},
            {QStringLiteral("model"), QStringLiteral("fixture")},
            {QStringLiteral("apiKey"), QString()}}},
        QString(), &merged).ok && merged.configs.first().apiKey.isEmpty(),
        QStringLiteral("empty key may move endpoint and clear"));

    require(AiPolicy::estimateTokens(QStringLiteral("hello world")) > 0, QStringLiteral("token estimate"));
    require(AiPolicy::redact(QStringLiteral("Bearer fixture-key and fixture-key"), QStringLiteral("fixture-key"))
        == QStringLiteral("Bearer [已隐藏] and [已隐藏]"), QStringLiteral("redaction"));

    QVector<AiChatMessage> normalized;
    require(AiPolicy::normalizeMessages({AiChatMessage{QStringLiteral("user"), QStringLiteral(" 你好 ")}}, &normalized).ok
        && normalized.first().content == QStringLiteral("你好"), QStringLiteral("normalize message"));
    require(!AiPolicy::normalizeMessages({AiChatMessage{QStringLiteral("system"), QStringLiteral("x")},
        AiChatMessage{QStringLiteral("user"), QStringLiteral("y")}}, &normalized).ok,
        QStringLiteral("reject system history"));
    require(!AiPolicy::normalizeMessages({AiChatMessage{QStringLiteral("user"), QStringLiteral("x")},
        AiChatMessage{QStringLiteral("assistant"), QStringLiteral("y")}}, &normalized).ok,
        QStringLiteral("last message must be user"));
    std::optional<QString> templatePrompt;
    require(AiPolicy::normalizeTemplatePrompt(QStringLiteral("  "), &templatePrompt).ok
        && !templatePrompt.has_value(), QStringLiteral("empty template prompt"));
    require(!AiPolicy::normalizeTemplatePrompt(QString(20001, QLatin1Char('x')), &templatePrompt).ok,
        QStringLiteral("template prompt limit"));
}

void testSettingsStore(const QString& root)
{
    const QString path = dataPath(root);
    const QByteArray original = QByteArrayLiteral(
        "{\"SchemaVersion\":1,\"Profiles\":[],\"Network\":{},\"localAi\":{\"ContextTokens\":12345},"
        "\"Ai\":{\"Configs\":[{\"Id\":\"online\",\"ApiKey\":\"fixture-key\",\"Model\":\"old\"}],\"DefaultId\":\"online\"}}");
    writeFile(path, original);
    AiSettingsStore store(path);
    AiSettings settings;
    QJsonObject legacy;
    require(store.load(&settings, &legacy).ok, QStringLiteral("load settings"));
    require(legacy.value(QStringLiteral("ContextTokens")).toInt() == 12345, QStringLiteral("legacy local ai"));
    require(settings.configs.size() == 1 && settings.configs.first().apiKey == QStringLiteral("fixture-key"),
        QStringLiteral("legacy config read"));
    require(readFile(path) == original, QStringLiteral("load preserves file"));

    settings.configs.first().model = QStringLiteral("updated");
    require(store.save(settings).ok, QStringLiteral("save settings"));
    require(readFile(path + QStringLiteral(".bak")) == original, QStringLiteral("backup preserves original bytes"));
    const QJsonDocument saved = QJsonDocument::fromJson(readFile(path));
    require(saved.isObject(), QStringLiteral("saved json"));
    const QJsonValue legacyValue = saved.object().value(QStringLiteral("localAi"));
    require(legacyValue.isObject() && legacyValue.toObject().value(QStringLiteral("ContextTokens")).toInt() == 12345,
        QStringLiteral("retired settings preserved"));
    AiSettingsStore reloaded(path);
    AiSettings again;
    require(reloaded.load(&again).ok && again.configs.first().model == QStringLiteral("updated"),
        QStringLiteral("reload saved settings"));
}

void testHttp(const QString& root)
{
    LocalHttpFixture fixture([](const FixtureRequest& request, QTcpSocket* socket, const std::function<void()>&) {
        if (request.path == QByteArrayLiteral("/v1/models")) {
            respondJson(socket, 200, QByteArrayLiteral(
                "{\"data\":[{\"id\":\"model-a\"},{\"id\":\"model-b\"},{\"id\":\"model-a\"},{\"name\":\"ignored\"},null]}"));
            return;
        }
        if (request.path == QByteArrayLiteral("/v1/chat/completions")) {
            if (request.body.contains("secret-key") || request.authorization.contains("secret-key")) {
                respondJson(socket, 401, QByteArrayLiteral("{\"error\":{\"message\":\"bad key secret-key\"}}"));
                return;
            }
            const QJsonObject payload = QJsonDocument::fromJson(request.body).object();
            if (payload.value(QStringLiteral("model")).toString() == QStringLiteral("missing-usage")) {
                respondJson(socket, 200, QByteArrayLiteral("{\"choices\":[{\"message\":{\"content\":\"hello world\"}}]}"));
                return;
            }
            respondJson(socket, 200, QByteArrayLiteral(
                "{\"choices\":[{\"message\":{\"content\":\"你好，世界\"}}],\"usage\":{\"completion_tokens\":12}}"));
            return;
        }
        respondJson(socket, 404, QByteArrayLiteral("{\"error\":{\"message\":\"not found\"}}"));
    });

    const QString path = dataPath(root);
    AiService service(path);
    AiSettings initial;
    initial.configs.append(baseConfig(fixture.baseUrl()));
    initial.defaultId = initial.configs.first().id;
    require(service.settingsStore().save(initial).ok, QStringLiteral("seed settings"));

    QJsonObject result;
    require(service.readConfigs(&result).ok, QStringLiteral("read configs"));
    require(result.value(QStringLiteral("configs")).toArray().size() == 1, QStringLiteral("config count"));
    require(!QJsonDocument(result).toJson().contains("fixture-key"), QStringLiteral("config view redacts key"));

    std::atomic_bool cancelList{true};
    const auto listStarted = std::chrono::steady_clock::now();
    const AiError cancelledList = service.listModels(QJsonObject{{QStringLiteral("config"),
                                                                    QJsonObject{{QStringLiteral("id"), QStringLiteral("fixture")},
                                                                        {QStringLiteral("apiBase"), fixture.baseUrl()},
                                                                        {QStringLiteral("model"), QStringLiteral("fixture-model")}}}},
        &result, &cancelList);
    const auto listElapsed = std::chrono::steady_clock::now() - listStarted;
    require(!cancelledList.ok && cancelledList.code == QStringLiteral("cancelled")
            && listElapsed < std::chrono::seconds(5),
        QStringLiteral("pre-cancelled list models: ok=%1 code=%2 elapsed=%3ms")
            .arg(cancelledList.ok).arg(cancelledList.code)
            .arg(std::chrono::duration_cast<std::chrono::milliseconds>(listElapsed).count()));

    require(service.listModels(QJsonObject{{QStringLiteral("config"),
                                               QJsonObject{{QStringLiteral("id"), QStringLiteral("fixture")},
                                                   {QStringLiteral("apiBase"), fixture.baseUrl()},
                                                   {QStringLiteral("model"), QStringLiteral("fixture-model")}}}},
                   &result).ok, QStringLiteral("list models call"));
    require(result.value(QStringLiteral("ok")).toBool(), QStringLiteral("list models ok"));
    const QJsonArray models = result.value(QStringLiteral("models")).toArray();
    require(models.size() == 2 && models.at(0).toString() == QStringLiteral("model-a")
        && models.at(1).toString() == QStringLiteral("model-b"), QStringLiteral("models normalized"));

    require(service.testConfig(QJsonObject{{QStringLiteral("config"),
                                      QJsonObject{{QStringLiteral("id"), QStringLiteral("fixture")},
                                          {QStringLiteral("apiBase"), fixture.baseUrl()},
                                          {QStringLiteral("model"), QStringLiteral("fixture-model")}}}},
                   &result).ok, QStringLiteral("test config call"));
    require(result.value(QStringLiteral("ok")).toBool(), QStringLiteral("test config ok"));

    require(service.chat(QJsonObject{{QStringLiteral("configId"), QStringLiteral("fixture")},
                                 {QStringLiteral("messages"), QJsonArray{QJsonObject{
                                      {QStringLiteral("role"), QStringLiteral("user")},
                                      {QStringLiteral("content"), QStringLiteral("你好")}}}}},
                   &result).ok, QStringLiteral("chat call"));
    require(result.value(QStringLiteral("ok")).toBool()
        && result.value(QStringLiteral("content")).toString() == QStringLiteral("你好，世界")
        && result.value(QStringLiteral("completionTokens")).toInt() == 12
        && !result.value(QStringLiteral("tokensEstimated")).toBool(), QStringLiteral("chat usage"));

    AiSettings configWithPrompts = initial;
    configWithPrompts.configs.first().systemPrompt = QStringLiteral("系统规则");
    require(service.settingsStore().save(configWithPrompts).ok, QStringLiteral("save prompts"));
    require(service.chat(QJsonObject{{QStringLiteral("configId"), QStringLiteral("fixture")},
                                 {QStringLiteral("templatePrompt"), QStringLiteral("模板规则")},
                                 {QStringLiteral("messages"), QJsonArray{
                                      QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), QStringLiteral("旧问题")}},
                                      QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("content"), QStringLiteral("旧回复")}},
                                      QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), QStringLiteral("新问题")}}}}},
                   &result).ok, QStringLiteral("prompt order chat"));
    const QVector<FixtureRequest> requests = fixture.requests();
    const auto chatRequest = std::find_if(requests.crbegin(), requests.crend(),
        [](const FixtureRequest& item) { return item.path == QByteArrayLiteral("/v1/chat/completions"); });
    require(chatRequest != requests.crend(), QStringLiteral("chat request captured"));
    const QJsonArray sentMessages = QJsonDocument::fromJson(chatRequest->body).object()
        .value(QStringLiteral("messages")).toArray();
    require(sentMessages.size() == 5
        && sentMessages.at(0).toObject().value(QStringLiteral("role")).toString() == QStringLiteral("system")
        && sentMessages.at(0).toObject().value(QStringLiteral("content")).toString() == QStringLiteral("系统规则")
        && sentMessages.at(1).toObject().value(QStringLiteral("content")).toString() == QStringLiteral("模板规则")
        && sentMessages.at(2).toObject().value(QStringLiteral("content")).toString() == QStringLiteral("旧问题")
        && sentMessages.at(4).toObject().value(QStringLiteral("content")).toString() == QStringLiteral("新问题"),
        QStringLiteral("system/template/history order"));

    configWithPrompts.configs.first().model = QStringLiteral("missing-usage");
    AiRequestOutcome outcome;
    require(service.chatWithProvider(configWithPrompts.configs.first(),
        {AiChatMessage{QStringLiteral("user"), QStringLiteral("hi")}}, {}, &outcome).ok,
        QStringLiteral("estimate chat"));
    require(outcome.content == QStringLiteral("hello world") && outcome.tokensEstimated
        && outcome.completionTokens > 0, QStringLiteral("estimated tokens"));

    AiProviderConfig bad = baseConfig(fixture.baseUrl());
    bad.apiKey = QStringLiteral("secret-key");
    AiRequestOutcome failureOutcome;
    const AiError error = service.chatWithProvider(bad,
        {AiChatMessage{QStringLiteral("user"), QStringLiteral("hi")}}, {}, &failureOutcome);
    require(!error.ok && failureOutcome.error.contains(QStringLiteral("[已隐藏]"))
        && !failureOutcome.error.contains(QStringLiteral("secret-key")), QStringLiteral("chat error redaction"));

    require(service.recordUsage(QStringLiteral("conversation-1"), AiRequestOutcome{
        true, QStringLiteral("reply"), {}, 12, false, 2000, {}}).ok, QStringLiteral("record usage"));
    AiUsageStats stats;
    require(service.usageStats(QStringLiteral("conversation-1"), &stats).ok
        && stats.tokens == 12 && stats.elapsedMs == 2000 && stats.tokensPerSecond == 6.0,
        QStringLiteral("usage stats"));

    AiSettingsStore store(path);
    AiProviderConfig timeoutConfig = baseConfig(QStringLiteral("http://127.0.0.1:1"));
    timeoutConfig.timeout = 1;
    AiRequestOutcome timeoutOutcome;
    const auto started = std::chrono::steady_clock::now();
    require(!service.chatWithProvider(timeoutConfig,
        {AiChatMessage{QStringLiteral("user"), QStringLiteral("hi")}}, {}, &timeoutOutcome).ok,
        QStringLiteral("connection failure reported"));
    require(timeoutOutcome.elapsedMs >= 0
        && std::chrono::steady_clock::now() - started < std::chrono::seconds(5),
        QStringLiteral("timeout bounded"));
}

void testAgentsAndTemplates(const QString& root)
{
    AiAgentStore store(root);
    AiConversation conversation;
    require(store.upsertConversation(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("c1")},
        {QStringLiteral("title"), QStringLiteral("测试")},
        {QStringLiteral("messages"), QJsonArray{QJsonObject{
             {QStringLiteral("id"), QStringLiteral("m1")},
             {QStringLiteral("role"), QStringLiteral("user")},
             {QStringLiteral("content"), QStringLiteral("你好")}}}}}, &conversation).ok,
        QStringLiteral("upsert conversation"));
    QJsonObject listed;
    require(store.listConversations(&listed).ok
        && listed.value(QStringLiteral("conversations")).toArray().size() == 1, QStringLiteral("list conversations"));
    require(store.appendMessage(QStringLiteral("c1"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("m2")},
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("content"), QStringLiteral("回复")}}, &conversation).ok
        && conversation.messages.size() == 2, QStringLiteral("append message"));
    AiConversation loaded;
    require(store.getConversation(QStringLiteral("c1"), &loaded).ok && loaded.messages.size() == 2,
        QStringLiteral("get conversation"));

    AiPromptTemplate promptTemplate;
    require(store.upsertTemplate(QJsonObject{{QStringLiteral("id"), QStringLiteral("t1")},
        {QStringLiteral("name"), QStringLiteral("模板")},
        {QStringLiteral("category"), QStringLiteral("分类")},
        {QStringLiteral("content"), QStringLiteral("内容")}}, &promptTemplate).ok,
        QStringLiteral("upsert template"));
    QVector<AiPromptTemplate> templates;
    require(store.loadTemplates(&templates).ok && templates.size() == 1, QStringLiteral("load templates"));
    require(readFile(store.templatesPath()).trimmed().startsWith('['), QStringLiteral("templates stored as browser array"));

    QJsonObject exported;
    require(store.exportLocalStorage(&exported).ok, QStringLiteral("export localStorage"));
    require(exported.value(QStringLiteral("workspaceStorageKey")).toString()
            == QStringLiteral("chuangjie.agents.workspace.v1")
        && exported.value(QStringLiteral("templateStorageKey")).toString()
            == QStringLiteral("chuangjie.agents.prompt-templates.v1"),
        QStringLiteral("storage keys"));

    QTemporaryDir importedRoot;
    require(importedRoot.isValid(), QStringLiteral("import temp"));
    AiAgentStore imported(importedRoot.path());
    QJsonObject payload{
        {QStringLiteral("workspace"), QJsonObject{
             {QStringLiteral("conversations"), QJsonArray{QJsonObject{
                  {QStringLiteral("id"), QStringLiteral("legacy-c")},
                  {QStringLiteral("messages"), QJsonArray{QJsonObject{
                       {QStringLiteral("id"), QStringLiteral("legacy-m")},
                       {QStringLiteral("role"), QStringLiteral("user")},
                       {QStringLiteral("content"), QStringLiteral("旧会话")}}}}}}},
             {QStringLiteral("activeId"), QStringLiteral("legacy-c")}}},
        {QStringLiteral("templates"), QJsonArray{QJsonObject{
             {QStringLiteral("id"), QStringLiteral("legacy-t")},
             {QStringLiteral("name"), QStringLiteral("旧模板")},
             {QStringLiteral("content"), QStringLiteral("旧内容")}}}},
    };
    QJsonObject importedResult;
    require(imported.importLocalStorage(payload, &importedResult).ok, QStringLiteral("import localStorage"));
    require(importedResult.value(QStringLiteral("importedConversations")).toInt() == 1
        && importedResult.value(QStringLiteral("importedTemplates")).toInt() == 1,
        QStringLiteral("import counts"));
    require(imported.importLocalStorage(payload, &importedResult).ok
        && importedResult.value(QStringLiteral("importedConversations")).toInt() == 0,
        QStringLiteral("import idempotent"));
    AiConversation importedConversation;
    require(imported.getConversation(QStringLiteral("legacy-c"), &importedConversation).ok
        && importedConversation.messages.size() == 1, QStringLiteral("object workspace activeId import"));
    QJsonObject listedAfterImport;
    require(imported.listConversations(&listedAfterImport).ok
        && listedAfterImport.value(QStringLiteral("activeId")).toString() == QStringLiteral("legacy-c"),
        QStringLiteral("object workspace activeId retained"));

    QTemporaryDir stringWorkspaceRoot;
    require(stringWorkspaceRoot.isValid(), QStringLiteral("string workspace temp"));
    AiAgentStore stringWorkspaceStore(stringWorkspaceRoot.path());
    const QString serializedWorkspace = QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("conversations"), QJsonArray{QJsonObject{
             {QStringLiteral("id"), QStringLiteral("string-c")},
             {QStringLiteral("messages"), QJsonArray{QJsonObject{
                  {QStringLiteral("id"), QStringLiteral("string-m")},
                  {QStringLiteral("role"), QStringLiteral("user")},
                  {QStringLiteral("content"), QStringLiteral("字符串会话")}}}}}}},
        {QStringLiteral("activeId"), QStringLiteral("string-c")}}).toJson(QJsonDocument::Compact));
    QJsonObject stringImport;
    require(stringWorkspaceStore.importLocalStorage(QJsonObject{
        {QStringLiteral("workspace"), serializedWorkspace}}, &stringImport).ok,
        QStringLiteral("string workspace import"));
    QJsonObject stringListed;
    require(stringWorkspaceStore.listConversations(&stringListed).ok
        && stringListed.value(QStringLiteral("activeId")).toString() == QStringLiteral("string-c"),
        QStringLiteral("string workspace activeId retained"));

    const QString originalConversation = readFile(imported.workspacePath());
    AiConversation idempotentConversation;
    require(imported.appendMessage(QStringLiteral("legacy-c"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("legacy-m")},
            {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("content"), QStringLiteral("重复消息")}},
        &idempotentConversation).ok
        && idempotentConversation.messages.size() == 1
        && readFile(imported.workspacePath()) == originalConversation,
        QStringLiteral("append message idempotent by id"));

    QJsonObject oversizedMessage = QJsonObject{{QStringLiteral("id"), QStringLiteral("too-long")},
        {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("content"), QString(20001, QLatin1Char('x'))}};
    const AiError oversizedError = imported.appendMessage(
        QStringLiteral("legacy-c"), oversizedMessage, &idempotentConversation);
    require(!oversizedError.ok && oversizedError.code == QStringLiteral("invalid_content"),
        QStringLiteral("oversized message rejected"));

    bool removed = false;
    require(store.deleteConversation(QStringLiteral("c1"), &removed).ok && removed, QStringLiteral("delete conversation"));
    require(store.deleteTemplate(QStringLiteral("t1"), &removed).ok && removed, QStringLiteral("delete template"));
}

void run(const QString& name, const std::function<void(const QString&)>& body)
{
    QTemporaryDir temporary;
    require(temporary.isValid(), QStringLiteral("temporary directory failed"));
    std::cout << "[RUN] " << name.toStdString() << std::endl;
    body(temporary.path());
    std::cout << "[PASS] " << name.toStdString() << std::endl;
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    try {
        run(QStringLiteral("policy validation and redaction"), [](const QString&) { testPolicy(); });
        run(QStringLiteral("settings compatibility and backup"), testSettingsStore);
        run(QStringLiteral("local HTTP models chat prompts usage errors"), testHttp);
        run(QStringLiteral("conversation template and localStorage CRUD"), testAgentsAndTemplates);
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
    return 0;
}
