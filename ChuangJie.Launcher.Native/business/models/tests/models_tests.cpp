#include "cj/business/models/models.hpp"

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
#include <QUuid>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#if defined(Q_OS_WIN)
#    include <Windows.h>
#endif

using namespace cj::business::models;

namespace {

void require(bool condition, const QString& message)
{
    if (!condition)
        throw std::runtime_error(message.toStdString());
}

QJsonValue identityFor(const QString& root, const QString& scope = QString())
{
    QJsonObject identity{
        {QStringLiteral("protocol"), scope.isEmpty() ? 1 : 2},
        {QStringLiteral("comfyPath"), QDir(root).filePath(QStringLiteral("ComfyUI"))},
        {QStringLiteral("userDirectory"), QDir(root).filePath(QStringLiteral("用户"))},
        {QStringLiteral("userId"), QStringLiteral("default")},
        {QStringLiteral("libraryPath"), QDir(root).filePath(QStringLiteral("库"))},
        {QStringLiteral("roots"), QJsonArray{QDir(root).filePath(QStringLiteral("模型"))}},
    };
    if (!scope.isEmpty())
        identity.insert(QStringLiteral("scope"), scope);
    return identity;
}

struct FakeTransport {
    bool listening = false;
    bool leaseFails = false;
    QString leaseError;
    QString listenError;
    int listeningChecks = 0;
    int leases = 0;
    int processCalls = 0;
    int httpCalls = 0;
    QJsonValue localDescribe = identityFor(QStringLiteral("C:/fixture"));
    QJsonValue remoteIdentity = identityFor(QStringLiteral("C:/fixture"));
    QJsonValue localOperationResult = QJsonObject{{QStringLiteral("saved"), true}};
    QString localOperationCode;
    QString localOperationError;
    int localExitCode = 0;
    bool localTimedOut = false;
    bool localCancelled = false;
    bool localStartFailed = false;
    bool localTooLarge = false;
    int remoteIdentityStatus = 200;
    int remoteOperationStatus = 200;
    bool remoteTimedOut = false;
    bool remoteCancelled = false;
    bool remoteTransportFailed = false;
    QString remoteOperationCode;
    QString remoteOperationError;
    QByteArray lastProcessInput;
    QJsonObject lastProcessPayload;
    QVector<QPair<QByteArray, QByteArray>> lastHttpHeaders;
    QUrl lastHttpUrl;
    QByteArray lastHttpBody;
    QByteArray lastHttpMethod;
    std::vector<std::function<void(const QJsonObject&)>> processHooks;
};

class FakeProcess final : public ProcessPort {
public:
    explicit FakeProcess(FakeTransport& state) : state_(state) {}

    ProcessOutcome run(const ProcessInvocation& invocation,
        std::atomic_bool* cancel,
        std::chrono::milliseconds timeout) override
    {
        Q_UNUSED(cancel);
        Q_UNUSED(timeout);
        ++state_.processCalls;
        state_.lastProcessInput = invocation.standardInput;
        state_.lastProcessPayload = QJsonDocument::fromJson(invocation.standardInput).object();
        for (const auto& hook : state_.processHooks)
            hook(state_.lastProcessPayload);
        const QString operation = state_.lastProcessPayload.value(QStringLiteral("operation")).toString();

        ProcessOutcome outcome;
        if (state_.localStartFailed) {
            outcome.startFailed = true;
            outcome.error = QStringLiteral("start failed");
            return outcome;
        }
        if (state_.localTimedOut && operation != QStringLiteral("describe")) {
            outcome.timedOut = true;
            return outcome;
        }
        if (state_.localCancelled) {
            outcome.cancelled = true;
            return outcome;
        }
        if (state_.localTooLarge) {
            outcome.outputTooLarge = true;
            return outcome;
        }
        if (!state_.localOperationCode.isEmpty() && operation != QStringLiteral("describe")) {
            outcome.exitCode = 0;
            outcome.standardOutput = QJsonDocument(QJsonObject{
                {QStringLiteral("ok"), false},
                {QStringLiteral("error"), state_.localOperationError},
                {QStringLiteral("code"), state_.localOperationCode},
            }).toJson(QJsonDocument::Compact);
            return outcome;
        }
        const QJsonValue result = operation == QStringLiteral("describe")
            ? state_.localDescribe
            : state_.localOperationResult;
        outcome.exitCode = state_.localExitCode;
        outcome.standardOutput = QJsonDocument(QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("result"), result},
        }).toJson(QJsonDocument::Compact) + '\n';
        return outcome;
    }

private:
    FakeTransport& state_;
};

class FakeHttp final : public HttpPort {
public:
    explicit FakeHttp(FakeTransport& state) : state_(state) {}

    HttpOutcome send(const HttpRequest& request,
        std::atomic_bool* cancel,
        std::chrono::milliseconds timeout) override
    {
        Q_UNUSED(cancel);
        Q_UNUSED(timeout);
        ++state_.httpCalls;
        state_.lastHttpHeaders = request.headers;
        state_.lastHttpUrl = request.url;
        state_.lastHttpBody = request.body;
        state_.lastHttpMethod = request.method;
        HttpOutcome outcome;
        if (state_.remoteTimedOut) {
            outcome.timedOut = true;
            return outcome;
        }
        if (state_.remoteCancelled) {
            outcome.cancelled = true;
            return outcome;
        }
        if (state_.remoteTransportFailed) {
            outcome.transportFailed = true;
            outcome.error = QStringLiteral("fixture transport failure");
            return outcome;
        }
        const bool identity = request.url.path().endsWith(QStringLiteral("/identity"));
        outcome.status = identity ? state_.remoteIdentityStatus : state_.remoteOperationStatus;
        if (outcome.status >= 200 && outcome.status < 300) {
            outcome.body = QJsonDocument(identity
                ? state_.remoteIdentity.toObject()
                : state_.localOperationResult.toObject()).toJson(QJsonDocument::Compact);
        } else {
            outcome.body = QJsonDocument(QJsonObject{
                {QStringLiteral("error"), state_.remoteOperationError.isEmpty()
                    ? QStringLiteral("fixture error") : state_.remoteOperationError},
                {QStringLiteral("code"), state_.remoteOperationCode.isEmpty()
                    ? QStringLiteral("FIXTURE") : state_.remoteOperationCode},
            }).toJson(QJsonDocument::Compact);
        }
        return outcome;
    }

private:
    FakeTransport& state_;
};

