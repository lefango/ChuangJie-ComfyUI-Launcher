#include "cj/business/extensions/extension_manager.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>
#include <QUuid>

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#if defined(Q_OS_WIN)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <Windows.h>
#endif

using namespace cj::business::extensions;
using namespace std::chrono_literals;

namespace {

void require(bool condition, const QString& message)
{
    if (!condition)
        throw std::runtime_error(message.toStdString());
}

QString testRoot()
{
    const QString root = QString::fromUtf8(CJ_EXTENSIONS_TEST_ROOT);
    require(QDir::isAbsolutePath(root), QStringLiteral("测试根目录必须是绝对路径。"));
    require(QDir().mkpath(root), QStringLiteral("无法创建测试根目录：") + root);
    return root;
}

QString sampleDll()
{
    return QString::fromUtf8(CJ_EXTENSIONS_TEST_SAMPLE_DLL);
}

QString fixtureDll()
{
    return QString::fromUtf8(CJ_EXTENSIONS_TEST_FIXTURE_DLL);
}

QString hostExecutable()
{
    return QString::fromUtf8(CJ_EXTENSIONS_TEST_HOST);
}

void copyFile(const QString& source, const QString& destination)
{
    require(QFileInfo::exists(source), QStringLiteral("测试输入文件不存在：") + source);
    if (QFileInfo::exists(destination))
        QFile::remove(destination);
    require(QFile::copy(source, destination),
        QStringLiteral("无法复制测试文件：") + source + QStringLiteral(" -> ") + destination);
}

void writeFile(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate),
        QStringLiteral("无法写入测试文件：") + path);
    require(file.write(bytes) == bytes.size(), QStringLiteral("测试文件写入不完整：") + path);
}

struct ScopedEnvironment {
    explicit ScopedEnvironment(const QString& label)
    {
        path = QDir(testRoot()).filePath(
            label + QStringLiteral("-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
        require(QDir().mkpath(path), QStringLiteral("无法创建测试环境：") + path);
        extensions = QDir(path).filePath(QStringLiteral("extensions"));
        data = QDir(path).filePath(QStringLiteral("data"));
        temporary = QDir(path).filePath(QStringLiteral("temp"));
        require(QDir().mkpath(extensions) && QDir().mkpath(data) && QDir().mkpath(temporary),
            QStringLiteral("无法创建测试子目录。"));
    }

    ~ScopedEnvironment()
    {
        QDir(path).removeRecursively();
    }

    QString path;
    QString extensions;
    QString data;
    QString temporary;
};

void installSample(ScopedEnvironment& environment)
{
    copyFile(sampleDll(),
        QDir(environment.extensions).filePath(QStringLiteral("ChuangJie.Launcher.SampleExtension.dll")));
}

void installFixture(ScopedEnvironment& environment)
{
    copyFile(fixtureDll(),
        QDir(environment.extensions).filePath(QStringLiteral("ChuangJie.Launcher.Extensions.Fixture.dll")));
}

void installBrokenAssembly(ScopedEnvironment& environment)
{
    writeFile(QDir(environment.extensions).filePath(QStringLiteral("broken.dll")),
        QByteArrayLiteral("this is not a managed assembly"));
}

ExtensionHostOptions baseOptions(const ScopedEnvironment& environment)
{
    ExtensionHostOptions options;
    options.executablePath = hostExecutable();
    options.extensionsRoot = environment.extensions;
    options.dataRoot = environment.data;
    options.temporaryRoot = environment.temporary;
    options.startupTimeout = 20s;
    options.requestTimeout = 10s;
    options.cancelGrace = 600ms;
    return options;
}

QJsonObject chineseProfile()
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("fixture-profile")},
        {QStringLiteral("name"), QStringLiteral("中文环境")},
        {QStringLiteral("rootPath"), QStringLiteral("C:/合成环境")},
        {QStringLiteral("comfyPath"), QStringLiteral("C:/复核/ComfyUI")},
        {QStringLiteral("pythonPath"), QStringLiteral("C:/复核/python.exe")},
        {QStringLiteral("gitPath"), QStringLiteral("git")},
        {QStringLiteral("launch"),
            QJsonObject{
                {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                {QStringLiteral("port"), 18188},
                {QStringLiteral("extraArguments"), QJsonArray{}},
            }},
    };
}

