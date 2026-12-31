#include "cj/core/launch.hpp"

#include "lora_environment_lease.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QThread>

#include <iostream>
#include <functional>

namespace {

QString g_root;
int g_failures = 0;

void check(bool condition, const char* expression, int line)
{
    if (condition) return;
    ++g_failures;
    std::cerr << "FAIL line " << line << ": " << expression << '\n';
}

#define CHECK(value) check((value), #value, __LINE__)

void reportFailure(const char* label, const QJsonObject& response)
{
    std::cerr << label << ": "
              << QJsonDocument(response).toJson(QJsonDocument::Compact).constData() << '\n';
}

QString pathOf(const QString& relative)
{
    return QDir(g_root).filePath(relative);
}

bool writeFile(const QString& path, const QByteArray& bytes)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QString fixturePath(const QString& name)
{
#if defined(Q_OS_WIN)
    return QDir(QCoreApplication::applicationDirPath()).filePath(name + QStringLiteral(".exe"));
#else
    return QDir(QCoreApplication::applicationDirPath()).filePath(name);
#endif
}

int freePort()
{
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return 0;
    const int port = server.serverPort();
    server.close();
    return port;
}

QJsonObject profileFor(const QString& comfyRoot, int port)
{
    return QJsonObject{
        {QStringLiteral("Id"), QStringLiteral("launch-profile")},
        {QStringLiteral("Name"), QStringLiteral("启动测试 中文")},
        {QStringLiteral("RootPath"), comfyRoot},
        {QStringLiteral("ComfyPath"), comfyRoot},
        {QStringLiteral("PythonPath"), fixturePath(QStringLiteral("cj_core_launch_fixture"))},
        {QStringLiteral("GitPath"), QStringLiteral("git")},
        {QStringLiteral("Launch"),
         QJsonObject{
             {QStringLiteral("Host"), QStringLiteral("127.0.0.1")},
             {QStringLiteral("Port"), port},
         }},
    };
}

void testPlanArgumentsAndPreparation()
{
    const QString root = pathOf(QStringLiteral(" планирование 中文"));
    const QString comfy = QDir(root).filePath(QStringLiteral("ComfyUI"));
    const QString python = QDir(root).filePath(QStringLiteral("python/python.exe"));
    const QString launcher = pathOf(QStringLiteral("launcher 中文"));
    const QString instance = pathOf(QStringLiteral("instances/实例 A"));
    const QString sage = QDir(launcher).filePath(QStringLiteral("tools/attention/sage-overlay"));
    CHECK(writeFile(QDir(comfy).filePath(QStringLiteral("main.py")), "print('fixture')\n"));
    CHECK(writeFile(python, "fixture-python"));
    CHECK(QDir().mkpath(sage));
    CHECK(writeFile(
        QDir(launcher).filePath(QStringLiteral("app/comfy_nodes/ComfyUI-ChuangJie-Material-Image/__init__.py")),
        "# fixture\n"));
    const QJsonObject profile{
        {QStringLiteral("Id"), QStringLiteral("plan-profile")},
        {QStringLiteral("Name"), QStringLiteral("规划 中文")},
        {QStringLiteral("RootPath"), root},
        {QStringLiteral("ComfyPath"), comfy},
        {QStringLiteral("PythonPath"), python},
        {QStringLiteral("GitPath"), QStringLiteral("git")},
        {QStringLiteral("Launch"),
         QJsonObject{
             {QStringLiteral("Host"), QStringLiteral("127.0.0.1")},
             {QStringLiteral("Port"), 8765},
             {QStringLiteral("Device"), QStringLiteral("cuda:1")},
             {QStringLiteral("VramMode"), QStringLiteral("lowvram")},
             {QStringLiteral("Attention"), QStringLiteral("sage")},
             {QStringLiteral("Precision"), QStringLiteral("fp16")},
             {QStringLiteral("PreviewMethod"), QStringLiteral("taesd")},
             {QStringLiteral("DisableCustomNodes"), true},
             {QStringLiteral("EnableCors"), true},
             {QStringLiteral("DisableCudaMalloc"), true},
             {QStringLiteral("DisableSmartMemory"), true},
             {QStringLiteral("Deterministic"), true},
             {QStringLiteral("VaePrecision"), QStringLiteral("fp32")},
             {QStringLiteral("UnetPrecision"), QStringLiteral("fp8_e4m3fn")},
             {QStringLiteral("ExtraModelPaths"), QStringLiteral("D:/用户 路径/models.yaml")},
             {QStringLiteral("InputDirectory"), QStringLiteral("D:/输入 目录")},
             {QStringLiteral("OutputDirectory"), QStringLiteral("D:/旧输出")},
             {QStringLiteral("TempDirectory"), QStringLiteral("D:/旧缓存")},
             {QStringLiteral("ExtraArguments"),
              QJsonArray{QStringLiteral("--output-directory"),
                         QStringLiteral("D:/应被移除"),
                         QStringLiteral("--custom-flag"),
                         QStringLiteral("value")}},
         }},
    };
    const QJsonObject request{
        {QStringLiteral("Profile"), profile},
        {QStringLiteral("LauncherRoot"), launcher},
        {QStringLiteral("InstanceRoot"), instance},
        {QStringLiteral("Network"),
         QJsonObject{{QStringLiteral("ProxyAddress"),
                      QStringLiteral("http://127.0.0.1:7890")},
                     {QStringLiteral("HuggingFaceEndpoint"),
                      QStringLiteral("https://hf-mirror.com")},
                     {QStringLiteral("Mirrors"),
                      QJsonObject{{QStringLiteral("models"), QStringLiteral("official")}}}}},
        {QStringLiteral("SageAttention"),
         QJsonObject{{QStringLiteral("Available"), true},
                     {QStringLiteral("OverlayPath"), sage}}},
        {QStringLiteral("Environment"),
         QJsonObject{{QStringLiteral("CUSTOM_USER_VALUE"), QStringLiteral("中文值")},
                     {QStringLiteral("PYTHONHOME"), QJsonValue(QJsonValue::Null)}}},
        {QStringLiteral("ReadyTimeoutMs"), 1234},
    };

    const QJsonObject plan = cj::launch_control::invoke(
        QStringLiteral("launch.plan"), request);
    CHECK(plan.value(QStringLiteral("ok")).toBool());
    CHECK(plan.value(QStringLiteral("prepared")).toBool() == false);
    CHECK(plan.value(QStringLiteral("preparedFiles")).toArray().isEmpty());
    CHECK(!QFileInfo::exists(QDir(launcher).filePath(QStringLiteral("mods"))));
    CHECK(!QFileInfo::exists(instance));
    const QStringList arguments = plan.value(QStringLiteral("command")).toObject()
                                      .value(QStringLiteral("arguments")).toVariant().toStringList();
    const QStringList required{
        QStringLiteral("-u"),
        QStringLiteral("main.py"),
        QStringLiteral("--disable-auto-launch"),
        QStringLiteral("--listen"),
        QStringLiteral("127.0.0.1"),
        QStringLiteral("--port"),
        QStringLiteral("8765"),
        QStringLiteral("--cuda-device"),
        QStringLiteral("1"),
        QStringLiteral("--lowvram"),
        QStringLiteral("--use-sage-attention"),
        QStringLiteral("--force-fp16"),
        QStringLiteral("--preview-method"),
        QStringLiteral("taesd"),
        QStringLiteral("--disable-all-custom-nodes"),
        QStringLiteral("--enable-cors-header"),
        QStringLiteral("--disable-cuda-malloc"),
        QStringLiteral("--disable-smart-memory"),
        QStringLiteral("--deterministic"),
        QStringLiteral("--fp32-vae"),
        QStringLiteral("--fp8_e4m3fn-unet"),
        QStringLiteral("--extra-model-paths-config"),
        QStringLiteral("D:/用户 路径/models.yaml"),
        QStringLiteral("--input-directory"),
        QStringLiteral("D:/输入 目录"),
        QStringLiteral("--output-directory"),
        QDir(instance).filePath(QStringLiteral("output")),
        QStringLiteral("--temp-directory"),
        QStringLiteral("D:/旧缓存"),
        QStringLiteral("--custom-flag"),
        QStringLiteral("value"),
    };
    for (const QString& expected : required) {
        CHECK(arguments.contains(expected));
    }
    CHECK(!arguments.contains(QStringLiteral("D:/应被移除")));
    CHECK(arguments.count(QStringLiteral("--output-directory")) == 1);
    const QJsonObject mods = plan.value(QStringLiteral("mods")).toObject();
    const QString modsConfig = mods.value(QStringLiteral("configPath")).toString();
    CHECK(arguments.contains(modsConfig));
    CHECK(arguments.count(QStringLiteral("--extra-model-paths-config")) == 2);
    CHECK(mods.value(QStringLiteral("configContent")).toString().contains(
        QStringLiteral("base_path: \"") + QDir(launcher).filePath(QStringLiteral("mods"))));
    CHECK(mods.value(QStringLiteral("materialNode")).toBool());
    const QJsonObject environment = plan.value(QStringLiteral("environment")).toObject();
    CHECK(environment.value(QStringLiteral("HTTP_PROXY")).toString()
          == QStringLiteral("http://127.0.0.1:7890"));
    CHECK(environment.value(QStringLiteral("HF_ENDPOINT")).toString()
          == QStringLiteral("https://huggingface.co"));
    CHECK(environment.value(QStringLiteral("PYTHONPATH")).toString()
          == QDir::cleanPath(sage));
    CHECK(environment.value(QStringLiteral("CUSTOM_USER_VALUE")).toString()
          == QStringLiteral("中文值"));
    CHECK(environment.value(QStringLiteral("PYTHONHOME")).isNull());
    CHECK(plan.value(QStringLiteral("environmentRemovals")).toArray().contains(
        QStringLiteral("PYTHONHOME")));
    CHECK(plan.value(QStringLiteral("attention")).toObject()
              .value(QStringLiteral("required")).toBool());
    CHECK(plan.value(QStringLiteral("attention")).toObject()
              .value(QStringLiteral("overlayApplied")).toBool());
    auto savedRequest = request;
    savedRequest.remove(QStringLiteral("SageAttention"));
    auto savedProfile = profile;
    const QJsonObject savedSage{{QStringLiteral("Available"), true},
        {QStringLiteral("PythonPath"), python}, {QStringLiteral("OverlayPath"), sage}};
    savedProfile.insert(QStringLiteral("SageAttention"), savedSage);
    savedRequest.insert(QStringLiteral("Profile"), savedProfile);
    auto savedPlan = cj::launch_control::invoke(QStringLiteral("launch.plan"), savedRequest);
    CHECK(savedPlan.value(QStringLiteral("attention")).toObject()
              .value(QStringLiteral("overlayApplied")).toBool());
    CHECK(!arguments.contains(QStringLiteral("-c")));
    const QString pathFile = QFileInfo(python).dir().filePath(QStringLiteral("python313._pth"));
    CHECK(writeFile(pathFile, "python313.zip\n.\nimport site\n"));
    const auto embeddedPlan = cj::launch_control::invoke(QStringLiteral("launch.plan"), savedRequest);
    const auto embeddedArgs = embeddedPlan.value(QStringLiteral("command")).toObject()
        .value(QStringLiteral("arguments")).toVariant().toStringList();
    CHECK(embeddedArgs.value(1) == QStringLiteral("-c"));
    CHECK(embeddedArgs.mid(3) == arguments.mid(1));
    auto staleSage = savedSage;
    staleSage.insert(QStringLiteral("PythonPath"), QDir(root).filePath(QStringLiteral("old/python.exe")));
    savedProfile.insert(QStringLiteral("SageAttention"), staleSage);
    savedRequest.insert(QStringLiteral("Profile"), savedProfile);
    savedPlan = cj::launch_control::invoke(QStringLiteral("launch.plan"), savedRequest);
    CHECK(savedPlan.value(QStringLiteral("ok")).toBool());
    CHECK(!savedPlan.value(QStringLiteral("attention")).toObject()
               .value(QStringLiteral("overlayApplied")).toBool());
    CHECK(!savedPlan.value(QStringLiteral("command")).toObject()
        .value(QStringLiteral("arguments")).toArray().contains(QStringLiteral("-c")));
    CHECK(plan.value(QStringLiteral("readyTimeoutMs")).toInt() == 1234);
    CHECK(plan.value(QStringLiteral("lora")).toObject()
              .value(QStringLiteral("lockPath")).toString()
          == QDir(comfy).filePath(QStringLiteral(".chuangjie-lora-environment.lock")));

    const QJsonObject invalid = cj::launch_control::invoke(
        QStringLiteral("launch.plan"),
        QJsonObject{{QStringLiteral("Profile"),
                     [&]() {
                         QJsonObject value = profile;
                         QJsonObject launch = value.value(QStringLiteral("Launch")).toObject();
                         launch.insert(QStringLiteral("Port"), 70000);
                         value.insert(QStringLiteral("Launch"), launch);
                         return value;
                     }()}});
    CHECK(!invalid.value(QStringLiteral("ok")).toBool());
    CHECK(invalid.value(QStringLiteral("code")).toString() == QStringLiteral("invalid_profile"));

    const QJsonObject prepared = cj::launch_control::invoke(
        QStringLiteral("launch.prepare"), request);
    CHECK(prepared.value(QStringLiteral("ok")).toBool());
    CHECK(prepared.value(QStringLiteral("prepared")).toBool());
    CHECK(QFileInfo(modsConfig).isFile());
    CHECK(QDir().exists(QDir(instance).filePath(QStringLiteral("cache/triton"))));
    CHECK(QDir().exists(QDir(instance).filePath(QStringLiteral("temp"))));
    CHECK(QDir().exists(QDir(instance).filePath(QStringLiteral("output"))));
    CHECK(QDir().exists(QDir(instance).filePath(QStringLiteral("extensions"))));
    CHECK(QFile::exists(QDir(comfy).filePath(QStringLiteral(".chuangjie-lora-environment.lock"))) == false);
}

void testLoraLockProtocolAndValidation()
{
    QString code;
    QString message;
    CHECK(cj::launch_control::LoraEnvironmentLease::acquire(
              QStringLiteral("relative/comfy"), 0, {}, &code, &message)
          == nullptr);
    CHECK(code == QStringLiteral("invalid_path"));
    const QString missing = pathOf(QStringLiteral("不存在 目录/comfy"));
    CHECK(cj::launch_control::LoraEnvironmentLease::acquire(
              missing, 0, {}, &code, &message)
          == nullptr);
    CHECK(code == QStringLiteral("invalid_path"));
    CHECK(!QFileInfo::exists(missing));

    const QString root = pathOf(QStringLiteral("lock/中文 环境"));
    CHECK(QDir().mkpath(root));
    auto first = cj::launch_control::LoraEnvironmentLease::acquire(
        root, 100, {}, &code, &message);
    CHECK(first != nullptr);
    if (first) {
        const QFileInfo lockInfo(first->lockPath());
        CHECK(lockInfo.isFile());
        CHECK(lockInfo.size() >= 1);
        first.reset();
        auto second = cj::launch_control::LoraEnvironmentLease::acquire(
            root, 100, {}, &code, &message);
        CHECK(second != nullptr);
    }
}

void testCrossProcessLockTimeoutCancelAndRelease()
{
    const QString root = pathOf(QStringLiteral("launch-lock/环境 中文"));
    CHECK(QDir().mkpath(root));
    CHECK(writeFile(QDir(root).filePath(QStringLiteral("main.py")), "fixture\n"));
    const QString ready = pathOf(QStringLiteral("launch-lock/ready"));
    QProcess holder;
    QProcessEnvironment holderEnvironment = QProcessEnvironment::systemEnvironment();
    holder.setProcessEnvironment(holderEnvironment);
    holder.start(fixturePath(QStringLiteral("cj_core_launch_lock_fixture")),
                 QStringList{root, ready, QStringLiteral("4000")});
    CHECK(holder.waitForStarted(5000));
    QElapsedTimer readyTimer;
    readyTimer.start();
    while (!QFileInfo::exists(ready) && readyTimer.elapsed() < 5000) {
        QThread::msleep(20);
    }
    CHECK(QFileInfo::exists(ready));

    const int port = freePort();
    CHECK(port > 0);
    const QJsonObject startRequest{
        {QStringLiteral("Profile"), profileFor(root, port)},
        {QStringLiteral("LoraLockTimeoutMs"), 120},
        {QStringLiteral("ReadyTimeoutMs"), 1500},
    };
    QElapsedTimer elapsed;
    elapsed.start();
    const QJsonObject busy = cj::launch_control::invoke(
        QStringLiteral("launch.start"), startRequest);
    if (!busy.value(QStringLiteral("ok")).toBool()) reportFailure("busy", busy);
    CHECK(!busy.value(QStringLiteral("ok")).toBool());
    CHECK(busy.value(QStringLiteral("code")).toString()
          == QStringLiteral("environment_busy"));
    CHECK(elapsed.elapsed() < 2000);

    elapsed.restart();
    const QJsonObject cancelled = cj::launch_control::invoke(
        QStringLiteral("launch.start"),
        QJsonObject{{QStringLiteral("Profile"), profileFor(root, port)},
                    {QStringLiteral("LoraLockTimeoutMs"), 5000},
                    {QStringLiteral("ReadyTimeoutMs"), 1500}},
        {},
        [&]() { return elapsed.elapsed() >= 120; });
    if (!cancelled.value(QStringLiteral("ok")).toBool()) reportFailure("cancelled", cancelled);
    CHECK(!cancelled.value(QStringLiteral("ok")).toBool());
    CHECK(cancelled.value(QStringLiteral("code")).toString() == QStringLiteral("cancelled"));
    CHECK(elapsed.elapsed() < 2000);

    if (holder.state() != QProcess::NotRunning) {
        CHECK(holder.waitForFinished(6000));
    }
    CHECK(holder.exitStatus() == QProcess::NormalExit);
    CHECK(holder.exitCode() == 0);

    const QJsonObject started = cj::launch_control::invoke(
        QStringLiteral("launch.start"),
        QJsonObject{{QStringLiteral("Profile"), profileFor(root, port)},
                    {QStringLiteral("LoraLockTimeoutMs"), 1000},
                    {QStringLiteral("ReadyTimeoutMs"), 10000}});
    if (!started.value(QStringLiteral("ok")).toBool()) reportFailure("started", started);
    CHECK(started.value(QStringLiteral("ok")).toBool());
    const QString sessionId = started.value(QStringLiteral("sessionId")).toString();
    CHECK(!sessionId.isEmpty());
    CHECK(started.value(QStringLiteral("state")).toString() == QStringLiteral("starting")
          || started.value(QStringLiteral("state")).toString() == QStringLiteral("running"));
    const QJsonObject readyStatus = cj::launch_control::invoke(
        QStringLiteral("launch.waitReady"),
        QJsonObject{{QStringLiteral("sessionId"), sessionId},
                    {QStringLiteral("TimeoutMs"), 3000}});
    CHECK(readyStatus.value(QStringLiteral("ok")).toBool());
    CHECK(readyStatus.value(QStringLiteral("state")).toString() == QStringLiteral("running"));
    CHECK(readyStatus.value(QStringLiteral("timedOut")).toBool() == false);
    const QJsonObject logs = cj::launch_control::invoke(
        QStringLiteral("launch.logs"),
        QJsonObject{{QStringLiteral("sessionId"), sessionId},
                    {QStringLiteral("cursor"), 0},
                    {QStringLiteral("limit"), 100}});
    CHECK(logs.value(QStringLiteral("ok")).toBool());
    bool sawReady = false;
    for (const QJsonValue& entry : logs.value(QStringLiteral("entries")).toArray()) {
        if (entry.toObject().value(QStringLiteral("text")).toString().contains(
                QStringLiteral("fixture ready"))) {
            sawReady = true;
        }
    }
    CHECK(sawReady);
    const QJsonObject stopped = cj::launch_control::invoke(
        QStringLiteral("launch.stop"), QJsonObject{{QStringLiteral("sessionId"), sessionId}});
    CHECK(stopped.value(QStringLiteral("ok")).toBool());
    CHECK(stopped.value(QStringLiteral("state")).toString() == QStringLiteral("stopped"));
    const QJsonObject released = cj::launch_control::invoke(
        QStringLiteral("launch.release"), QJsonObject{{QStringLiteral("sessionId"), sessionId}});
    CHECK(released.value(QStringLiteral("ok")).toBool());
}

void testReadinessCancellationAndTimeout()
{
    const QString root = pathOf(QStringLiteral("never-ready"));
    CHECK(QDir().mkpath(root));
    CHECK(writeFile(QDir(root).filePath(QStringLiteral("main.py")), "fixture\n"));
    const int port = freePort();
    CHECK(port > 0);
    QProcessEnvironment neverReady = QProcessEnvironment::systemEnvironment();
    neverReady.insert(QStringLiteral("CJ_LAUNCH_FIXTURE_MODE"), QStringLiteral("never-ready"));

    QProcessEnvironment normal = QProcessEnvironment::systemEnvironment();
    normal.remove(QStringLiteral("CJ_LAUNCH_FIXTURE_MODE"));
    qputenv("CJ_LAUNCH_FIXTURE_MODE", "never-ready");
    const QJsonObject startedCancelled = cj::launch_control::invoke(
        QStringLiteral("launch.start"),
        QJsonObject{{QStringLiteral("Profile"), profileFor(root, port)},
                    {QStringLiteral("LoraLockTimeoutMs"), 1000},
                    {QStringLiteral("ReadyTimeoutMs"), 8000}});
    qunsetenv("CJ_LAUNCH_FIXTURE_MODE");
    CHECK(startedCancelled.value(QStringLiteral("ok")).toBool());
    const QString cancelledSession =
        startedCancelled.value(QStringLiteral("sessionId")).toString();
    QElapsedTimer cancelTimer;
    cancelTimer.start();
    const QJsonObject cancelled = cj::launch_control::invoke(
        QStringLiteral("launch.waitReady"),
        QJsonObject{{QStringLiteral("sessionId"), cancelledSession},
                    {QStringLiteral("TimeoutMs"), 5000},
                    {QStringLiteral("PollIntervalMs"), 25},
                    {QStringLiteral("StopOnCancel"), true}},
        {},
        [&]() { return cancelTimer.elapsed() >= 120; });
    CHECK(!cancelled.value(QStringLiteral("ok")).toBool());
    CHECK(cancelled.value(QStringLiteral("code")).toString() == QStringLiteral("cancelled"));
    CHECK(cancelled.value(QStringLiteral("stopped")).toBool());
    CHECK(cancelTimer.elapsed() < 3000);
    cj::launch_control::invoke(QStringLiteral("launch.release"),
                               QJsonObject{{QStringLiteral("sessionId"), cancelledSession}});

    qputenv("CJ_LAUNCH_FIXTURE_MODE", "never-ready");
    const QJsonObject startedTimeout = cj::launch_control::invoke(
        QStringLiteral("launch.start"),
        QJsonObject{{QStringLiteral("Profile"), profileFor(root, port)},
                    {QStringLiteral("LoraLockTimeoutMs"), 1000},
                    {QStringLiteral("ReadyTimeoutMs"), 8000}});
    qunsetenv("CJ_LAUNCH_FIXTURE_MODE");
    CHECK(startedTimeout.value(QStringLiteral("ok")).toBool());
    const QString timeoutSession = startedTimeout.value(QStringLiteral("sessionId")).toString();
    const QJsonObject timedOut = cj::launch_control::invoke(
        QStringLiteral("launch.waitReady"),
        QJsonObject{{QStringLiteral("sessionId"), timeoutSession},
                    {QStringLiteral("TimeoutMs"), 120},
                    {QStringLiteral("PollIntervalMs"), 25},
                    {QStringLiteral("StopOnTimeout"), true}});
    CHECK(!timedOut.value(QStringLiteral("ok")).toBool());
    CHECK(timedOut.value(QStringLiteral("code")).toString()
          == QStringLiteral("readiness_timeout"));
    CHECK(timedOut.value(QStringLiteral("timedOut")).toBool());
    CHECK(timedOut.value(QStringLiteral("stopped")).toBool());
    cj::launch_control::invoke(QStringLiteral("launch.release"),
                               QJsonObject{{QStringLiteral("sessionId"), timeoutSession}});
}

void testLowLevelRequestsRemainCompatible()
{
    const QString root = pathOf(QStringLiteral("low-level"));
    CHECK(QDir().mkpath(root));
    const QString marker = QDir(root).filePath(QStringLiteral("argv.txt"));
    const int port = freePort();
    const QJsonObject lowStart{
        {QStringLiteral("executable"), fixturePath(QStringLiteral("cj_core_launch_fixture"))},
        {QStringLiteral("arguments"),
         QJsonArray{QStringLiteral("--listen"), QStringLiteral("127.0.0.1"),
                    QStringLiteral("--port"), QString::number(port),
                    QStringLiteral("--marker"), marker}},
        {QStringLiteral("workingDirectory"), root},
        {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
        {QStringLiteral("port"), port},
        {QStringLiteral("readyTimeoutMs"), 8000},
    };
    const QJsonObject started = cj::launch_control::invoke(
        QStringLiteral("launch.start"), lowStart);
    CHECK(started.value(QStringLiteral("ok")).toBool());
    CHECK(!started.contains(QStringLiteral("plan")));
    const QString sessionId = started.value(QStringLiteral("sessionId")).toString();
    const QJsonObject readyStatus = cj::launch_control::invoke(
        QStringLiteral("launch.waitReady"),
        QJsonObject{{QStringLiteral("sessionId"), sessionId},
                    {QStringLiteral("TimeoutMs"), 3000}});
    CHECK(readyStatus.value(QStringLiteral("ok")).toBool());
    const QJsonObject status = cj::launch_control::invoke(
        QStringLiteral("launch.status"), QJsonObject{{QStringLiteral("sessionId"), sessionId}});
    CHECK(status.value(QStringLiteral("ok")).toBool());
    CHECK(status.value(QStringLiteral("state")).toString() == QStringLiteral("running"));
    const QJsonObject stopped = cj::launch_control::invoke(
        QStringLiteral("launch.stop"), QJsonObject{{QStringLiteral("sessionId"), sessionId}});
    CHECK(stopped.value(QStringLiteral("state")).toString() == QStringLiteral("stopped"));
    const QJsonObject released = cj::launch_control::invoke(
        QStringLiteral("launch.release"), QJsonObject{{QStringLiteral("sessionId"), sessionId}});
    CHECK(released.value(QStringLiteral("ok")).toBool());
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const QString runtimeRoot = QString::fromUtf8(qgetenv("CJ_TEST_RUNTIME_ROOT"));
    if (runtimeRoot.isEmpty()) {
        std::cerr << "CJ_TEST_RUNTIME_ROOT is required\n";
        return 2;
    }
    QDir().mkpath(runtimeRoot);
    QTemporaryDir temporary(QDir(runtimeRoot).filePath(QStringLiteral("launch-test-XXXXXX")));
    if (!temporary.isValid()) {
        std::cerr << "unable to create isolated test directory\n";
        return 2;
    }
    g_root = temporary.path();

    const QJsonObject capabilities = cj::launch_control::invoke(
        QStringLiteral("launch.capabilities"), QJsonObject{});
    CHECK(capabilities.value(QStringLiteral("abiVersion")).toInt() == 1);
    CHECK(capabilities.value(QStringLiteral("operations")).toArray().contains(
        QStringLiteral("launch.plan")));
    CHECK(cj::launch_control::operations().contains(QStringLiteral("launch.waitReady")));

    testPlanArgumentsAndPreparation();
    testLoraLockProtocolAndValidation();
    testCrossProcessLockTimeoutCancelAndRelease();
    testReadinessCancellationAndTimeout();
    testLowLevelRequestsRemainCompatible();
    if (g_failures != 0) {
        std::cerr << g_failures << " launch assertions failed\n";
        return 1;
    }
    std::cout << "launch tests passed\n";
    return 0;
}