struct FakeLease final : EnvironmentLease {};

class FakeEnvironment final : public EnvironmentPort {
public:
    explicit FakeEnvironment(FakeTransport& state) : state_(state) {}

    int currentProcessId() const override { return 4242; }
    bool canProvideOfflineProof(const QString&) const override { return true; }
    bool isListening(const QString&, int, QString* error) const override
    {
        ++state_.listeningChecks;
        if (!state_.listenError.isEmpty()) {
            if (error != nullptr)
                *error = state_.listenError;
            return false;
        }
        return state_.listening;
    }
    std::unique_ptr<EnvironmentLease> acquireEnvironmentLease(
        const QString&,
        std::chrono::milliseconds,
        std::atomic_bool*,
        QString* error) override
    {
        ++state_.leases;
        if (state_.leaseFails) {
            if (error != nullptr)
                *error = state_.leaseError;
            return {};
        }
        return std::make_unique<FakeLease>();
    }

private:
    FakeTransport& state_;
};

struct ServiceFixture {
    FakeTransport state;
    FakeProcess process{state};
    FakeHttp http{state};
    FakeEnvironment environment{state};
    std::vector<ServiceEvent> events;
    ServiceOptions options;
    ModelsService service;
    BridgeEnvironment environmentProfile;
    QFile bridgeFile;

    ServiceFixture()
        : service(process, http, environment, makeOptions()),
          bridgeFile(QDir(QDir::tempPath()).filePath(
              QStringLiteral("cj-models-fake-bridge-") + QUuid::createUuid().toString(QUuid::WithoutBraces)
              + QStringLiteral(".py")))
    {
        require(bridgeFile.open(QIODevice::WriteOnly), QStringLiteral("无法创建测试桥接占位文件"));
        bridgeFile.close();
        environmentProfile.id = QStringLiteral("fixture");
        environmentProfile.comfyPath = QStringLiteral("C:/fixture/ComfyUI");
        environmentProfile.pythonPath = QStringLiteral("python");
        environmentProfile.bridgePath = bridgeFile.fileName();
        environmentProfile.port = 18188;
    }
    ~ServiceFixture()
    {
        bridgeFile.remove();
    }

    ServiceOptions makeOptions()
    {
        options.eventSink = [this](const ServiceEvent& event) { events.push_back(event); };
        return options;
    }
};

BridgeRequest requestFor(const QString& operation,
    QJsonObject body = {},
    QJsonObject query = {},
    QJsonValue identity = QJsonValue(QJsonValue::Undefined))
{
    BridgeRequest request;
    request.environmentId = QStringLiteral("fixture");
    request.operation = operation;
    request.body = std::move(body);
    request.query = std::move(query);
    request.expectedIdentity = std::move(identity);
    return request;
}

void testScopeAndIdentity()
{
    LibraryScope scope = LibraryScope::Lora;
    require(parseScope(QStringLiteral("model"), &scope) && scope == LibraryScope::Model, QStringLiteral("scope parse"));
    require(scopeFolderNames(LibraryScope::Clip) == QStringList({QStringLiteral("text_encoders"), QStringLiteral("clip")}),
        QStringLiteral("clip roots"));
    const QJsonValue a = QJsonObject{
        {QStringLiteral("scope"), QStringLiteral("model")},
        {QStringLiteral("comfyPath"), QStringLiteral("C:/A")},
        {QStringLiteral("userDirectory"), QStringLiteral("C:/U")},
        {QStringLiteral("userId"), QStringLiteral("default")},
        {QStringLiteral("libraryPath"), QStringLiteral("C:/L")},
        {QStringLiteral("roots"), QJsonArray{QStringLiteral("C:/M")}},
    };
    QJsonObject changed = a.toObject();
    changed.insert(QStringLiteral("comfyPath"), QStringLiteral("c:/a"));
    require(sameIdentity(a, changed, true), QStringLiteral("path comparison must be case-insensitive"));
    changed.insert(QStringLiteral("userId"), QStringLiteral("Default"));
    require(!sameIdentity(a, changed, true), QStringLiteral("user comparison must be case-sensitive"));
    changed.remove(QStringLiteral("userId"));
    changed.insert(QStringLiteral("userId"), QStringLiteral("default"));
    changed.insert(QStringLiteral("scope"), QStringLiteral("MODEL"));
    require(!sameIdentity(a, changed, true), QStringLiteral("scope comparison must be case-sensitive"));
    changed.insert(QStringLiteral("scope"), QStringLiteral("model"));
    changed.insert(QStringLiteral("roots"), QJsonArray{QStringLiteral("C:/Other")});
    require(!sameIdentity(a, changed, true), QStringLiteral("root change accepted"));
    require(identityHeader(a).size() > 20, QStringLiteral("identity header"));
    require(identityHeader(QJsonValue(QStringLiteral("not-an-object"))).isEmpty(),
        QStringLiteral("non-object identity header accepted"));
    require(resolveLocalHost(QStringLiteral("0.0.0.0"), nullptr, nullptr), QStringLiteral("wildcard local"));
    QString error;
    require(!resolveLocalHost(QStringLiteral("203.0.113.17"), nullptr, &error),
        QStringLiteral("remote host accepted"));
}