struct EventLog {
    QVector<QJsonObject> items;

    bool contains(const QString& type, const QString& requestId = QString()) const
    {
        for (const QJsonObject& item : items) {
            if (item.value(QStringLiteral("type")).toString() != type)
                continue;
            if (!requestId.isEmpty()
                && item.value(QStringLiteral("requestId")).toString() != requestId) {
                continue;
            }
            return true;
        }
        return false;
    }

    QVector<QJsonObject> matching(const QString& type) const
    {
        QVector<QJsonObject> result;
        for (const QJsonObject& item : items) {
            if (item.value(QStringLiteral("type")).toString() == type)
                result.append(item);
        }
        return result;
    }
};

bool logsContain(const QStringList& logs, const QString& needle)
{
    for (const QString& line : logs) {
        if (line.contains(needle))
            return true;
    }
    return false;
}

const ExtensionService* findService(const ExtensionCatalog& catalog, const QString& id)
{
    for (const ExtensionService& service : catalog.services) {
        if (service.id == id)
            return &service;
    }
    return nullptr;
}

void runConfigBoundaryTest()
{
    ScopedEnvironment environment(QStringLiteral("config-boundary"));
    installSample(environment);
    EventLog events;
    ExtensionHostOptions options = baseOptions(environment);
    options.eventSink = [&events](const QJsonObject& event) { events.items.append(event); };
    ExtensionManager manager(options);
    QString error;
    require(manager.start(&error), QStringLiteral("正常配置启动失败：") + error);
    require(manager.isRunning(), QStringLiteral("配置测试宿主未进入运行状态。"));
    require(manager.hostPid() > 0, QStringLiteral("配置测试宿主 PID 无效。"));
    require(events.contains(QStringLiteral("host.starting")), QStringLiteral("缺少 host.starting。"));
    require(events.contains(QStringLiteral("host.ready")), QStringLiteral("缺少 host.ready。"));
    manager.stop();
    require(!manager.isRunning(), QStringLiteral("停止后仍报告运行。"));
    require(manager.hostPid() == 0, QStringLiteral("停止后 PID 未清零。"));
    require(events.contains(QStringLiteral("host.stopped")), QStringLiteral("缺少 host.stopped。"));
    require(QDir(environment.temporary).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty(),
        QStringLiteral("宿主停止后临时目录未清理。"));

    ScopedEnvironment invalidHostEnvironment(QStringLiteral("host-in-root"));
    const QString localHost = QDir(invalidHostEnvironment.extensions)
                                  .filePath(QFileInfo(hostExecutable()).fileName());
    copyFile(hostExecutable(), localHost);
    ExtensionHostOptions invalidHost = baseOptions(invalidHostEnvironment);
    invalidHost.executablePath = localHost;
    ExtensionManager rejectedHost(invalidHost);
    QString rejectedError;
    require(!rejectedHost.start(&rejectedError), QStringLiteral("扩展目录内的宿主可执行文件被错误接受。"));
    require(rejectedError.contains(QStringLiteral("不能放在扩展目录内")),
        QStringLiteral("宿主位置错误诊断不明确：") + rejectedError);

    ExtensionHostOptions missingData = baseOptions(environment);
    missingData.dataRoot = QDir(environment.path).filePath(QStringLiteral("missing-data"));
    ExtensionManager rejectedData(missingData);
    require(!rejectedData.start(&rejectedError), QStringLiteral("不存在的数据目录被错误接受。"));

    ExtensionHostOptions invalidLimit = baseOptions(environment);
    invalidLimit.maxFrameBytes = 128;
    ExtensionManager rejectedLimit(invalidLimit);
    require(!rejectedLimit.start(&rejectedError), QStringLiteral("过小帧上限被错误接受。"));
}