void testModelDescribeAndWriteIdentity()
{
    ServiceFixture fixture;
    fixture.state.localDescribe = identityFor(QStringLiteral("C:/fixture"), QStringLiteral("clip"));
    const ServiceResult described = fixture.service.describe(fixture.environmentProfile, LibraryScope::Clip);
    require(described.ok && described.mode == ServiceMode::Offline,
        QStringLiteral("model describe failed: ") + described.code + QStringLiteral(" / ") + described.error);
    require(fixture.state.processCalls == 1, QStringLiteral("describe should make one local call"));
    require(fixture.state.lastProcessPayload.value(QStringLiteral("query")).toObject()
        .value(QStringLiteral("scope")).toString() == QStringLiteral("clip"),
        QStringLiteral("scope was not bound into describe query"));
    require(fixture.state.lastProcessPayload.value(QStringLiteral("offlineProof")).toObject()
        .value(QStringLiteral("parentPid")).toInt() == 4242,
        QStringLiteral("offline proof parent pid"));

    fixture.state.localOperationResult = QJsonObject{{QStringLiteral("id"), QStringLiteral("cat")}};
    fixture.state.listening = true;
    const ServiceResult blocked = fixture.service.saveCategory(fixture.environmentProfile,
        LibraryScope::Clip,
        QJsonObject{{QStringLiteral("id"), QStringLiteral("cat")}, {QStringLiteral("revision"), 0}},
        described.identity);
    require(!blocked.ok && blocked.code == QStringLiteral("server_running"),
        QStringLiteral("running server did not block model write: ") + blocked.code + QStringLiteral(" / ") + blocked.error);
    require(fixture.state.leases == 0 && fixture.state.httpCalls == 0,
        QStringLiteral("model write touched HTTP or lease while running"));

    fixture.state.listening = false;
    const ServiceResult saved = fixture.service.saveCategory(fixture.environmentProfile,
        LibraryScope::Clip,
        QJsonObject{{QStringLiteral("id"), QStringLiteral("cat")}, {QStringLiteral("revision"), 0}},
        described.identity);
    require(saved.ok && saved.mode == ServiceMode::Offline, QStringLiteral("model write failed"));
    require(fixture.state.leases == 0, QStringLiteral("native code acquired the Python writer's lock"));
    require(fixture.state.lastProcessPayload.value(QStringLiteral("expectedIdentity")).toObject()
        .value(QStringLiteral("scope")).toString() == QStringLiteral("clip"),
        QStringLiteral("model write did not bind expected identity"));
    require(fixture.events.size() >= 4, QStringLiteral("service events missing"));
}

void testLoraOnlineAndNoFallback()
{
    ServiceFixture fixture;
    fixture.state.localDescribe = identityFor(QStringLiteral("C:/fixture"));
    fixture.state.remoteIdentity = identityFor(QStringLiteral("C:/fixture"));
    QJsonObject remote = fixture.state.remoteIdentity.toObject();
    remote.insert(QStringLiteral("instanceId"), QStringLiteral("instance-A"));
    fixture.state.remoteIdentity = remote;
    fixture.state.localOperationResult = QJsonObject{{QStringLiteral("items"), QJsonArray{}}};
    fixture.state.listening = true;

    const auto described = fixture.service.describe(fixture.environmentProfile, LibraryScope::Lora);
    require(described.ok && described.mode == ServiceMode::Online && fixture.state.httpCalls == 1,
        QStringLiteral("LoRA describe must verify the running service identity"));
    fixture.state.httpCalls = 0;
    fixture.state.processCalls = 0;

    const ServiceResult result = fixture.service.listLibrary(fixture.environmentProfile,
        LibraryScope::Lora,
        QJsonObject{{QStringLiteral("limit"), 24}},
        QJsonValue(QJsonValue::Undefined));
    require(result.ok && result.mode == ServiceMode::Online, QStringLiteral("online LoRA read failed"));
    require(fixture.state.processCalls == 1, QStringLiteral("online path should describe locally once"));
    require(fixture.state.httpCalls == 2, QStringLiteral("online path should probe identity and operation"));
    require(fixture.state.lastHttpHeaders.contains(
        {QByteArrayLiteral("X-CJ-LoRA-Identity"),
            identityHeader(fixture.state.remoteIdentity)}),
        QStringLiteral("bound remote identity header missing"));

    fixture.state.remoteIdentityStatus = 409;
    const ServiceResult mismatch = fixture.service.saveLoraMetadata(fixture.environmentProfile,
        QJsonObject{{QStringLiteral("file"), QStringLiteral("a.safetensors")}},
        identityFor(QStringLiteral("C:/fixture")));
    require(!mismatch.ok && mismatch.code == QStringLiteral("identity_mismatch"),
        QStringLiteral("409 identity mismatch not rejected"));
    require(fixture.state.httpCalls == 3, QStringLiteral("409 should stop before operation request"));

    fixture.state.remoteIdentityStatus = 200;
    fixture.state.remoteOperationStatus = 500;
    fixture.state.remoteOperationError = QStringLiteral("server failure");
    fixture.state.listening = true;
    const int processesBefore = fixture.state.processCalls;
    const ServiceResult failed = fixture.service.saveLoraMetadata(fixture.environmentProfile,
        QJsonObject{{QStringLiteral("file"), QStringLiteral("a.safetensors")}},
        identityFor(QStringLiteral("C:/fixture")));
    require(!failed.ok && failed.code == QStringLiteral("http_500"),
        QStringLiteral("online failure code"));
    require(fixture.state.processCalls == processesBefore + 1
            && fixture.state.httpCalls == 5
            && fixture.state.lastHttpMethod == QByteArrayLiteral("POST"),
        QStringLiteral("online failure must not retry or fall back to offline"));
    require(failed.uncertainWrite, QStringLiteral("5xx write should be uncertain"));

    fixture.state.remoteOperationStatus = 409;
    const ServiceResult conflict = fixture.service.saveLoraMetadata(fixture.environmentProfile,
        QJsonObject{{QStringLiteral("file"), QStringLiteral("a.safetensors")}},
        identityFor(QStringLiteral("C:/fixture")));
    require(!conflict.ok && conflict.mode == ServiceMode::Conflict && conflict.code == QStringLiteral("conflict"),
        QStringLiteral("409 operation should be conflict"));

    fixture.state.remoteOperationStatus = 200;
    fixture.state.remoteTimedOut = true;
    const ServiceResult timeout = fixture.service.listLibrary(fixture.environmentProfile,
        LibraryScope::Lora, {});
    require(!timeout.ok && timeout.code == QStringLiteral("connection_error") && !timeout.uncertainWrite,
        QStringLiteral("online timeout mapping"));
}