void runCatalogAndFailureTest()
{
    ScopedEnvironment environment(QStringLiteral("catalog"));
    installSample(environment);
    installFixture(environment);
    installBrokenAssembly(environment);
    copyFile(QDir(QFileInfo(hostExecutable()).absolutePath())
                 .filePath(QStringLiteral("ChuangJie.Launcher.Core.dll")),
        QDir(environment.extensions).filePath(QStringLiteral("ChuangJie.Launcher.Core.dll")));
    const QString ignoredDirectory = QDir(environment.extensions).filePath(QStringLiteral("ignored"));
    require(QDir().mkpath(ignoredDirectory), QStringLiteral("无法创建嵌套扩展目录。"));
    copyFile(sampleDll(),
        QDir(ignoredDirectory).filePath(QStringLiteral("ChuangJie.Launcher.SampleExtension.dll")));

    EventLog events;
    ExtensionHostOptions options = baseOptions(environment);
    options.eventSink = [&events](const QJsonObject& event) { events.items.append(event); };
    ExtensionManager manager(options);
    QString error;
    require(manager.start(&error), QStringLiteral("目录测试启动失败：") + error);

    const ExtensionCatalog catalog = manager.catalog();
    require(catalog.hostPid == manager.hostPid(), QStringLiteral("目录 PID 不一致。"));
    require(catalog.extensions.size() == 2, QStringLiteral("应只加载两个扩展模块。"));
    require(catalog.pages.size() == 2, QStringLiteral("应只注册两个页面。"));
    require(catalog.commands.size() == 5, QStringLiteral("应注册五个测试命令（含 Sample）。"));
    require(catalog.hooks.size() == 3, QStringLiteral("应注册三个钩子。"));
    require(catalog.argumentProviders.size() == 2, QStringLiteral("应注册两个参数提供器。"));

    bool sawSamplePage = false;
    bool sawFixturePage = false;
    bool sawRollbackPage = false;
    for (const ExtensionPage& page : catalog.pages) {
        sawSamplePage |= page.id == QStringLiteral("sample.environment")
            && page.extensionId == QStringLiteral("chuangjie.sample");
        sawFixturePage |= page.id == QStringLiteral("fixture.page")
            && page.extensionId == QStringLiteral("chuangjie.fixture");
        sawRollbackPage |= page.id == QStringLiteral("fixture.rollback");
    }
    require(sawSamplePage && sawFixturePage && !sawRollbackPage,
        QStringLiteral("页面归属或失败回滚不正确。"));

    bool sawReadyHook = false;
    bool sawBeforeLaunch = false;
    bool sawBeforeStop = false;
    for (const ExtensionHook& hook : catalog.hooks) {
        sawReadyHook |= hook.id == QStringLiteral("sample.ready")
            && hook.event == ExtensionHookEvent::AfterReady;
        sawBeforeLaunch |= hook.id == QStringLiteral("fixture.beforeLaunch")
            && hook.event == ExtensionHookEvent::BeforeLaunch;
        sawBeforeStop |= hook.id == QStringLiteral("fixture.beforeStop")
            && hook.event == ExtensionHookEvent::BeforeStop;
    }
    require(sawReadyHook && sawBeforeLaunch && sawBeforeStop, QStringLiteral("钩子目录不正确。"));

    const ExtensionService* version = findService(catalog, QStringLiteral("sample.version"));
    require(version != nullptr && version->serialized
            && version->value.toString() == QStringLiteral("0.1.0"),
        QStringLiteral("SampleExtension 服务目录不正确。"));
    const ExtensionService* details = findService(catalog, QStringLiteral("fixture.details"));
    require(details != nullptr && details->serialized && details->value.isObject()
            && details->value.toObject().value(QStringLiteral("version")).toString()
                == QStringLiteral("0.2.0"),
        QStringLiteral("结构化服务目录不正确。"));
    const ExtensionService* unserializable = findService(catalog, QStringLiteral("fixture.unserializable"));
    require(unserializable != nullptr && !unserializable->serialized,
        QStringLiteral("不可序列化服务未记录。"));
    require(!catalog.serviceErrors.isEmpty()
            && catalog.serviceErrors.first().serviceId == QStringLiteral("fixture.unserializable"),
        QStringLiteral("服务序列化错误未记录。"));

    bool sawBroken = false;
    bool sawBadModule = false;
    for (const ExtensionFailure& failure : catalog.failures) {
        if (failure.file.endsWith(QStringLiteral("broken.dll"), Qt::CaseInsensitive))
            sawBroken = true;
        if (failure.extensionId == QStringLiteral("chuangjie.fixture.bad")
            && failure.error.contains(QStringLiteral("fixture registration failed"))) {
            sawBadModule = true;
        }
    }
    require(sawBroken && sawBadModule, QStringLiteral("失败扩展没有完整记录。"));
    require(events.contains(QStringLiteral("extension.loaded")),
        QStringLiteral("缺少 extension.loaded 事件。"));
    require(events.contains(QStringLiteral("extension.failed")),
        QStringLiteral("缺少 extension.failed 事件。"));
    require(events.contains(QStringLiteral("extension.ignored")),
        QStringLiteral("缺少辅助 DLL ignored 事件。"));

    const QJsonObject dispatch = manager.dispatch(QJsonObject{
        {QStringLiteral("op"), QStringLiteral("command.execute")},
        {QStringLiteral("commandId"), QStringLiteral("fixture.fail")},
    });
    require(!dispatch.value(QStringLiteral("ok")).toBool(true), QStringLiteral("失败命令被报告成功。"));
    require(dispatch.value(QStringLiteral("code")).toString() == QStringLiteral("command_failed"),
        QStringLiteral("命令异常错误码不正确。"));
    require(manager.isRunning(), QStringLiteral("命令异常不应终止扩展宿主。"));
    manager.stop();
}