void testLoraOfflineSerializationAndTimeout()
{
    ServiceFixture fixture;
    fixture.state.localDescribe = identityFor(QStringLiteral("C:/fixture"));
    fixture.state.localOperationResult = QJsonObject{{QStringLiteral("saved"), true}};
    fixture.state.listening = false;
    const QJsonValue identity = fixture.state.localDescribe;

    const ServiceResult saved = fixture.service.saveCategory(fixture.environmentProfile,
        LibraryScope::Lora,
        QJsonObject{{QStringLiteral("id"), QStringLiteral("cat")}, {QStringLiteral("name"), QStringLiteral("中文")},
            {QStringLiteral("revision"), 0}},
        identity);
    require(saved.ok && saved.mode == ServiceMode::Offline, QStringLiteral("offline LoRA write failed"));
    require(fixture.state.leases == 0, QStringLiteral("native code acquired the Python writer's lock"));
    require(fixture.state.lastProcessPayload.value(QStringLiteral("body")).toObject()
        .value(QStringLiteral("name")).toString() == QStringLiteral("中文"),
        QStringLiteral("UTF-8 body did not reach bridge"));
    require(fixture.state.lastProcessPayload.value(QStringLiteral("offlineProof")).toObject()
        .value(QStringLiteral("state")).toString() == QStringLiteral("stopped"),
        QStringLiteral("offline proof state"));

    fixture.state.localTimedOut = true;
    const ServiceResult timeout = fixture.service.saveLoraMetadata(fixture.environmentProfile,
        QJsonObject{{QStringLiteral("file"), QStringLiteral("a.safetensors")}}, identity);
    require(!timeout.ok && timeout.code == QStringLiteral("timeout") && timeout.uncertainWrite,
        QStringLiteral("local write timeout must remain uncertain"));

    fixture.state.localTimedOut = false;
    fixture.state.localDescribe = QJsonValue(QJsonValue::Object);
    fixture.state.localDescribe = QJsonObject{
        {QStringLiteral("protocol"), 2},
        {QStringLiteral("comfyPath"), QStringLiteral("C:/fixture/ComfyUI")},
        {QStringLiteral("userDirectory"), QStringLiteral("C:/fixture/用户")},
        {QStringLiteral("userId"), QStringLiteral("default")},
        {QStringLiteral("libraryPath"), QStringLiteral("C:/fixture/库")},
        {QStringLiteral("roots"), QJsonArray{QStringLiteral("C:/fixture/模型")}},
    };
    QJsonObject stale = fixture.state.localDescribe.toObject();
    stale.insert(QStringLiteral("roots"), QJsonArray{QStringLiteral("C:/fixture/其他")});
    const int processesBefore = fixture.state.processCalls;
    const ServiceResult mismatch = fixture.service.saveLoraMetadata(fixture.environmentProfile,
        QJsonObject{{QStringLiteral("file"), QStringLiteral("a.safetensors")}}, stale);
    require(!mismatch.ok && mismatch.code == QStringLiteral("identity_mismatch"),
        QStringLiteral("stale identity was not rejected"));
    require(fixture.state.processCalls == processesBefore + 1,
        QStringLiteral("stale identity should stop after describe"));
}

void testEnvironmentOperationGate()
{
    QTemporaryDir temporary;
    require(temporary.isValid(), QStringLiteral("operation gate fixture failed"));
    const QString path = temporary.path();
    EnvironmentOperationGate gate;
    auto first = gate.acquire(path, std::chrono::milliseconds(100), nullptr, nullptr);
    require(first.has_value(), QStringLiteral("first operation was not admitted"));
    std::atomic_bool admitted = true;
    std::jthread concurrent([&] {
        admitted = gate.acquire(QDir(path).filePath(QStringLiteral(".")),
            std::chrono::milliseconds(100), nullptr, nullptr).has_value();
    });
    concurrent.join();
    require(!admitted, QStringLiteral("concurrent operation entered the same environment"));
    first.reset();
    require(gate.acquire(path, std::chrono::milliseconds(100), nullptr, nullptr).has_value(),
        QStringLiteral("operation gate remained locked"));
}

void testValidationAndEvents()
{
    ServiceFixture fixture;
    const ServiceResult invalid = fixture.service.executeModel(fixture.environmentProfile,
        LibraryScope::Model,
        requestFor(QStringLiteral("delete-lora-file")),
        nullptr);
    require(!invalid.ok && invalid.code == QStringLiteral("invalid_operation"),
        QStringLiteral("model scope accepted LoRA-only operation"));
    require(fixture.state.processCalls == 0, QStringLiteral("invalid operation reached bridge"));

    const ServiceResult missingIdentity = fixture.service.saveModelMetadata(fixture.environmentProfile,
        LibraryScope::Vae,
        QJsonObject{{QStringLiteral("file"), QStringLiteral("a.gguf")}},
        QJsonValue(QJsonValue::Undefined));
    require(!missingIdentity.ok && missingIdentity.code == QStringLiteral("identity_mismatch"),
        QStringLiteral("model write without identity accepted"));

    const ServiceResult unknownScope = fixture.service.execute(fixture.environmentProfile,
        requestFor(QStringLiteral("library"), {}, QJsonObject{{QStringLiteral("scope"), QStringLiteral("bad")}}));
    require(!unknownScope.ok && unknownScope.code == QStringLiteral("invalid_scope"),
        QStringLiteral("unknown scope accepted"));

    const ServiceResult mismatchedScope = fixture.service.executeModel(fixture.environmentProfile,
        LibraryScope::Vae,
        requestFor(QStringLiteral("library"), {}, QJsonObject{{QStringLiteral("scope"), QStringLiteral("clip")}}),
        nullptr);
    require(!mismatchedScope.ok && mismatchedScope.code == QStringLiteral("invalid_scope"),
        QStringLiteral("typed model call accepted a different query scope"));

    const ServiceResult missingLoraIdentity = fixture.service.saveLoraMetadata(fixture.environmentProfile,
        QJsonObject{{QStringLiteral("file"), QStringLiteral("a.safetensors")}},
        QJsonValue(QJsonValue::Undefined));
    require(!missingLoraIdentity.ok && missingLoraIdentity.code == QStringLiteral("identity_mismatch"),
        QStringLiteral("LoRA write without identity accepted"));
}

class IsolatedBridgeFixture {
public:
    explicit IsolatedBridgeFixture(const QString& mode)
    {
        require(temp_.isValid(), QStringLiteral("temporary directory failed"));
        root_ = temp_.path();
        comfy_ = QDir(root_).filePath(QStringLiteral("ComfyUI"));
        require(QDir().mkpath(comfy_), QStringLiteral("ComfyUI fixture mkdir"));
        const QString bridge = QDir(root_).filePath(QStringLiteral("fake_bridge.py"));
        const QString script = QStringLiteral(
            "import json, sys, time\n"
            "from pathlib import Path\n"
            "mode = %1\n"
            "root = Path(__file__).parent\n"
            "(root/'pid.txt').write_text(str(__import__('os').getpid()), encoding='utf-8')\n"
            "if mode == 'no-stdin':\n"
            "    time.sleep(8)\n"
            "data = sys.stdin.buffer.read()\n"
            "request = json.loads(data.decode('utf-8'))\n"
            "with (root/'requests.jsonl').open('a', encoding='utf-8') as stream:\n"
            "    stream.write(json.dumps(request, ensure_ascii=False)+'\\n')\n"
            "operation = request['operation']\n"
            "identity = {'protocol': 2, 'comfyPath': str(root/'ComfyUI'), 'userDirectory': str(root/'用户'),\n"
            "    'userId': 'default', 'libraryPath': str(root/'库'), 'roots': [str(root/'模型')]}\n"
            "if mode == 'lock-write' and operation == 'category' and sys.platform == 'win32':\n"
            "    import msvcrt\n"
            "    with (root/'ComfyUI'/'.chuangjie-lora-environment.lock').open('a+b') as lock:\n"
            "        lock.seek(0)\n"
            "        msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)\n"
            "        msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)\n"
            "if mode == 'hang-read' and operation == 'describe':\n"
            "    time.sleep(8)\n"
            "if mode == 'hang-write' and operation in ('lora', 'category', 'covers', 'delete-lora-file'):\n"
            "    (root/'journal.fixture').write_text('pending-transaction', encoding='utf-8')\n"
            "    time.sleep(8)\n"
            "if mode == 'finish-write' and operation in ('lora', 'delete-lora-file'):\n"
            "    (root/'write-started').write_text('started', encoding='utf-8')\n"
            "    time.sleep(1)\n"
            "    (root/'write-finished').write_text('completed', encoding='utf-8')\n"
            "result = identity if operation == 'describe' else {'saved': True}\n"
            "print(json.dumps({'ok': True, 'result': result}, ensure_ascii=False), flush=True)\n"
        ).arg(QStringLiteral("\"") + mode + QStringLiteral("\""));
        QFile file(bridge);
        require(file.open(QIODevice::WriteOnly | QIODevice::Truncate), QStringLiteral("write fake bridge"));
        require(file.write(script.toUtf8()) == script.toUtf8().size(), QStringLiteral("write fake bridge bytes"));
        file.close();
        environment_.id = QStringLiteral("isolated");
        environment_.comfyPath = comfy_;
        environment_.pythonPath = QStringLiteral(CJ_MODELS_TEST_PYTHON);
        environment_.bridgePath = bridge;
        environment_.port = 18189;
    }

    BridgeEnvironment environment() const { return environment_; }
    QString root() const { return root_; }
    QString pidPath() const { return QDir(root_).filePath(QStringLiteral("pid.txt")); }
    QString lockPath() const
    {
        return QDir(comfy_).filePath(QStringLiteral(".chuangjie-lora-environment.lock"));
    }
    QString journalPath() const { return QDir(root_).filePath(QStringLiteral("journal.fixture")); }
    QString writeStartedPath() const { return QDir(root_).filePath(QStringLiteral("write-started")); }
    QString writeFinishedPath() const { return QDir(root_).filePath(QStringLiteral("write-finished")); }
    QList<QJsonObject> requests() const
    {
        QFile file(QDir(root_).filePath(QStringLiteral("requests.jsonl")));
        if (!file.open(QIODevice::ReadOnly))
            return {};
        QList<QJsonObject> result;
        for (const QByteArray& line : file.readAll().split('\n')) {
            if (line.trimmed().isEmpty())
                continue;
            result.append(QJsonDocument::fromJson(line).object());
        }
        return result;
    }

private:
    QTemporaryDir temp_;
    QString root_;
    QString comfy_;
    BridgeEnvironment environment_;
};