void runSampleCompatibilityTest()
{
    ScopedEnvironment environment(QStringLiteral("sample"));
    installSample(environment);
    installFixture(environment);
    EventLog events;
    ExtensionHostOptions options = baseOptions(environment);
    options.eventSink = [&events](const QJsonObject& event) { events.items.append(event); };
    ExtensionManager manager(options);
    QString error;
    require(manager.start(&error), QStringLiteral("Sample 兼容测试启动失败：") + error);
    const qint64 firstPid = manager.hostPid();

    const ExtensionCallResult nullProfile = manager.executeCommand(QStringLiteral("sample.inspect"));
    require(nullProfile.ok && !nullProfile.cancelled, QStringLiteral("Sample 空 profile 命令失败。"));
    require(nullProfile.logs.size() == 1
            && nullProfile.logs.first().contains(QStringLiteral("尚未选择环境")),
        QStringLiteral("Sample 空 profile 日志不正确。"));
    require(events.contains(QStringLiteral("extension.command.started")),
        QStringLiteral("缺少扩展命令开始事件。"));
    require(events.contains(QStringLiteral("extension.log")),
        QStringLiteral("缺少扩展日志事件。"));

    const QJsonObject profile = chineseProfile();
    const ExtensionCallResult withProfile = manager.executeCommand(QStringLiteral("sample.inspect"), profile);
    require(withProfile.ok, QStringLiteral("Sample 中文 profile 命令失败。"));
    require(logsContain(withProfile.logs, QStringLiteral("中文环境"))
            && logsContain(withProfile.logs, QStringLiteral("C:/复核/ComfyUI")),
        QStringLiteral("Sample 中文 profile 日志不完整。"));

    const ExtensionHookResult ready = manager.invokeHooks(ExtensionHookEvent::AfterReady, profile);
    require(ready.ok && ready.hookIds == QStringList{QStringLiteral("sample.ready")},
        QStringLiteral("Sample AfterReady 钩子失败。"));
    require(logsContain(ready.logs, QStringLiteral("ComfyUI 服务已就绪")),
        QStringLiteral("Sample AfterReady 日志不正确。"));

    const ExtensionHookResult beforeLaunch = manager.invokeHooks(ExtensionHookEvent::BeforeLaunch, profile);
    require(beforeLaunch.ok && beforeLaunch.hookIds.contains(QStringLiteral("fixture.beforeLaunch")),
        QStringLiteral("BeforeLaunch 钩子失败。"));
    require(logsContain(beforeLaunch.logs, QStringLiteral("fixture: beforeLaunch=中文环境")),
        QStringLiteral("BeforeLaunch profile 日志不正确。"));

    const ExtensionHookResult beforeStop = manager.invokeHooks(ExtensionHookEvent::BeforeStop, profile);
    require(beforeStop.ok && beforeStop.hookIds.contains(QStringLiteral("fixture.beforeStop")),
        QStringLiteral("BeforeStop 钩子失败。"));
    require(logsContain(beforeStop.logs, QStringLiteral("fixture: beforeStop=中文环境")),
        QStringLiteral("BeforeStop profile 日志不正确。"));

    const ExtensionArgumentsResult arguments = manager.collectArguments(profile);
    require(arguments.ok, QStringLiteral("参数提供器调用失败。"));
    require(arguments.providerIds.contains(QStringLiteral("sample.arguments"))
            && arguments.providerIds.contains(QStringLiteral("fixture.arguments")),
        QStringLiteral("参数提供器列表不完整。"));
    require(arguments.arguments == QStringList{QStringLiteral("--fixture=中文环境")},
        QStringLiteral("参数合并结果不正确。"));

    const QJsonObject invalidProfile = manager.dispatch(QJsonObject{
        {QStringLiteral("op"), QStringLiteral("command.execute")},
        {QStringLiteral("commandId"), QStringLiteral("sample.inspect")},
        {QStringLiteral("profile"), QStringLiteral("not-an-object")},
    });
    require(!invalidProfile.value(QStringLiteral("ok")).toBool(true)
            && invalidProfile.value(QStringLiteral("code")).toString() == QStringLiteral("invalid_profile"),
        QStringLiteral("无效 profile 未返回 invalid_profile。"));

    const QJsonObject missingCommand = manager.dispatch(QJsonObject{
        {QStringLiteral("op"), QStringLiteral("command.execute")},
    });
    require(!missingCommand.value(QStringLiteral("ok")).toBool(true)
            && missingCommand.value(QStringLiteral("code")).toString() == QStringLiteral("invalid_arguments"),
        QStringLiteral("缺失 commandId 未返回 invalid_arguments。"));

    const QJsonObject unknownOperation = manager.dispatch(QJsonObject{
        {QStringLiteral("op"), QStringLiteral("does.not.exist")},
    });
    require(!unknownOperation.value(QStringLiteral("ok")).toBool(true)
            && unknownOperation.value(QStringLiteral("code")).toString() == QStringLiteral("invalid_operation"),
        QStringLiteral("未知操作未返回 invalid_operation。"));

    const QJsonObject wrongProtocol = manager.dispatch(QJsonObject{
        {QStringLiteral("protocol"), QStringLiteral("unknown/1")},
        {QStringLiteral("op"), QStringLiteral("catalog.get")},
    });
    require(!wrongProtocol.value(QStringLiteral("ok")).toBool(true)
            && wrongProtocol.value(QStringLiteral("code")).toString() == QStringLiteral("protocol_error"),
        QStringLiteral("协议错误未返回 protocol_error。"));

    const QJsonObject missingCommandInfo = manager.dispatch(QJsonObject{
        {QStringLiteral("op"), QStringLiteral("command.execute")},
        {QStringLiteral("commandId"), QStringLiteral("missing.command")},
    });
    require(missingCommandInfo.value(QStringLiteral("code")).toString() == QStringLiteral("command_not_found"),
        QStringLiteral("缺失命令错误码不正确。"));

    const QJsonObject missingArgumentsProfile = manager.dispatch(QJsonObject{
        {QStringLiteral("op"), QStringLiteral("arguments.resolve")},
    });
    require(missingArgumentsProfile.value(QStringLiteral("code")).toString() == QStringLiteral("invalid_profile"),
        QStringLiteral("参数缺少 profile 的错误码不正确。"));

    const QJsonObject oversized = manager.dispatch(QJsonObject{
        {QStringLiteral("op"), QStringLiteral("command.execute")},
        {QStringLiteral("commandId"), QString(2 * 1024 * 1024, u'x')},
    });
    require(oversized.value(QStringLiteral("code")).toString() == QStringLiteral("frame_too_large"),
        QStringLiteral("超大请求未在宿主侧拒绝。"));
    require(manager.isRunning(), QStringLiteral("错误请求后宿主应继续运行。"));

    manager.stop();
    require(!manager.isRunning(), QStringLiteral("停止后仍为运行。"));
    const qint64 restarted = [&] {
        require(manager.start(&error), QStringLiteral("重启失败：") + error);
        return manager.hostPid();
    }();
    require(restarted > 0 && restarted != firstPid, QStringLiteral("宿主重启 PID 未变化。"));
    const ExtensionCallResult afterRestart = manager.executeCommand(QStringLiteral("sample.inspect"), profile);
    require(afterRestart.ok, QStringLiteral("重启后 Sample 命令失败。"));
}