void testRealProcessStdinAndTimeouts()
{
    DefaultProcessPort process;
    DefaultHttpPort http;
    {
        IsolatedBridgeFixture fixture(QStringLiteral("lock-write"));
        LocalEnvironment environment([] { return true; });
        ModelsService service(process, http, environment);
        const ServiceResult described = service.describe(fixture.environment(), LibraryScope::Lora);
        require(described.ok, QStringLiteral("lock fixture describe failed: ") + described.error);
        const ServiceResult saved = service.saveCategory(fixture.environment(), LibraryScope::Lora,
            QJsonObject{{QStringLiteral("id"), QStringLiteral("fixture")}, {QStringLiteral("revision"), 0}},
            described.identity);
        require(saved.ok, QStringLiteral("Python child could not take the write lock: ") + saved.error);
    }
    {
        IsolatedBridgeFixture fixture(QStringLiteral("normal"));
        LocalEnvironment environment([] { return true; });
        BridgeTimeouts timeouts;
        timeouts.read = std::chrono::seconds(8);
        timeouts.write = std::chrono::seconds(8);
        BridgeClient client(process, http, environment, timeouts);
        BridgeRequest request;
        request.operation = QStringLiteral("category");
        request.body = QJsonObject{{QStringLiteral("name"), QStringLiteral("中文资料")}};
        request.expectedIdentity = identityFor(fixture.root());
        const BridgeResponse response = client.invokeLocal(fixture.environment(), request);
        require(response.ok && response.result.toObject().value(QStringLiteral("saved")).toBool(),
            QStringLiteral("real bridge stdin roundtrip failed: ") + response.error);
        const auto requests = fixture.requests();
        require(requests.size() == 1, QStringLiteral("bridge did not receive exactly one request"));
        require(requests.first().value(QStringLiteral("body")).toObject()
            .value(QStringLiteral("name")).toString() == QStringLiteral("中文资料"),
            QStringLiteral("UTF-8 JSON stdin changed"));
        require(requests.first().value(QStringLiteral("offlineProof")).toObject()
            .value(QStringLiteral("launchesBlocked")).toBool(),
            QStringLiteral("real bridge did not receive offline proof"));
    }
    {
        IsolatedBridgeFixture fixture(QStringLiteral("hang-read"));
        LocalEnvironment environment([] { return true; });
        BridgeTimeouts timeouts;
        timeouts.read = std::chrono::milliseconds(1'000);
        BridgeClient client(process, http, environment, timeouts);
        BridgeRequest request;
        request.operation = QStringLiteral("describe");
        const BridgeResponse response = client.invokeLocal(fixture.environment(), request);
        require(!response.ok && response.timedOut && response.code == QStringLiteral("timeout"),
            QStringLiteral("read hang did not time out"));
    }
    {
        IsolatedBridgeFixture fixture(QStringLiteral("hang-read"));
        LocalEnvironment environment([] { return true; });
        BridgeTimeouts timeouts;
        timeouts.read = std::chrono::seconds(8);
        BridgeClient client(process, http, environment, timeouts);
        BridgeRequest request;
        request.operation = QStringLiteral("describe");
        std::atomic_bool cancel = false;
        std::thread canceller([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            cancel.store(true, std::memory_order_relaxed);
        });
        const BridgeResponse response = client.invokeLocal(fixture.environment(), request, &cancel);
        canceller.join();
        require(!response.ok && response.cancelled && response.code == QStringLiteral("cancelled"),
            QStringLiteral("read cancellation did not stop child"));
    }
    {
        IsolatedBridgeFixture fixture(QStringLiteral("hang-write"));
        LocalEnvironment environment([] { return true; });
        BridgeTimeouts timeouts;
        timeouts.write = std::chrono::seconds(8);
        BridgeClient client(process, http, environment, timeouts);
        BridgeRequest request;
        request.operation = QStringLiteral("lora");
        request.body = QJsonObject{{QStringLiteral("file"), QStringLiteral("a.safetensors")}};
        request.expectedIdentity = identityFor(fixture.root());
        const BridgeResponse response = client.invokeLocal(fixture.environment(), request);
        require(!response.ok && response.timedOut && response.uncertainWrite,
            QStringLiteral("write hang must be an uncertain timeout"));
        require(QFile::exists(fixture.journalPath()), QStringLiteral("pending journal not observed"));
        const QFileInfo pidFile(fixture.pidPath());
        if (pidFile.isFile() && pidFile.size() > 0) {
            QFile pidInput(fixture.pidPath());
            require(pidInput.open(QIODevice::ReadOnly), QStringLiteral("read child pid"));
            const qint64 pid = pidInput.readAll().trimmed().toLongLong();
            require(pid > 0, QStringLiteral("invalid child pid"));
#if defined(Q_OS_WIN)
            HANDLE child = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                static_cast<DWORD>(pid));
            if (child != nullptr) {
                const DWORD wait = WaitForSingleObject(child, 2'000);
                CloseHandle(child);
                require(wait == WAIT_OBJECT_0, QStringLiteral("timed-out write child survived"));
            }
#endif
        }
    }
}

void testLocalEnvironmentPortAndLease()
{
    LocalEnvironment environment([] { return true; });
    QTcpServer ipv4;
    require(ipv4.listen(QHostAddress::LocalHost, 0), QStringLiteral("IPv4 listener failed"));
    QString error;
    require(environment.isListening(QStringLiteral("127.0.0.1"), ipv4.serverPort(), &error),
        QStringLiteral("IPv4 loopback listener not detected: ") + error);
    require(environment.isListening(QStringLiteral("0.0.0.0"), ipv4.serverPort(), &error),
        QStringLiteral("IPv4 wildcard listener not detected: ") + error);
    ipv4.close();

    QTcpServer ipv6;
    if (ipv6.listen(QHostAddress::LocalHostIPv6, 0)) {
        require(environment.isListening(QStringLiteral("::1"), ipv6.serverPort(), &error),
            QStringLiteral("IPv6 loopback listener not detected: ") + error);
        require(environment.isListening(QStringLiteral("::"), ipv6.serverPort(), &error),
            QStringLiteral("IPv6 wildcard listener not detected: ") + error);
        ipv6.close();
    } else {
        std::cout << "IPv6 listener fixture unavailable; IPv6 checks skipped\n";
    }

    QTemporaryDir temporary;
    require(temporary.isValid(), QStringLiteral("lease fixture failed"));
    const QString comfy = temporary.path();
    auto first = environment.acquireEnvironmentLease(comfy, std::chrono::milliseconds(100), nullptr, &error);
    require(first != nullptr, QStringLiteral("first environment lease failed: ") + error);
    const QString lockPath = QDir(comfy).filePath(QStringLiteral(".chuangjie-lora-environment.lock"));
    require(QFileInfo(lockPath).size() == 1, QStringLiteral("environment lock file is not one byte"));

    auto second = environment.acquireEnvironmentLease(comfy, std::chrono::milliseconds(100), nullptr, &error);
    require(second == nullptr && error.contains(QStringLiteral("尚未结束")),
        QStringLiteral("competing environment lease was not rejected: ") + error);
    first.reset();
    second = environment.acquireEnvironmentLease(comfy, std::chrono::milliseconds(1'000), nullptr, &error);
    require(second != nullptr, QStringLiteral("environment lease was not released: ") + error);
    second.reset();
}

void testDefaultHttpTransport()
{
    IsolatedBridgeFixture fixture(QStringLiteral("normal"));
    DefaultHttpPort http;
    LocalEnvironment environment([] { return true; });
    QTcpServer server;
    require(server.listen(QHostAddress::LocalHost, 0), QStringLiteral("loopback listener failed"));
    const int port = server.serverPort();
    QByteArray seenIdentity;
    QByteArray seenBody;
    bool sawIdentityProbe = false;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (QTcpSocket* socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                const QByteArray request = socket->readAll();
                if (request.isEmpty())
                    return;
                const int split = request.indexOf("\r\n\r\n");
                const QByteArray headers = request.left(split);
                const QByteArray body = split >= 0 ? request.mid(split + 4) : QByteArray();
                const QList<QByteArray> lines = headers.split('\n');
                const QByteArray target = lines.value(0).split(' ').value(1);
                if (target.endsWith("/identity"))
                    sawIdentityProbe = true;
                else
                    seenBody = body;
                for (const QByteArray& line : lines) {
                    if (line.toLower().startsWith("x-cj-lora-identity:"))
                        seenIdentity = line.mid(line.indexOf(':') + 1).trimmed();
                }
                const QByteArray responseBody = target.endsWith("/identity")
                    ? QJsonDocument(identityFor(fixture.root()).toObject()).toJson(QJsonDocument::Compact)
                    : QByteArrayLiteral("{\"items\":[],\"categories\":[],\"total\":0}");
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                    + QByteArray::number(responseBody.size()) + "\r\nConnection: close\r\n\r\n" + responseBody);
                socket->disconnectFromHost();
            });
        }
    });

    BridgeEnvironment environmentProfile = fixture.environment();
    environmentProfile.port = port;
    BridgeTimeouts timeouts;
    timeouts.http = std::chrono::seconds(5);
    DefaultProcessPort processPort;
    BridgeClient client(processPort, http, environment, timeouts);
    const BridgeResponse response = client.invokeHttp(environmentProfile,
        QStringLiteral("library"),
        {},
        QJsonObject{{QStringLiteral("limit"), 24}, {QStringLiteral("category"), QStringLiteral("分类")}},
        identityFor(fixture.root()));
    require(response.ok && response.result.toObject().value(QStringLiteral("total")).toInt() == 0,
        QStringLiteral("real HTTP response failed: ") + response.error);
    require(!seenIdentity.isEmpty() && seenBody.isEmpty(), QStringLiteral("HTTP request headers/body mismatch"));
    const BridgeResponse invalidOperation = client.invokeHttp(environmentProfile,
        QStringLiteral("../identity"), {}, {}, identityFor(fixture.root()));
    require(!invalidOperation.ok && invalidOperation.code == QStringLiteral("invalid_operation"),
        QStringLiteral("HTTP operation path injection was not rejected"));
    const BridgeResponse invalidIdentity = client.invokeHttp(environmentProfile,
        QStringLiteral("library"), {}, {}, QJsonValue(QStringLiteral("not-an-object")));
    require(!invalidIdentity.ok && invalidIdentity.code == QStringLiteral("invalid"),
        QStringLiteral("HTTP non-object identity was not rejected"));
    Q_UNUSED(sawIdentityProbe);
    server.close();
}