void runAllowlistTest()
{
    ScopedEnvironment environment(QStringLiteral("allowlist"));
    installSample(environment);
    installFixture(environment);
    installBrokenAssembly(environment);
    EventLog events;
    ExtensionHostOptions options = baseOptions(environment);
    options.allowedAssemblies = {QStringLiteral("ChuangJie.Launcher.SampleExtension.dll")};
    options.eventSink = [&events](const QJsonObject& event) { events.items.append(event); };
    ExtensionManager manager(options);
    QString error;
    require(manager.start(&error), QStringLiteral("白名单宿启动失败：") + error);
    const ExtensionCatalog catalog = manager.catalog();
    require(catalog.extensions.size() == 1 && catalog.extensions.first().id == QStringLiteral("chuangjie.sample"),
        QStringLiteral("白名单未限制加载程序集。"));
    require(catalog.failures.isEmpty(), QStringLiteral("未列入白名单的程序集不应被尝试加载。"));
    const ExtensionCallResult blocked = manager.executeCommand(QStringLiteral("fixture.wait"));
    require(!blocked.ok && blocked.code == QStringLiteral("command_not_found"),
        QStringLiteral("白名单外扩展命令仍可调用。"));
    require(manager.executeCommand(QStringLiteral("sample.inspect")).ok,
        QStringLiteral("白名单内 Sample 命令失败。"));
}