void testFileImportAndSharedFolders()
{
    QTemporaryDir temporary;
    require(temporary.isValid(), QStringLiteral("temporary install fixture failed"));
    QString error;
    require(shared::ensure(temporary.path(), &error), QStringLiteral("shared::ensure failed: ") + error);
    require(QFile::exists(shared::configPath(temporary.path())), QStringLiteral("shared config missing"));
    for (const QString& folder : shared::allFolderNames())
        require(QFileInfo(QDir(shared::modsRoot(temporary.path())).filePath(folder)).isDir(),
            QStringLiteral("shared folder missing: ") + folder);
    require(shared::extraModelPathArguments(temporary.path()).size() == 2,
        QStringLiteral("extra model path args"));

    const QString categoryRoot = QDir(QDir(shared::modsRoot(temporary.path()))
        .filePath(QStringLiteral("text_encoders"))).filePath(QStringLiteral("分类"));
    require(QDir().mkpath(categoryRoot), QStringLiteral("category dir"));
    const QString incoming = QDir(temporary.path()).filePath(QStringLiteral("incoming.gguf"));
    QFile source(incoming);
    require(source.open(QIODevice::WriteOnly) && source.write("weights") == 7, QStringLiteral("incoming file"));
    source.close();

    ModelFileMover mover;
    const FileMoveBatch moved = mover.moveFiles(temporary.path(), LibraryScope::Clip,
        {QStringLiteral("分类")}, {incoming});
    require(moved.moved == 1 && moved.outcomes.size() == 1 && moved.outcomes.first().moved,
        QStringLiteral("valid model move failed: ") + moved.outcomes.value(0).error
            + QStringLiteral(" target=") + moved.outcomes.value(0).destination
            + QStringLiteral(" root=") + temporary.path()
            + QStringLiteral(" dirExists=") + (QFileInfo(categoryRoot).isDir() ? QStringLiteral("yes") : QStringLiteral("no")));
    require(QFile::exists(QDir(categoryRoot).filePath(QStringLiteral("incoming.gguf"))),
        QStringLiteral("moved file missing"));
    require(!QFile::exists(incoming), QStringLiteral("source file was not moved"));

    const FileMoveBatch duplicate = mover.moveFiles(temporary.path(), LibraryScope::Clip,
        {QStringLiteral("分类")}, {QDir(categoryRoot).filePath(QStringLiteral("incoming.gguf"))});
    require(duplicate.moved == 0 && duplicate.outcomes.first().error.contains(QStringLiteral("同名")),
        QStringLiteral("duplicate target conflict"));

    const FileMoveBatch traversal = mover.moveFiles(temporary.path(), LibraryScope::Clip,
        {QStringLiteral("..")}, {incoming});
    require(traversal.moved == 0 && traversal.outcomes.first().error.contains(QStringLiteral("无效")),
        QStringLiteral("category traversal accepted"));
}