void runCancellationRecoveryTest()
{
    ScopedEnvironment environment(QStringLiteral("cancel"));
    installSample(environment);
    installFixture(environment);
    EventLog events;
    std::atomic_bool commandStarted{false};
    ExtensionHostOptions options = baseOptions(environment);
    options.cancelGrace = 500ms;
    options.eventSink = [&](const QJsonObject& event) {
        events.items.append(event);
        if (event.value(QStringLiteral("type")).toString() == QStringLiteral("extension.command.started"))
            commandStarted.store(true, std::memory_order_release);
    };
    ExtensionManager manager(options);
    QString error;
    require(manager.start(&error), QStringLiteral("取消测试启动失败：") + error);
    const qint64 oldPid = manager.hostPid();
    const QJsonObject profile = chineseProfile();

    commandStarted.store(false, std::memory_order_release);
    std::atomic_bool cancelCooperative{false};
    std::thread cooperativeTrigger([&] {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!commandStarted.load(std::memory_order_acquire)
            && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(5ms);
        }
        std::this_thread::sleep_for(100ms);
        cancelCooperative.store(true, std::memory_order_release);
    });
    const ExtensionCallResult cooperative = manager.executeCommand(
        QStringLiteral("fixture.wait"), profile, &cancelCooperative);
    cooperativeTrigger.join();
    require(!cooperative.ok && cooperative.cancelled && !cooperative.timedOut
            && cooperative.code == QStringLiteral("cancelled"),
        QStringLiteral("协作取消结果不正确：") + cooperative.code + cooperative.error);
    require(logsContain(cooperative.logs, QStringLiteral("fixture: waiting"))
            && logsContain(cooperative.logs, QStringLiteral("fixture: cancelled")),
        QStringLiteral("协作取消日志不完整。"));
    require(manager.isRunning() && manager.hostPid() == oldPid,
        QStringLiteral("协作取消不应替换宿主进程。"));
    require(manager.executeCommand(QStringLiteral("sample.inspect"), profile).ok,
        QStringLiteral("协作取消后宿主不可用。"));

    commandStarted.store(false, std::memory_order_release);
    std::atomic_bool cancelBlocking{false};
    std::thread blockingTrigger([&] {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!commandStarted.load(std::memory_order_acquire)
            && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(5ms);
        }
        std::this_thread::sleep_for(100ms);
        cancelBlocking.store(true, std::memory_order_release);
    });
    const ExtensionCallResult blocking = manager.executeCommand(
        QStringLiteral("fixture.block"), profile, &cancelBlocking);
    blockingTrigger.join();
    require(!blocking.ok && blocking.cancelled && blocking.code == QStringLiteral("cancelled"),
        QStringLiteral("非协作取消结果不正确。"));
    require(logsContain(blocking.logs, QStringLiteral("fixture: blocking")),
        QStringLiteral("非协作取消前日志丢失。"));

    const ExtensionCallResult afterKill = manager.executeCommand(QStringLiteral("sample.inspect"), profile);
    require(afterKill.ok, QStringLiteral("强制回收后无法自动重启：") + afterKill.code + afterKill.error);
    require(manager.hostPid() != oldPid, QStringLiteral("强制回收后 PID 未变化。"));
    require(events.contains(QStringLiteral("request.cancelled")),
        QStringLiteral("缺少 request.cancelled 事件。"));
    require(events.contains(QStringLiteral("host.terminated")),
        QStringLiteral("缺少 host.terminated 事件。"));
}

void runTimeoutRecoveryTest()
{
    ScopedEnvironment environment(QStringLiteral("timeout"));
    installSample(environment);
    installFixture(environment);
    EventLog events;
    ExtensionHostOptions options = baseOptions(environment);
    options.requestTimeout = 700ms;
    options.cancelGrace = 150ms;
    options.eventSink = [&events](const QJsonObject& event) { events.items.append(event); };
    ExtensionManager manager(options);
    QString error;
    require(manager.start(&error), QStringLiteral("超时测试启动失败：") + error);
    const qint64 oldPid = manager.hostPid();
    const QJsonObject profile = chineseProfile();

    const ExtensionCallResult timedOut = manager.executeCommand(QStringLiteral("fixture.block"), profile);
    require(!timedOut.ok && timedOut.timedOut && timedOut.code == QStringLiteral("request_timeout"),
        QStringLiteral("超时结果不正确：") + timedOut.code + timedOut.error);
    require(logsContain(timedOut.logs, QStringLiteral("fixture: blocking")),
        QStringLiteral("超时前日志丢失。"));
    require(events.contains(QStringLiteral("request.timed_out")),
        QStringLiteral("缺少 request.timed_out 事件。"));
    const ExtensionCallResult next = manager.executeCommand(QStringLiteral("sample.inspect"), profile);
    require(next.ok, QStringLiteral("超时回收后宿主未自动恢复：") + next.code + next.error);
    require(manager.hostPid() != oldPid, QStringLiteral("超时回收后 PID 未变化。"));
}

void runAsyncQmlApiTest()
{
    ScopedEnvironment environment(QStringLiteral("async"));
    installSample(environment);
    installFixture(environment);
    ExtensionHostOptions options = baseOptions(environment);
    ExtensionManager manager(options);
    QString error;
    const bool started = manager.start(&error);
    require(started, QStringLiteral("异步测试启动失败：") + error);

    const QJsonObject profile = chineseProfile();
    QHash<QString, QJsonObject> responses;
    QStringList observedEvents;
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&manager, &ExtensionManager::requestFinished, &loop,
        [&](const QString& id, const QJsonObject& response) {
            responses.insert(id, response);
            if (responses.size() == 4)
                loop.quit();
        });
    QObject::connect(&manager, &ExtensionManager::eventReceived, &loop,
        [&](const QJsonObject& event) {
            observedEvents.append(event.value(QStringLiteral("type")).toString()
                + QStringLiteral(":") + event.value(QStringLiteral("requestId")).toString());
        });

    const QString commandId = manager.executeCommandAsync(QStringLiteral("sample.inspect"), profile);
    const QString argumentsId = manager.collectArgumentsAsync(profile);
    const QString unknownId = manager.request(QJsonObject{
        {QStringLiteral("op"), QStringLiteral("does.not.exist")},
    });
    const QString queuedCancelId = manager.executeCommandAsync(QStringLiteral("fixture.wait"), profile);
    manager.cancelRequest(queuedCancelId);

    require(!commandId.isEmpty() && !argumentsId.isEmpty() && !unknownId.isEmpty()
            && !queuedCancelId.isEmpty(),
        QStringLiteral("异步 API 未返回请求 ID。"));
    require(QSet<QString>({commandId, argumentsId, unknownId, queuedCancelId}).size() == 4,
        QStringLiteral("异步请求 ID 不唯一。"));

    timeout.start(10000);
    if (responses.size() != 4)
        loop.exec();
    timeout.stop();

    require(responses.size() == 4, QStringLiteral("异步请求未全部收到响应。"));
    require(responses.value(commandId).value(QStringLiteral("ok")).toBool(false),
        QStringLiteral("异步 Sample 命令失败。"));
    const QJsonObject argumentsResult = responses.value(argumentsId)
                                            .value(QStringLiteral("result")).toObject();
    require(argumentsResult.value(QStringLiteral("arguments")).toArray().contains(
                QStringLiteral("--fixture=中文环境")),
        QStringLiteral("异步参数响应不正确。"));
    require(responses.value(unknownId).value(QStringLiteral("code")).toString()
            == QStringLiteral("invalid_operation"),
        QStringLiteral("异步未知操作错误码不正确。"));
    require(responses.value(queuedCancelId).value(QStringLiteral("code")).toString()
            == QStringLiteral("cancelled"),
        QStringLiteral("异步排队取消响应不正确。"));
    require(observedEvents.contains(QStringLiteral("extension.command.started:") + commandId),
        QStringLiteral("异步事件未携带正确请求 ID。"));
    require(observedEvents.contains(QStringLiteral("extension.arguments.resolved:") + argumentsId),
        QStringLiteral("异步参数事件缺失。"));
    require(manager.isRunning(), QStringLiteral("异步测试后宿主不可用。"));
}