void testDroppedModelLease()
{
    QTemporaryDir root;
    require(root.isValid() && shared::ensure(root.path()), QStringLiteral("shared model fixture failed"));
    ServiceFixture fixture;
    fixture.state.localDescribe = identityFor(QStringLiteral("C:/fixture"), QStringLiteral("clip"));
    fixture.state.localOperationResult = QJsonObject{{QStringLiteral("parts"), QJsonArray{}}};
    const QString source = QDir(root.path()).filePath(QStringLiteral("incoming.gguf"));
    QFile file(source);
    require(file.open(QIODevice::WriteOnly) && file.write("fixture") == 7, QStringLiteral("source fixture failed"));
    file.close();
    FileMoveBatch batch;
    fixture.state.leaseFails = true;
    const auto busy = fixture.service.moveDroppedFiles(fixture.environmentProfile, LibraryScope::Clip,
        root.path(), QString(), fixture.state.localDescribe, {source}, batch);
    require(!busy.ok && busy.code == QStringLiteral("busy") && QFile::exists(source) && batch.moved == 0,
        QStringLiteral("model moved without acquiring the environment lease"));
    fixture.state.leaseFails = false;
    const auto moved = fixture.service.moveDroppedFiles(fixture.environmentProfile, LibraryScope::Clip,
        root.path(), QString(), fixture.state.localDescribe, {source}, batch);
    require(moved.ok && !QFile::exists(source) && batch.moved == 1 && fixture.state.leases == 2,
        QStringLiteral("confirmed model drop failed: ") + moved.error);
}

void testProductionBridge(const QStringList& arguments)
{
    require(arguments.size() == 7, QStringLiteral("expected scope, ComfyUI path, port, Python and bridge"));
    BridgeEnvironment profile;
    profile.id = QStringLiteral("isolated-production-bridge");
    profile.comfyPath = arguments.at(3);
    profile.port = arguments.at(4).toUShort();
    profile.pythonPath = arguments.at(5);
    profile.bridgePath = arguments.at(6);
    const auto scope = arguments.at(2) == QStringLiteral("lora") ? LibraryScope::Lora : LibraryScope::Model;
    DefaultProcessPort process;
    DefaultHttpPort http;
    LocalEnvironment stopped([] { return true; });
    ModelsService service(process, http, stopped);
    const auto description = service.describe(profile, scope);
    require(description.ok, QStringLiteral("production describe failed: ") + description.code + u' ' + description.error);
    const QJsonObject category{{QStringLiteral("id"), QStringLiteral("native-fixture")},
        {QStringLiteral("name"), QStringLiteral("隔离分类")},
        {QStringLiteral("scope"), arguments.at(2)}, {QStringLiteral("revision"), 0}};
    const auto denied = service.saveCategory(profile, scope, category, description.identity, false);
    require(!denied.ok && denied.code == QStringLiteral("offline_unproven"),
        QStringLiteral("production bridge accepted unproven write: ") + denied.code + u' ' + denied.error);
    const auto saved = service.saveCategory(profile, scope, category, description.identity);
    require(saved.ok, QStringLiteral("production write failed: ") + saved.code + u' ' + saved.error);
    const auto conflict = service.saveCategory(profile, scope, category, description.identity);
    require(!conflict.ok && conflict.mode == ServiceMode::Conflict,
        QStringLiteral("production stale revision did not conflict: ") + conflict.code + u' ' + conflict.error);
    const auto library = service.listLibrary(profile, scope, {}, description.identity);
    require(library.ok && !library.result.toObject().value(QStringLiteral("categories")).toArray().isEmpty(),
        QStringLiteral("production library did not return saved category: ") + library.error);
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    try {
        if (application.arguments().value(1) == QStringLiteral("--production-bridge")) {
            testProductionBridge(application.arguments());
            return EXIT_SUCCESS;
        }
        testScopeAndIdentity();
        testModelDescribeAndWriteIdentity();
        testLoraOnlineAndNoFallback();
        testLoraOfflineSerializationAndTimeout();
        testEnvironmentOperationGate();
        testValidationAndEvents();
        testRealProcessStdinAndTimeouts();
        testLocalEnvironmentPortAndLease();
        testDefaultHttpTransport();
        testFileImportAndSharedFolders();
        testDroppedModelLease();
        std::cout << "all business models tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "business models test failure: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