void runProcessTreeOwnershipTest()
{
#if defined(Q_OS_WIN)
    ScopedEnvironment environment(QStringLiteral("process-tree"));
    installFixture(environment);
    EventLog events;
    ExtensionHostOptions options = baseOptions(environment);
    options.eventSink = [&events](const QJsonObject& event) { events.items.append(event); };
    ExtensionManager manager(options);
    QString error;
    require(manager.start(&error), QStringLiteral("进程树测试启动失败：") + error);
    const ExtensionCallResult spawn = manager.executeCommand(
        QStringLiteral("fixture.spawn"), chineseProfile());
    require(spawn.ok, QStringLiteral("fixture.spawn 失败：") + spawn.error);

    qint64 childPid = 0;
    for (const QString& line : spawn.logs) {
        const qsizetype index = line.indexOf(QStringLiteral("fixture: child="));
        if (index >= 0) {
            bool ok = false;
            const qsizetype length = line.indexOf(QRegularExpression(QStringLiteral("\\D")), index + 15);
            Q_UNUSED(length);
            const QString tail = line.mid(index + 15).section(QRegularExpression(QStringLiteral("\\D")), 0, 0);
            childPid = tail.toLongLong(&ok);
            if (ok)
                break;
        }
    }
    require(childPid > 0, QStringLiteral("未从 fixture.spawn 日志得到子进程 PID。"));

    HANDLE child = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(childPid));
    require(child != nullptr, QStringLiteral("无法打开 fixture 子进程句柄。"));
    require(WaitForSingleObject(child, 0) == WAIT_TIMEOUT,
        QStringLiteral("fixture 子进程在宿主停止前已退出。"));

    manager.stop();
    const DWORD waitResult = WaitForSingleObject(child, 5000);
    if (waitResult != WAIT_OBJECT_0)
        TerminateProcess(child, 1);
    CloseHandle(child);
    require(waitResult == WAIT_OBJECT_0,
        QStringLiteral("宿主停止后扩展启动的子进程仍存活。"));
    require(events.contains(QStringLiteral("host.stopped")),
        QStringLiteral("进程树测试缺少 host.stopped 事件。"));
#else
    std::cout << "SKIP process tree ownership: Windows job object test" << std::endl;
#endif
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const std::vector<std::pair<QString, std::function<void()>>> cases{
        {QStringLiteral("configuration boundary and validation"), runConfigBoundaryTest},
        {QStringLiteral("catalog, failures, services and rollback"), runCatalogAndFailureTest},
        {QStringLiteral("SampleExtension command, hooks, arguments and profile"), runSampleCompatibilityTest},
        {QStringLiteral("trusted assembly allowlist"), runAllowlistTest},
        {QStringLiteral("cooperative and non-cooperative cancellation recovery"), runCancellationRecoveryTest},
        {QStringLiteral("timeout and lazy host recovery"), runTimeoutRecoveryTest},
        {QStringLiteral("QML-facing asynchronous request correlation"), runAsyncQmlApiTest},
        {QStringLiteral("process tree ownership"), runProcessTreeOwnershipTest},
    };

    int failed = 0;
    for (const auto& [name, test] : cases) {
        try {
            test();
            std::cout << "PASS " << name.toUtf8().constData() << std::endl;
        } catch (const std::exception& exception) {
            ++failed;
            std::cerr << "FAIL " << name.toUtf8().constData() << ": " << exception.what() << std::endl;
        }
    }
    std::cout << (static_cast<int>(cases.size()) - failed) << "/" << cases.size()
              << " extension test cases passed" << std::endl;
    return failed == 0 ? 0 : 1;
}
