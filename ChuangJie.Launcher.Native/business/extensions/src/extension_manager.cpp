#include "cj/business/extensions/extension_manager.hpp"

#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSignalBlocker>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <cstddef>
#include <deque>
#include <limits>
#include <optional>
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

namespace cj::business::extensions {
namespace {

constexpr int kMinFrameBytes = 64 * 1024;
constexpr int kMaxFrameBytes = 8 * 1024 * 1024;
constexpr int kDefaultMaxAssemblies = 128;
constexpr int kMaxRequestIdLength = 128;
constexpr qsizetype kMaxStderrTail = 16 * 1024;

QString extensionStateName(bool running)
{
    return running ? QStringLiteral("ready") : QStringLiteral("stopped");
}

QString pathForCompare(QString path)
{
    path = QDir::cleanPath(QDir::fromNativeSeparators(path));
#if defined(Q_OS_WIN)
    return path.toCaseFolded();
#else
    return path;
#endif
}

bool samePath(const QString& left, const QString& right)
{
    return pathForCompare(left) == pathForCompare(right);
}

bool pathIsInside(const QString& child, const QString& parent)
{
    QString normalizedChild = pathForCompare(child);
    QString normalizedParent = pathForCompare(parent);
    if (normalizedChild == normalizedParent)
        return false;
    if (!normalizedParent.endsWith(u'/'))
        normalizedParent += u'/';
    return normalizedChild.startsWith(normalizedParent);
}

QJsonObject failureResponse(const QString& id, const QString& code, const QString& error)
{
    return QJsonObject{
        {QStringLiteral("protocol"), QString::fromLatin1(kExtensionProtocol)},
        {QStringLiteral("id"), id},
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("error"), error},
    };
}

QJsonArray stringArray(const QStringList& values)
{
    QJsonArray result;
    for (const QString& value : values)
        result.append(value);
    return result;
}

QStringList jsonStringList(const QJsonValue& value, const QString& label, QString* error)
{
    QStringList result;
    if (!value.isArray()) {
        if (error != nullptr)
            *error = label + QStringLiteral(" 必须是字符串数组。");
        return {};
    }
    for (const QJsonValue& item : value.toArray()) {
        if (!item.isString()) {
            if (error != nullptr)
                *error = label + QStringLiteral(" 必须是字符串数组。");
            return {};
        }
        result.append(item.toString());
    }
    return result;
}

bool readRequiredString(const QJsonObject& object, const QString& key, QString* value, QString* error,
    const QString& label)
{
    const QJsonValue item = object.value(key);
    if (!item.isString() || item.toString().isEmpty()) {
        if (error != nullptr)
            *error = label + QStringLiteral("缺少数值或类型错误。");
        return false;
    }
    *value = item.toString();
    return true;
}

QString exitDescription(QProcess::ExitStatus status, int exitCode, const QString& stderrTail)
{
    const QString statusName = status == QProcess::NormalExit ? QStringLiteral("normal")
                                                              : QStringLiteral("crash");
    QString detail = QStringLiteral("扩展宿主意外退出（status=%1, exit=%2）。").arg(statusName).arg(exitCode);
    if (!stderrTail.trimmed().isEmpty())
        detail += QStringLiteral("stderr: ") + stderrTail.trimmed();
    return detail;
}

ExtensionCallResult callResultFromResponse(const QJsonObject& response)
{
    ExtensionCallResult result;
    result.ok = response.value(QStringLiteral("ok")).toBool(false);
    result.result = response.value(QStringLiteral("result"));
    if (result.result.isUndefined())
        result.result = QJsonValue(QJsonValue::Null);
    result.code = response.value(QStringLiteral("code")).toString();
    result.error = response.value(QStringLiteral("error")).toString();
    result.cancelled = result.code == QStringLiteral("cancelled");
    result.timedOut = result.code == QStringLiteral("request_timeout");
    const QJsonValue logs = response.value(QStringLiteral("logs"));
    if (logs.isArray()) {
        for (const QJsonValue& item : logs.toArray()) {
            if (item.isString())
                result.logs.append(item.toString());
        }
    }
    if (!result.ok && result.error.isEmpty())
        result.error = QStringLiteral("扩展宿主请求失败。");
    return result;
}

ExtensionHookResult hookResultFromResponse(const QJsonObject& response)
{
    ExtensionHookResult result;
    static_cast<ExtensionCallResult&>(result) = callResultFromResponse(response);
    if (result.result.isObject()) {
        const QJsonValue ids = result.result.toObject().value(QStringLiteral("hookIds"));
        if (ids.isArray()) {
            for (const QJsonValue& item : ids.toArray()) {
                if (item.isString())
                    result.hookIds.append(item.toString());
            }
        }
    }
    return result;
}

#if defined(Q_OS_WIN)
class HostJob final {
public:
    HostJob() = default;
    ~HostJob() { close(); }

    HostJob(const HostJob&) = delete;
    HostJob& operator=(const HostJob&) = delete;

    bool prepare(QString* error)
    {
        close();
        job_ = CreateJobObjectW(nullptr, nullptr);
        if (job_ == nullptr) {
            *error = QStringLiteral("无法创建扩展宿主作业对象。");
            return false;
        }

        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            *error = QStringLiteral("无法配置扩展宿主作业对象。");
            close();
            return false;
        }

        SIZE_T attributeSize = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
        attributeStorage_.resize(attributeSize);
        attributeList_ = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage_.data());
        if (!InitializeProcThreadAttributeList(attributeList_, 1, 0, &attributeSize)) {
            *error = QStringLiteral("无法初始化扩展宿主启动属性。");
            close();
            return false;
        }
        attributeInitialized_ = true;
        if (!UpdateProcThreadAttribute(attributeList_, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job_,
                sizeof(job_), nullptr, nullptr)) {
            *error = QStringLiteral("无法把扩展宿主绑定到作业对象。");
            close();
            return false;
        }
        return true;
    }

    void modify(QProcess::CreateProcessArguments* arguments)
    {
        startupInfo_.StartupInfo = *arguments->startupInfo;
        startupInfo_.StartupInfo.cb = sizeof(startupInfo_);
        startupInfo_.lpAttributeList = attributeList_;
        arguments->startupInfo = &startupInfo_.StartupInfo;
        arguments->flags |= EXTENDED_STARTUPINFO_PRESENT;
    }

    void terminate()
    {
        if (job_ != nullptr) {
            TerminateJobObject(job_, 1);
            close();
        }
    }

    void close()
    {
        if (attributeInitialized_) {
            DeleteProcThreadAttributeList(attributeList_);
            attributeInitialized_ = false;
            attributeList_ = nullptr;
        }
        attributeStorage_.clear();
        if (job_ != nullptr) {
            CloseHandle(job_);
            job_ = nullptr;
        }
    }

private:
    HANDLE job_ = nullptr;
    STARTUPINFOEXW startupInfo_{};
    std::vector<std::byte> attributeStorage_;
    LPPROC_THREAD_ATTRIBUTE_LIST attributeList_ = nullptr;
    bool attributeInitialized_ = false;
};
#endif

} // namespace

QString extensionHookEventName(ExtensionHookEvent event)
{
    switch (event) {
    case ExtensionHookEvent::BeforeLaunch: return QStringLiteral("beforeLaunch");
    case ExtensionHookEvent::AfterReady: return QStringLiteral("afterReady");
    case ExtensionHookEvent::BeforeStop: return QStringLiteral("beforeStop");
    }
    return QStringLiteral("beforeLaunch");
}

bool parseExtensionHookEvent(const QString& name, ExtensionHookEvent* event)
{
    if (event == nullptr)
        return false;
    if (name == QStringLiteral("beforeLaunch")) {
        *event = ExtensionHookEvent::BeforeLaunch;
        return true;
    }
    if (name == QStringLiteral("afterReady")) {
        *event = ExtensionHookEvent::AfterReady;
        return true;
    }
    if (name == QStringLiteral("beforeStop")) {
        *event = ExtensionHookEvent::BeforeStop;
        return true;
    }
    return false;
}

QJsonObject ExtensionCatalog::toJson() const
{
    QJsonArray extensionValues;
    for (const ExtensionDescriptor& item : extensions) {
        extensionValues.append(QJsonObject{
            {QStringLiteral("id"), item.id},
            {QStringLiteral("assembly"), item.assembly},
            {QStringLiteral("pageIds"), stringArray(item.pageIds)},
            {QStringLiteral("commandIds"), stringArray(item.commandIds)},
            {QStringLiteral("hookIds"), stringArray(item.hookIds)},
            {QStringLiteral("argumentProviderIds"), stringArray(item.argumentProviderIds)},
            {QStringLiteral("serviceIds"), stringArray(item.serviceIds)},
        });
    }

    QJsonArray pageValues;
    for (const ExtensionPage& item : pages) {
        pageValues.append(QJsonObject{
            {QStringLiteral("id"), item.id},
            {QStringLiteral("title"), item.title},
            {QStringLiteral("description"), item.description},
            {QStringLiteral("extensionId"), item.extensionId},
        });
    }

    QJsonArray commandValues;
    for (const ExtensionCommand& item : commands) {
        commandValues.append(QJsonObject{
            {QStringLiteral("id"), item.id},
            {QStringLiteral("pageId"), item.pageId},
            {QStringLiteral("title"), item.title},
            {QStringLiteral("extensionId"), item.extensionId},
        });
    }

    QJsonArray hookValues;
    for (const ExtensionHook& item : hooks) {
        hookValues.append(QJsonObject{
            {QStringLiteral("id"), item.id},
            {QStringLiteral("event"), extensionHookEventName(item.event)},
            {QStringLiteral("extensionId"), item.extensionId},
        });
    }

    QJsonArray providerValues;
    for (const ExtensionArgumentProvider& item : argumentProviders) {
        providerValues.append(QJsonObject{
            {QStringLiteral("id"), item.id},
            {QStringLiteral("extensionId"), item.extensionId},
        });
    }

    QJsonArray serviceValues;
    for (const ExtensionService& item : services) {
        serviceValues.append(QJsonObject{
            {QStringLiteral("id"), item.id},
            {QStringLiteral("extensionId"), item.extensionId},
            {QStringLiteral("serialized"), item.serialized},
            {QStringLiteral("value"), item.value},
            {QStringLiteral("error"), item.error.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(item.error)},
        });
    }

    QJsonArray serviceErrorValues;
    for (const ExtensionServiceError& item : serviceErrors) {
        serviceErrorValues.append(QJsonObject{
            {QStringLiteral("serviceId"), item.serviceId},
            {QStringLiteral("extensionId"), item.extensionId},
            {QStringLiteral("error"), item.error},
        });
    }

    QJsonArray failureValues;
    for (const ExtensionFailure& item : failures) {
        failureValues.append(QJsonObject{
            {QStringLiteral("file"), item.file},
            {QStringLiteral("extensionId"), item.extensionId.isEmpty() ? QJsonValue(QJsonValue::Null)
                                                                      : QJsonValue(item.extensionId)},
            {QStringLiteral("code"), item.code},
            {QStringLiteral("error"), item.error},
        });
    }

    return QJsonObject{
        {QStringLiteral("protocol"), protocol},
        {QStringLiteral("hostPid"), static_cast<double>(hostPid)},
        {QStringLiteral("extensions"), extensionValues},
        {QStringLiteral("pages"), pageValues},
        {QStringLiteral("commands"), commandValues},
        {QStringLiteral("hooks"), hookValues},
        {QStringLiteral("argumentProviders"), providerValues},
        {QStringLiteral("services"), serviceValues},
        {QStringLiteral("serviceErrors"), serviceErrorValues},
        {QStringLiteral("failures"), failureValues},
    };
}

bool ExtensionCatalog::fromJson(const QJsonObject& json, ExtensionCatalog* catalog, QString* error)
{
    if (catalog == nullptr)
        return false;
    ExtensionCatalog parsed;
    parsed.protocol = json.value(QStringLiteral("protocol")).toString();
    if (parsed.protocol != QString::fromLatin1(kExtensionProtocol)) {
        if (error != nullptr)
            *error = QStringLiteral("扩展目录协议版本无效。");
        return false;
    }
    if (!json.value(QStringLiteral("hostPid")).isDouble()) {
        if (error != nullptr)
            *error = QStringLiteral("扩展目录 hostPid 无效。");
        return false;
    }
    parsed.hostPid = static_cast<qint64>(json.value(QStringLiteral("hostPid")).toDouble());

    auto arrayOrError = [&](const QString& key, QJsonArray* out) {
        const QJsonValue value = json.value(key);
        if (!value.isArray()) {
            if (error != nullptr)
                *error = QStringLiteral("扩展目录 %1 必须是数组。").arg(key);
            return false;
        }
        *out = value.toArray();
        return true;
    };

    QJsonArray extensionValues;
    QJsonArray pageValues;
    QJsonArray commandValues;
    QJsonArray hookValues;
    QJsonArray providerValues;
    QJsonArray serviceValues;
    QJsonArray serviceErrorValues;
    QJsonArray failureValues;
    if (!arrayOrError(QStringLiteral("extensions"), &extensionValues)
        || !arrayOrError(QStringLiteral("pages"), &pageValues)
        || !arrayOrError(QStringLiteral("commands"), &commandValues)
        || !arrayOrError(QStringLiteral("hooks"), &hookValues)
        || !arrayOrError(QStringLiteral("argumentProviders"), &providerValues)
        || !arrayOrError(QStringLiteral("services"), &serviceValues)
        || !arrayOrError(QStringLiteral("serviceErrors"), &serviceErrorValues)
        || !arrayOrError(QStringLiteral("failures"), &failureValues)) {
        return false;
    }

    for (const QJsonValue& value : extensionValues) {
        const QJsonObject item = value.toObject();
        ExtensionDescriptor descriptor;
        if (!readRequiredString(item, QStringLiteral("id"), &descriptor.id, error, QStringLiteral("扩展 ID "))
            || !readRequiredString(item, QStringLiteral("assembly"), &descriptor.assembly, error,
                QStringLiteral("扩展程序集 "))) {
            return false;
        }
        descriptor.pageIds = jsonStringList(item.value(QStringLiteral("pageIds")),
            QStringLiteral("扩展 pageIds"), error);
        descriptor.commandIds = jsonStringList(item.value(QStringLiteral("commandIds")),
            QStringLiteral("扩展 commandIds"), error);
        descriptor.hookIds = jsonStringList(item.value(QStringLiteral("hookIds")),
            QStringLiteral("扩展 hookIds"), error);
        descriptor.argumentProviderIds = jsonStringList(item.value(QStringLiteral("argumentProviderIds")),
            QStringLiteral("扩展 argumentProviderIds"), error);
        descriptor.serviceIds = jsonStringList(item.value(QStringLiteral("serviceIds")),
            QStringLiteral("扩展 serviceIds"), error);
        if (error != nullptr && !error->isEmpty())
            return false;
        parsed.extensions.append(descriptor);
    }

    for (const QJsonValue& value : pageValues) {
        const QJsonObject item = value.toObject();
        ExtensionPage page;
        if (!readRequiredString(item, QStringLiteral("id"), &page.id, error, QStringLiteral("页面 ID "))
            || !readRequiredString(item, QStringLiteral("title"), &page.title, error, QStringLiteral("页面标题 "))
            || !readRequiredString(item, QStringLiteral("extensionId"), &page.extensionId, error,
                QStringLiteral("页面扩展 ID "))) {
            return false;
        }
        page.description = item.value(QStringLiteral("description")).toString();
        parsed.pages.append(page);
    }

    for (const QJsonValue& value : commandValues) {
        const QJsonObject item = value.toObject();
        ExtensionCommand command;
        if (!readRequiredString(item, QStringLiteral("id"), &command.id, error, QStringLiteral("命令 ID "))
            || !readRequiredString(item, QStringLiteral("pageId"), &command.pageId, error,
                QStringLiteral("命令页面 ID "))
            || !readRequiredString(item, QStringLiteral("title"), &command.title, error,
                QStringLiteral("命令标题 "))
            || !readRequiredString(item, QStringLiteral("extensionId"), &command.extensionId, error,
                QStringLiteral("命令扩展 ID "))) {
            return false;
        }
        parsed.commands.append(command);
    }

    for (const QJsonValue& value : hookValues) {
        const QJsonObject item = value.toObject();
        ExtensionHook hook;
        const QString eventValue = item.value(QStringLiteral("event")).toString();
        if (!readRequiredString(item, QStringLiteral("id"), &hook.id, error, QStringLiteral("钩子 ID "))
            || !readRequiredString(item, QStringLiteral("extensionId"), &hook.extensionId, error,
                QStringLiteral("钩子扩展 ID "))
            || !parseExtensionHookEvent(eventValue, &hook.event)) {
            if (error != nullptr && error->isEmpty())
                *error = QStringLiteral("钩子事件无效。");
            return false;
        }
        parsed.hooks.append(hook);
    }

    for (const QJsonValue& value : providerValues) {
        const QJsonObject item = value.toObject();
        ExtensionArgumentProvider provider;
        if (!readRequiredString(item, QStringLiteral("id"), &provider.id, error,
                QStringLiteral("参数提供器 ID "))
            || !readRequiredString(item, QStringLiteral("extensionId"), &provider.extensionId, error,
                QStringLiteral("参数提供器扩展 ID "))) {
            return false;
        }
        parsed.argumentProviders.append(provider);
    }

    for (const QJsonValue& value : serviceValues) {
        const QJsonObject item = value.toObject();
        ExtensionService service;
        if (!readRequiredString(item, QStringLiteral("id"), &service.id, error, QStringLiteral("服务 ID "))
            || !readRequiredString(item, QStringLiteral("extensionId"), &service.extensionId, error,
                QStringLiteral("服务扩展 ID "))) {
            return false;
        }
        service.serialized = item.value(QStringLiteral("serialized")).toBool(false);
        service.value = item.value(QStringLiteral("value"));
        service.error = item.value(QStringLiteral("error")).toString();
        parsed.services.append(service);
    }

    for (const QJsonValue& value : serviceErrorValues) {
        const QJsonObject item = value.toObject();
        ExtensionServiceError serviceError;
        serviceError.serviceId = item.value(QStringLiteral("serviceId")).toString();
        serviceError.extensionId = item.value(QStringLiteral("extensionId")).toString();
        serviceError.error = item.value(QStringLiteral("error")).toString();
        if (serviceError.serviceId.isEmpty()) {
            if (error != nullptr)
                *error = QStringLiteral("服务错误缺少 serviceId。");
            return false;
        }
        parsed.serviceErrors.append(serviceError);
    }

    for (const QJsonValue& value : failureValues) {
        const QJsonObject item = value.toObject();
        ExtensionFailure failure;
        failure.file = item.value(QStringLiteral("file")).toString();
        failure.extensionId = item.value(QStringLiteral("extensionId")).toString();
        failure.code = item.value(QStringLiteral("code")).toString();
        failure.error = item.value(QStringLiteral("error")).toString();
        if (failure.file.isEmpty()) {
            if (error != nullptr)
                *error = QStringLiteral("扩展失败记录缺少文件。");
            return false;
        }
        parsed.failures.append(failure);
    }

    *catalog = std::move(parsed);
    return true;
}

struct ExtensionManager::Impl {
    struct PendingRequest {
        QString id;
        QJsonObject request;
    };

    struct ActiveRequest {
        PendingRequest pending;
        bool cancelRequested = false;
        bool timedOut = false;
        QStringList logs;
    };

    Impl(ExtensionManager* owner, ExtensionHostOptions value);
    ~Impl();

    bool start(QString* error);
    bool restart(QString* error);
    void stop(bool notify);
    QJsonObject dispatch(QJsonObject request, std::atomic_bool* cancel);
    QString request(QJsonObject request);
    void cancel(const QString& requestId);
    bool running() const;
    QString state() const;
    QString lastError() const;
    qint64 hostPid() const;
    ExtensionCatalog catalog() const;
    QJsonObject catalogJson() const;

private:
    bool prepareConfiguration(QString* error);
    bool discoverAssemblies(QStringList* assemblies, QString* error);
    bool createTemporaryDirectory(QString* error);
    void removeTemporaryDirectory();
    bool launchHost();
    void pump();
    QString prepareRequest(QJsonObject* request);
    QString submitPrepared(QJsonObject request);
    bool writeFrame(const QJsonObject& frame, QString* error);
    void writeCancelNotification(const QString& requestId);
    void onProcessStarted();
    void onProcessFinished(int exitCode, QProcess::ExitStatus status);
    void onProcessError(QProcess::ProcessError error);
    void onStdout();
    void onStderr();
    bool handleFrame(const QJsonObject& frame);
    void handleEvent(const QJsonObject& event);
    void handleStartupResponse(const QJsonObject& response);
    void handleActiveResponse(const QJsonObject& response);
    void onRequestTimeout();
    void onCancelGraceExpired();
    void onKillFallback();
    void beginKill(const QString& reason);
    void finishActive(const QJsonObject& response, bool pumpAfter = true);
    void finishActiveFailure(const QString& code, const QString& error, bool pumpAfter = true);
    void failQueue(const std::deque<PendingRequest>& requests, const QString& code, const QString& error);
    void failAllQueue(const QString& code, const QString& error);
    void emitImmediateFailure(const QString& requestId, const QString& code, const QString& error);
    void failStartup(const QString& code, const QString& error);
    void protocolFailure(const QString& error);
    void emitEvent(QJsonObject event);
    void setState(const QString& state);
    void setLastError(const QString& error);
    void clearCatalog();
    void cleanupProcessResources();
    int timerLimit(std::chrono::milliseconds value) const;

    ExtensionManager* owner_ = nullptr;
    ExtensionHostOptions options_;
    QProcess process_;
    QString configurationError_;
    QString hostPath_;
    QString extensionsRoot_;
    QString dataRoot_;
    QString temporaryRoot_;
    QString temporaryDirectory_;
    QStringList allowedAssemblies_;
    QStringList launchAssemblies_;
    QString state_ = QStringLiteral("stopped");
    QString lastError_;
    qint64 hostPid_ = 0;
    bool allowLaunch_ = false;
    bool startupActive_ = false;
    bool startupFailed_ = false;
    bool killing_ = false;
    bool stopping_ = false;
    bool destroying_ = false;
    bool lastRunningState_ = false;
    QString startupRequestId_ = QStringLiteral("__host_start__");
    QString killReason_;
    std::optional<ActiveRequest> active_;
    std::deque<PendingRequest> queue_;
    QByteArray stdoutBuffer_;
    QByteArray stderrLine_;
    QByteArray stderrTail_;
    QTimer requestTimer_;
    QTimer cancelGraceTimer_;
    QTimer startupTimer_;
    QTimer killFallbackTimer_;
    ExtensionCatalog catalog_;
    QJsonObject catalogJson_;
#if defined(Q_OS_WIN)
    std::optional<HostJob> hostJob_;
#endif
};

ExtensionManager::Impl::Impl(ExtensionManager* owner, ExtensionHostOptions value)
    : owner_(owner),
      options_(std::move(value)),
      allowLaunch_(options_.lazyRestart)
{
    catalog_.protocol = QString::fromLatin1(kExtensionProtocol);
    catalogJson_ = catalog_.toJson();

    process_.setProcessChannelMode(QProcess::SeparateChannels);
    process_.setInputChannelMode(QProcess::ManagedInputChannel);
    QObject::connect(&process_, &QProcess::started, owner_, [this] { onProcessStarted(); });
    QObject::connect(&process_, &QProcess::finished, owner_,
        [this](int exitCode, QProcess::ExitStatus status) { onProcessFinished(exitCode, status); });
    QObject::connect(&process_, &QProcess::errorOccurred, owner_,
        [this](QProcess::ProcessError error) { onProcessError(error); });
    QObject::connect(&process_, &QProcess::readyReadStandardOutput, owner_, [this] { onStdout(); });
    QObject::connect(&process_, &QProcess::readyReadStandardError, owner_, [this] { onStderr(); });

    requestTimer_.setSingleShot(true);
    cancelGraceTimer_.setSingleShot(true);
    startupTimer_.setSingleShot(true);
    killFallbackTimer_.setSingleShot(true);
    QObject::connect(&requestTimer_, &QTimer::timeout, owner_, [this] { onRequestTimeout(); });
    QObject::connect(&cancelGraceTimer_, &QTimer::timeout, owner_, [this] { onCancelGraceExpired(); });
    QObject::connect(&startupTimer_, &QTimer::timeout, owner_, [this] {
        failStartup(QStringLiteral("host_start_failed"), QStringLiteral("扩展宿主启动握手超时。"));
    });
    QObject::connect(&killFallbackTimer_, &QTimer::timeout, owner_, [this] { onKillFallback(); });

    QString error;
    if (!prepareConfiguration(&error)) {
        configurationError_ = error;
        lastError_ = error;
    }
}

ExtensionManager::Impl::~Impl()
{
    destroying_ = true;
    stop(false);
}

int ExtensionManager::Impl::timerLimit(std::chrono::milliseconds value) const
{
    const qint64 count = value.count();
    if (count <= 0)
        return 0;
    return static_cast<int>(std::min<qint64>(count, std::numeric_limits<int>::max()));
}

bool ExtensionManager::Impl::prepareConfiguration(QString* error)
{
    auto resolveDirectory = [&](const QString& path, const QString& label, QString* output) {
        if (path.trimmed().isEmpty() || !QDir::isAbsolutePath(path)) {
            *error = label + QStringLiteral("必须是绝对路径。");
            return false;
        }
        const QFileInfo info(path);
        if (!info.exists() || !info.isDir()) {
            *error = label + QStringLiteral("不存在或不是目录。");
            return false;
        }
        const QString canonical = info.canonicalFilePath();
        if (canonical.isEmpty()) {
            *error = label + QStringLiteral("无法解析为规范路径。");
            return false;
        }
        *output = canonical;
        return true;
    };

    if (options_.executablePath.trimmed().isEmpty() || !QDir::isAbsolutePath(options_.executablePath)) {
        *error = QStringLiteral("扩展宿主可执行文件必须是绝对路径。");
        return false;
    }
    const QFileInfo hostInfo(options_.executablePath);
    if (!hostInfo.exists() || !hostInfo.isFile()) {
        *error = QStringLiteral("扩展宿主可执行文件不存在。");
        return false;
    }
    hostPath_ = hostInfo.canonicalFilePath();
    if (hostPath_.isEmpty()) {
        *error = QStringLiteral("无法解析扩展宿主可执行文件。");
        return false;
    }

    if (!resolveDirectory(options_.extensionsRoot, QStringLiteral("扩展目录"), &extensionsRoot_)
        || !resolveDirectory(options_.dataRoot, QStringLiteral("数据目录"), &dataRoot_)) {
        return false;
    }

    const QString temporaryRoot = options_.temporaryRoot.trimmed().isEmpty() ? QDir::tempPath()
                                                                            : options_.temporaryRoot;
    if (!resolveDirectory(temporaryRoot, QStringLiteral("临时目录"), &temporaryRoot_))
        return false;

    if (pathIsInside(hostPath_, extensionsRoot_)) {
        *error = QStringLiteral("扩展宿主可执行文件不能放在扩展目录内。");
        return false;
    }
    if (options_.maxFrameBytes < kMinFrameBytes || options_.maxFrameBytes > kMaxFrameBytes) {
        *error = QStringLiteral("maxFrameBytes 超出允许范围。");
        return false;
    }
    if (options_.maxAssemblies < 1 || options_.maxAssemblies > 512) {
        *error = QStringLiteral("maxAssemblies 超出允许范围。");
        return false;
    }
    if (options_.startupTimeout.count() <= 0 || options_.requestTimeout.count() <= 0
        || options_.cancelGrace.count() < 0) {
        *error = QStringLiteral("扩展宿主超时参数无效。");
        return false;
    }

    QStringList allowed;
    for (const QString& value : options_.allowedAssemblies) {
        const QString name = value.trimmed();
        if (name.isEmpty() || name.contains(u'/') || name.contains(u'\\')
            || !name.endsWith(QStringLiteral(".dll"), Qt::CaseInsensitive)
            || QFileInfo(name).fileName() != name) {
            *error = QStringLiteral("allowedAssemblies 只能包含 .dll 文件名。");
            return false;
        }
        if (allowed.contains(name, Qt::CaseInsensitive)) {
            *error = QStringLiteral("allowedAssemblies 包含重复项。");
            return false;
        }
        allowed.append(name);
    }
    allowedAssemblies_ = allowed;
    return true;
}

bool ExtensionManager::Impl::discoverAssemblies(QStringList* assemblies, QString* error)
{
    const QFileInfo rootInfo(extensionsRoot_);
    const QString currentRoot = rootInfo.canonicalFilePath();
    if (currentRoot.isEmpty() || !samePath(currentRoot, extensionsRoot_)) {
        *error = QStringLiteral("扩展目录在启动期间发生变化。");
        return false;
    }

    QDir directory(extensionsRoot_);
    if (!directory.exists()) {
        *error = QStringLiteral("扩展目录不存在。");
        return false;
    }

    QStringList result;
    const QFileInfoList entries = directory.entryInfoList(
        QDir::Files | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo& info : entries) {
        if (!info.fileName().endsWith(QStringLiteral(".dll"), Qt::CaseInsensitive))
            continue;

        bool reparsePoint = info.isSymLink();
#if defined(Q_OS_WIN)
        const DWORD attributes = GetFileAttributesW(
            reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(info.absoluteFilePath()).utf16()));
        if (attributes != INVALID_FILE_ATTRIBUTES
            && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            reparsePoint = true;
        }
#endif
        if (reparsePoint) {
            *error = QStringLiteral("扩展程序集不能是符号链接或重解析点：") + info.fileName();
            return false;
        }

        const QString canonical = info.canonicalFilePath();
        if (canonical.isEmpty() || !samePath(QFileInfo(canonical).absolutePath(), extensionsRoot_)) {
            *error = QStringLiteral("扩展程序集必须直接位于认可的扩展目录。");
            return false;
        }
        if (!allowedAssemblies_.isEmpty()
            && !allowedAssemblies_.contains(info.fileName(), Qt::CaseInsensitive)) {
            continue;
        }
        if (!result.contains(QDir::toNativeSeparators(canonical), Qt::CaseInsensitive))
            result.append(QDir::toNativeSeparators(canonical));
    }

    result.sort(Qt::CaseInsensitive);
    if (result.size() > options_.maxAssemblies) {
        *error = QStringLiteral("扩展程序集数量超过上限。");
        return false;
    }
    *assemblies = result;
    return true;
}

bool ExtensionManager::Impl::createTemporaryDirectory(QString* error)
{
    removeTemporaryDirectory();
    const QString name = QStringLiteral("cj-extension-host-%1")
                             .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QDir root(temporaryRoot_);
    if (!root.mkpath(name)) {
        *error = QStringLiteral("无法创建扩展宿主隔离临时目录。");
        return false;
    }
    const QString created = root.filePath(name);
    const QString canonical = QFileInfo(created).canonicalFilePath();
    if (canonical.isEmpty() || !pathIsInside(canonical, temporaryRoot_)) {
        *error = QStringLiteral("扩展宿主临时目录解析失败。");
        return false;
    }
    temporaryDirectory_ = canonical;
    return true;
}

void ExtensionManager::Impl::removeTemporaryDirectory()
{
    if (temporaryDirectory_.isEmpty())
        return;
    if (pathIsInside(temporaryDirectory_, temporaryRoot_)) {
        QDir directory(temporaryDirectory_);
        if (directory.exists())
            directory.removeRecursively();
    }
    temporaryDirectory_.clear();
}

bool ExtensionManager::Impl::launchHost()
{
    if (state_ != QStringLiteral("stopped"))
        return false;

    if (!configurationError_.isEmpty()) {
        setLastError(configurationError_);
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("host.failed")},
            {QStringLiteral("code"), QStringLiteral("host_start_failed")},
            {QStringLiteral("error"), configurationError_},
        });
        failAllQueue(QStringLiteral("host_start_failed"), configurationError_);
        return false;
    }

    QString error;
    QStringList assemblies;
    if (!discoverAssemblies(&assemblies, &error) || !createTemporaryDirectory(&error)) {
        removeTemporaryDirectory();
        setLastError(error);
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("host.failed")},
            {QStringLiteral("code"), QStringLiteral("host_start_failed")},
            {QStringLiteral("error"), error},
        });
        failAllQueue(QStringLiteral("host_start_failed"), error);
        return false;
    }

#if defined(Q_OS_WIN)
    hostJob_.emplace();
    if (!hostJob_->prepare(&error)) {
        hostJob_.reset();
        removeTemporaryDirectory();
        setLastError(error);
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("host.failed")},
            {QStringLiteral("code"), QStringLiteral("host_start_failed")},
            {QStringLiteral("error"), error},
        });
        failAllQueue(QStringLiteral("host_start_failed"), error);
        return false;
    }
#endif

    launchAssemblies_ = assemblies;
    startupFailed_ = false;
    killing_ = false;
    killReason_.clear();
    stdoutBuffer_.clear();
    stderrLine_.clear();
    stderrTail_.clear();

    QProcessEnvironment environment;
    const QStringList allowedVariables{
        QStringLiteral("SystemRoot"),
        QStringLiteral("WINDIR"),
        QStringLiteral("COMSPEC"),
        QStringLiteral("PATHEXT"),
        QStringLiteral("PATH"),
        QStringLiteral("DOTNET_ROOT"),
        QStringLiteral("DOTNET_ROOT_X64"),
    };
    for (const QString& name : allowedVariables) {
        const QByteArray key = name.toUtf8();
        if (qEnvironmentVariableIsSet(key.constData()))
            environment.insert(name, qEnvironmentVariable(key.constData()));
    }
    environment.insert(QStringLiteral("TEMP"), QDir::toNativeSeparators(temporaryDirectory_));
    environment.insert(QStringLiteral("TMP"), QDir::toNativeSeparators(temporaryDirectory_));

    if (process_.state() != QProcess::NotRunning)
        return false;
    process_.setProgram(hostPath_);
    process_.setArguments({});
    process_.setWorkingDirectory(QFileInfo(hostPath_).absolutePath());
    process_.setProcessEnvironment(environment);
#if defined(Q_OS_WIN)
    process_.setCreateProcessArgumentsModifier([this](QProcess::CreateProcessArguments* arguments) {
        if (hostJob_)
            hostJob_->modify(arguments);
    });
#endif

    allowLaunch_ = false;
    setState(QStringLiteral("starting"));
    process_.start();
    return true;
}

void ExtensionManager::Impl::pump()
{
    if (state_ == QStringLiteral("ready") && !active_ && !queue_.empty()) {
        ActiveRequest request;
        request.pending = std::move(queue_.front());
        queue_.pop_front();
        active_ = std::move(request);

        QString error;
        if (!writeFrame(active_->pending.request, &error)) {
            finishActiveFailure(QStringLiteral("protocol_error"),
                QStringLiteral("无法写入扩展宿主请求：") + error, false);
            beginKill(QStringLiteral("protocol_error"));
            failAllQueue(QStringLiteral("host_terminated"), QStringLiteral("扩展宿主请求写入失败。"));
            return;
        }
        requestTimer_.start(timerLimit(options_.requestTimeout));
        return;
    }

    if (state_ == QStringLiteral("stopped") && !queue_.empty()) {
        if (allowLaunch_) {
            launchHost();
        } else {
            failAllQueue(QStringLiteral("host_not_running"), QStringLiteral("扩展宿主未运行。"));
        }
    }
}

QString ExtensionManager::Impl::prepareRequest(QJsonObject* request)
{
    const QJsonValue currentValue = request->value(QStringLiteral("id"));
    QString id = currentValue.isString() ? currentValue.toString().trimmed() : QString();
    bool inUse = false;
    if (active_ && active_->pending.id == id)
        inUse = true;
    for (const PendingRequest& item : queue_) {
        if (item.id == id)
            inUse = true;
    }
    if (startupActive_ && startupRequestId_ == id)
        inUse = true;
    if (id.isEmpty() || id.size() > kMaxRequestIdLength || inUse) {
        do {
            id = QStringLiteral("ext-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        } while ((active_ && active_->pending.id == id)
            || std::any_of(queue_.begin(), queue_.end(),
                [&](const PendingRequest& item) { return item.id == id; }));
    }
    request->insert(QStringLiteral("id"), id);
    if (!request->contains(QStringLiteral("protocol")))
        request->insert(QStringLiteral("protocol"), QString::fromLatin1(kExtensionProtocol));
    return id;
}

QString ExtensionManager::Impl::request(QJsonObject requestObject)
{
    prepareRequest(&requestObject);
    return submitPrepared(std::move(requestObject));
}

QString ExtensionManager::Impl::submitPrepared(QJsonObject requestObject)
{
    const QString id = requestObject.value(QStringLiteral("id")).toString();
    if (!requestObject.contains(QStringLiteral("protocol")))
        requestObject.insert(QStringLiteral("protocol"), QString::fromLatin1(kExtensionProtocol));

    const QByteArray frame = QJsonDocument(requestObject).toJson(QJsonDocument::Compact);
    if (frame.size() > options_.maxFrameBytes) {
        emitImmediateFailure(id, QStringLiteral("frame_too_large"),
            QStringLiteral("扩展宿主请求超过帧大小上限。"));
        return id;
    }
    if (state_ == QStringLiteral("stopping")) {
        emitImmediateFailure(id, QStringLiteral("host_stopped"), QStringLiteral("扩展宿主正在停止。"));
        return id;
    }
    if (state_ == QStringLiteral("stopped") && !allowLaunch_) {
        emitImmediateFailure(id, QStringLiteral("host_not_running"), QStringLiteral("扩展宿主未运行。"));
        return id;
    }

    queue_.push_back(PendingRequest{id, std::move(requestObject)});
    pump();
    return id;
}

bool ExtensionManager::Impl::writeFrame(const QJsonObject& frame, QString* error)
{
    QByteArray bytes = QJsonDocument(frame).toJson(QJsonDocument::Compact);
    if (bytes.isEmpty()) {
        *error = QStringLiteral("JSON 序列化失败。");
        return false;
    }
    if (bytes.size() > options_.maxFrameBytes) {
        *error = QStringLiteral("帧超过配置的大小上限。");
        return false;
    }
    bytes.append('\n');
    if (process_.state() != QProcess::Running) {
        *error = QStringLiteral("扩展宿主进程未运行。");
        return false;
    }
    const qint64 written = process_.write(bytes);
    if (written != bytes.size()) {
        *error = QStringLiteral("扩展宿主标准输入写入不完整。");
        return false;
    }
    return true;
}

void ExtensionManager::Impl::writeCancelNotification(const QString& requestId)
{
    QString error;
    if (!writeFrame(QJsonObject{
            {QStringLiteral("protocol"), QString::fromLatin1(kExtensionProtocol)},
            {QStringLiteral("type"), QStringLiteral("cancel")},
            {QStringLiteral("id"), requestId},
        },
            &error)) {
        protocolFailure(QStringLiteral("无法发送扩展取消通知：") + error);
    }
}

void ExtensionManager::Impl::onProcessStarted()
{
    hostPid_ = static_cast<qint64>(process_.processId());
    emit owner_->runningChanged();
    emitEvent(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("host.starting")},
        {QStringLiteral("pid"), static_cast<double>(hostPid_)},
        {QStringLiteral("extensionsRoot"), extensionsRoot_},
    });

    startupActive_ = true;
    startupTimer_.start(timerLimit(options_.startupTimeout));
    QJsonObject request{
        {QStringLiteral("protocol"), QString::fromLatin1(kExtensionProtocol)},
        {QStringLiteral("id"), startupRequestId_},
        {QStringLiteral("op"), QStringLiteral("host.start")},
        {QStringLiteral("extensionsRoot"), extensionsRoot_},
        {QStringLiteral("dataRoot"), dataRoot_},
        {QStringLiteral("assemblies"), stringArray(launchAssemblies_)},
        {QStringLiteral("maxFrameBytes"), options_.maxFrameBytes},
        {QStringLiteral("maxAssemblies"), options_.maxAssemblies},
    };
    QString error;
    if (!writeFrame(request, &error))
        failStartup(QStringLiteral("host_start_failed"), QStringLiteral("无法发送宿主启动请求：") + error);
}

void ExtensionManager::Impl::onStderr()
{
    const QByteArray chunk = process_.readAllStandardError();
    if (chunk.isEmpty())
        return;
    stderrTail_.append(chunk);
    if (stderrTail_.size() > kMaxStderrTail)
        stderrTail_ = stderrTail_.right(kMaxStderrTail);
    stderrLine_.append(chunk);
    if (stderrLine_.size() > 64 * 1024)
        stderrLine_ = stderrLine_.right(64 * 1024);

    int emitted = 0;
    while (emitted < 32) {
        const qsizetype newline = stderrLine_.indexOf('\n');
        if (newline < 0)
            break;
        QByteArray line = stderrLine_.left(newline);
        stderrLine_.remove(0, newline + 1);
        if (line.endsWith('\r'))
            line.chop(1);
        if (line.size() > 4096)
            line = line.left(4096);
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("host.stderr")},
            {QStringLiteral("line"), QString::fromUtf8(line)},
        });
        ++emitted;
    }
}

void ExtensionManager::Impl::onStdout()
{
    stdoutBuffer_.append(process_.readAllStandardOutput());
    while (true) {
        const qsizetype newline = stdoutBuffer_.indexOf('\n');
        if (newline < 0)
            break;
        QByteArray line = stdoutBuffer_.left(newline);
        stdoutBuffer_.remove(0, newline + 1);
        if (line.endsWith('\r'))
            line.chop(1);
        if (line.trimmed().isEmpty())
            continue;
        if (line.size() > options_.maxFrameBytes) {
            protocolFailure(QStringLiteral("扩展宿主响应超过帧大小上限。"));
            return;
        }

        QJsonParseError parseError{};
        const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            protocolFailure(QStringLiteral("扩展宿主输出不是有效 JSON 对象：") + parseError.errorString());
            return;
        }
        if (!handleFrame(document.object()))
            return;
        if (state_ == QStringLiteral("killing") || state_ == QStringLiteral("stopped"))
            return;
    }

    if (stdoutBuffer_.size() > options_.maxFrameBytes) {
        stdoutBuffer_.clear();
        protocolFailure(QStringLiteral("扩展宿主响应在帧结束前超过大小上限。"));
    }
}

bool ExtensionManager::Impl::handleFrame(const QJsonObject& frame)
{
    if (frame.value(QStringLiteral("protocol")).toString() != QString::fromLatin1(kExtensionProtocol)) {
        protocolFailure(QStringLiteral("扩展宿主响应协议版本无效。"));
        return false;
    }

    const QString type = frame.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("event")) {
        const QJsonValue eventValue = frame.value(QStringLiteral("event"));
        if (!eventValue.isObject()) {
            protocolFailure(QStringLiteral("扩展宿主事件帧缺少 event 对象。"));
            return false;
        }
        handleEvent(eventValue.toObject());
        return true;
    }

    const QString id = frame.value(QStringLiteral("id")).toString();
    if (id.isEmpty() || !frame.value(QStringLiteral("ok")).isBool()) {
        protocolFailure(QStringLiteral("扩展宿主响应缺少 id 或 ok。"));
        return false;
    }
    if (startupActive_ && id == startupRequestId_) {
        handleStartupResponse(frame);
        return state_ != QStringLiteral("stopped");
    }
    if (active_ && id == active_->pending.id) {
        handleActiveResponse(frame);
        return true;
    }

    protocolFailure(QStringLiteral("收到无法匹配的扩展宿主响应：") + id);
    return false;
}

void ExtensionManager::Impl::handleEvent(const QJsonObject& event)
{
    const QString eventType = event.value(QStringLiteral("type")).toString();
    const QString requestId = event.value(QStringLiteral("requestId")).toString();
    if (eventType == QStringLiteral("extension.log") && active_ && requestId == active_->pending.id) {
        const QString message = event.value(QStringLiteral("message")).toString();
        active_->logs.append(message);
    }
    emitEvent(event);
}

void ExtensionManager::Impl::handleStartupResponse(const QJsonObject& response)
{
    startupTimer_.stop();
    startupActive_ = false;
    if (!response.value(QStringLiteral("ok")).toBool(false)) {
        const QString code = response.value(QStringLiteral("code")).toString(QStringLiteral("host_start_failed"));
        const QString error = response.value(QStringLiteral("error")).toString(
            QStringLiteral("扩展宿主启动失败。"));
        failStartup(code, error);
        return;
    }

    QJsonObject result = response.value(QStringLiteral("result")).toObject();
    ExtensionCatalog parsed;
    QString error;
    if (result.isEmpty() || !ExtensionCatalog::fromJson(result, &parsed, &error)) {
        failStartup(QStringLiteral("protocol_error"),
            QStringLiteral("扩展宿主目录响应无效：") + error);
        return;
    }

    catalog_ = std::move(parsed);
    catalogJson_ = catalog_.toJson();
    hostPid_ = catalog_.hostPid;
    allowLaunch_ = options_.lazyRestart;
    emit owner_->catalogChanged();
    setState(QStringLiteral("ready"));
    emitEvent(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("host.ready")},
        {QStringLiteral("pid"), static_cast<double>(hostPid_)},
        {QStringLiteral("extensions"), static_cast<int>(catalog_.extensions.size())},
        {QStringLiteral("commands"), static_cast<int>(catalog_.commands.size())},
        {QStringLiteral("failures"), static_cast<int>(catalog_.failures.size())},
    });
    pump();
}

void ExtensionManager::Impl::handleActiveResponse(const QJsonObject& response)
{
    if (!active_)
        return;
    if (!response.value(QStringLiteral("ok")).toBool(false)
        && (!response.value(QStringLiteral("code")).isString()
            || response.value(QStringLiteral("code")).toString().isEmpty())) {
        protocolFailure(QStringLiteral("扩展宿主失败响应缺少错误码。"));
        return;
    }

    QJsonObject effective = response;
    if (active_->timedOut) {
        effective = failureResponse(active_->pending.id, QStringLiteral("request_timeout"),
            QStringLiteral("扩展请求超时，已终止未响应的扩展宿主进程。"));
    } else if (active_->cancelRequested) {
        effective = failureResponse(active_->pending.id, QStringLiteral("cancelled"),
            QStringLiteral("扩展请求已取消。"));
    }
    finishActive(effective);
}

void ExtensionManager::Impl::finishActive(const QJsonObject& responseValue, bool pumpAfter)
{
    if (!active_)
        return;
    const ActiveRequest current = std::move(*active_);
    active_.reset();
    requestTimer_.stop();
    cancelGraceTimer_.stop();

    QJsonObject response = responseValue;
    if (response.value(QStringLiteral("protocol")).toString().isEmpty())
        response.insert(QStringLiteral("protocol"), QString::fromLatin1(kExtensionProtocol));
    response.insert(QStringLiteral("id"), current.pending.id);
    response.insert(QStringLiteral("logs"), stringArray(current.logs));
    emit owner_->requestFinished(current.pending.id, response);
    if (pumpAfter)
        pump();
}

void ExtensionManager::Impl::finishActiveFailure(
    const QString& code, const QString& error, bool pumpAfter)
{
    if (!active_)
        return;
    const QString id = active_->pending.id;
    finishActive(failureResponse(id, code, error), pumpAfter);
}

void ExtensionManager::Impl::failQueue(
    const std::deque<PendingRequest>& requests, const QString& code, const QString& error)
{
    for (const PendingRequest& item : requests) {
        QJsonObject response = failureResponse(item.id, code, error);
        response.insert(QStringLiteral("logs"), QJsonArray{});
        emit owner_->requestFinished(item.id, response);
    }
}

void ExtensionManager::Impl::failAllQueue(const QString& code, const QString& error)
{
    std::deque<PendingRequest> requests = std::move(queue_);
    queue_.clear();
    failQueue(requests, code, error);
}

void ExtensionManager::Impl::emitImmediateFailure(
    const QString& requestId, const QString& code, const QString& error)
{
    const QJsonObject response = failureResponse(requestId, code, error);
    QTimer::singleShot(0, owner_, [this, requestId, response] {
        emit owner_->requestFinished(requestId, response);
    });
}

void ExtensionManager::Impl::failStartup(const QString& code, const QString& error)
{
    if (state_ == QStringLiteral("stopped") || state_ == QStringLiteral("killing"))
        return;
    startupTimer_.stop();
    startupActive_ = false;
    startupFailed_ = true;
    setLastError(error);
    std::deque<PendingRequest> stranded = std::move(queue_);
    queue_.clear();
    emitEvent(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("host.failed")},
        {QStringLiteral("code"), code},
        {QStringLiteral("error"), error},
    });
    beginKill(QStringLiteral("host_start_failed"));
    failQueue(stranded, code, error);
}

void ExtensionManager::Impl::protocolFailure(const QString& error)
{
    if (state_ == QStringLiteral("stopped") || state_ == QStringLiteral("killing")
        || state_ == QStringLiteral("stopping")) {
        setLastError(error);
        return;
    }
    if (state_ == QStringLiteral("starting") || startupActive_) {
        failStartup(QStringLiteral("protocol_error"), error);
        return;
    }

    setLastError(error);
    std::deque<PendingRequest> stranded = std::move(queue_);
    queue_.clear();
    emitEvent(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("host.failed")},
        {QStringLiteral("code"), QStringLiteral("protocol_error")},
        {QStringLiteral("error"), error},
    });
    finishActiveFailure(QStringLiteral("protocol_error"), error, false);
    beginKill(QStringLiteral("protocol_error"));
    failQueue(stranded, QStringLiteral("host_terminated"), QStringLiteral("扩展宿主协议异常后已终止。"));
}

void ExtensionManager::Impl::onRequestTimeout()
{
    if (!active_ || active_->cancelRequested || active_->timedOut)
        return;
    active_->timedOut = true;
    requestTimer_.stop();
    emitEvent(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("request.timed_out")},
        {QStringLiteral("requestId"), active_->pending.id},
        {QStringLiteral("timeoutMs"), static_cast<double>(options_.requestTimeout.count())},
    });
    writeCancelNotification(active_->pending.id);
    if (state_ != QStringLiteral("ready") || !active_)
        return;
    cancelGraceTimer_.start(timerLimit(options_.cancelGrace));
}

void ExtensionManager::Impl::onCancelGraceExpired()
{
    if (!active_)
        return;
    ActiveRequest expired = std::move(*active_);
    active_.reset();
    requestTimer_.stop();
    cancelGraceTimer_.stop();
    std::deque<PendingRequest> stranded = std::move(queue_);
    queue_.clear();

    const bool timedOut = expired.timedOut;
    const QString reason = timedOut ? QStringLiteral("timeout") : QStringLiteral("cancel");
    beginKill(reason);
    QJsonObject response = timedOut
        ? failureResponse(expired.pending.id, QStringLiteral("request_timeout"),
              QStringLiteral("扩展请求超时，且扩展未在宽限期内响应取消。"))
        : failureResponse(expired.pending.id, QStringLiteral("cancelled"),
              QStringLiteral("扩展请求已取消，且扩展未在宽限期内响应取消。"));
    response.insert(QStringLiteral("logs"), stringArray(expired.logs));
    emit owner_->requestFinished(expired.pending.id, response);
    failQueue(stranded, QStringLiteral("host_terminated"),
        QStringLiteral("扩展宿主因未响应取消而终止，排队请求未执行。"));
}

void ExtensionManager::Impl::onKillFallback()
{
    if (state_ != QStringLiteral("killing"))
        return;
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        killFallbackTimer_.start(1000);
    }
}

void ExtensionManager::Impl::beginKill(const QString& reason)
{
    if (state_ == QStringLiteral("stopped") || state_ == QStringLiteral("killing"))
        return;
    requestTimer_.stop();
    cancelGraceTimer_.stop();
    startupTimer_.stop();
    startupActive_ = false;
    killing_ = true;
    killReason_ = reason;
    const qint64 oldPid = hostPid_;
    setState(QStringLiteral("killing"));
    emitEvent(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("host.terminated")},
        {QStringLiteral("reason"), reason},
        {QStringLiteral("pid"), static_cast<double>(oldPid)},
    });
    clearCatalog();
#if defined(Q_OS_WIN)
    if (hostJob_)
        hostJob_->terminate();
#endif
    if (process_.state() != QProcess::NotRunning)
        process_.kill();
    killFallbackTimer_.start(1000);
    if (killing_ && process_.state() == QProcess::NotRunning) {
        cleanupProcessResources();
        killing_ = false;
        allowLaunch_ = options_.lazyRestart;
        setState(QStringLiteral("stopped"));
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("host.stopped")},
            {QStringLiteral("reason"), reason},
        });
        pump();
    }
}

void ExtensionManager::Impl::cancel(const QString& requestId)
{
    const QString id = requestId.trimmed();
    if (id.isEmpty())
        return;
    if (active_ && active_->pending.id == id) {
        if (active_->cancelRequested || active_->timedOut)
            return;
        active_->cancelRequested = true;
        requestTimer_.stop();
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("request.cancelled")},
            {QStringLiteral("requestId"), id},
        });
        writeCancelNotification(id);
        if (state_ == QStringLiteral("ready") && active_)
            cancelGraceTimer_.start(timerLimit(options_.cancelGrace));
        return;
    }

    for (auto iterator = queue_.begin(); iterator != queue_.end(); ++iterator) {
        if (iterator->id != id)
            continue;
        const PendingRequest pending = *iterator;
        queue_.erase(iterator);
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("request.cancelled")},
            {QStringLiteral("requestId"), id},
        });
        QJsonObject response = failureResponse(id, QStringLiteral("cancelled"),
            QStringLiteral("扩展请求在排队期间取消。"));
        response.insert(QStringLiteral("logs"), QJsonArray{});
        emit owner_->requestFinished(id, response);
        return;
    }
}

void ExtensionManager::Impl::onProcessError(QProcess::ProcessError error)
{
    if (error != QProcess::FailedToStart)
        return;
    if (state_ == QStringLiteral("killing") || state_ == QStringLiteral("stopped")
        || state_ == QStringLiteral("stopping")) {
        return;
    }
    failStartup(QStringLiteral("host_start_failed"),
        QStringLiteral("扩展宿主无法启动：") + process_.errorString());
}

void ExtensionManager::Impl::onProcessFinished(int exitCode, QProcess::ExitStatus status)
{
    if (destroying_ || stopping_)
        return;
    killFallbackTimer_.stop();
    if (state_ == QStringLiteral("stopped"))
        return;

    const bool wasKilling = killing_ || state_ == QStringLiteral("killing");
    const QString reason = killReason_.isEmpty() ? QStringLiteral("exit") : killReason_;
    const QString error = exitDescription(status, exitCode, QString::fromUtf8(stderrTail_));
    std::deque<PendingRequest> stranded;
    // Cancellation already removed the requests queued for the old host.
    // Requests submitted while it was exiting belong to the next host.
    if (!wasKilling || !options_.lazyRestart)
        stranded.swap(queue_);
    std::optional<ActiveRequest> deadActive = std::move(active_);
    active_.reset();

    requestTimer_.stop();
    cancelGraceTimer_.stop();
    startupTimer_.stop();
    startupActive_ = false;
    cleanupProcessResources();
    clearCatalog();
    killing_ = false;
    killReason_.clear();
    allowLaunch_ = options_.lazyRestart;
    setState(QStringLiteral("stopped"));

    if (wasKilling) {
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("host.stopped")},
            {QStringLiteral("reason"), reason},
        });
    } else {
        setLastError(error);
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("host.failed")},
            {QStringLiteral("code"), QStringLiteral("host_exited")},
            {QStringLiteral("error"), error},
            {QStringLiteral("exitCode"), exitCode},
        });
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("host.stopped")},
            {QStringLiteral("reason"), QStringLiteral("exit")},
        });
    }

    if (deadActive) {
        QJsonObject response;
        if (deadActive->timedOut) {
            response = failureResponse(deadActive->pending.id, QStringLiteral("request_timeout"),
                QStringLiteral("扩展请求超时，扩展宿主已退出。"));
        } else if (deadActive->cancelRequested) {
            response = failureResponse(deadActive->pending.id, QStringLiteral("cancelled"),
                QStringLiteral("扩展请求已取消，扩展宿主已退出。"));
        } else {
            response = failureResponse(deadActive->pending.id, QStringLiteral("host_exited"),
                QStringLiteral("扩展宿主在执行请求时退出。") + error);
        }
        response.insert(QStringLiteral("logs"), stringArray(deadActive->logs));
        emit owner_->requestFinished(deadActive->pending.id, response);
    }
    failQueue(stranded, QStringLiteral("host_exited"), QStringLiteral("扩展宿主已退出。") + error);
    pump();
}

void ExtensionManager::Impl::cleanupProcessResources()
{
    killFallbackTimer_.stop();
#if defined(Q_OS_WIN)
    hostJob_.reset();
#endif
    removeTemporaryDirectory();
    stdoutBuffer_.clear();
    stderrLine_.clear();
    stderrTail_.clear();
    hostPid_ = 0;
    if (process_.state() == QProcess::NotRunning)
        process_.close();
}

void ExtensionManager::Impl::stop(bool notify)
{
    if (stopping_)
        return;
    if (state_ == QStringLiteral("stopped") && process_.state() == QProcess::NotRunning
        && !active_ && queue_.empty() && !startupActive_) {
        cleanupProcessResources();
        if (notify && !destroying_)
            setState(QStringLiteral("stopped"));
        return;
    }

    stopping_ = true;
    std::optional<ActiveRequest> deadActive = std::move(active_);
    active_.reset();
    std::deque<PendingRequest> stranded = std::move(queue_);
    queue_.clear();
    const bool hadStartup = startupActive_;
    startupActive_ = false;
    requestTimer_.stop();
    cancelGraceTimer_.stop();
    startupTimer_.stop();
    const bool idle = !deadActive && stranded.empty() && !hadStartup;

    if (notify && !destroying_)
        setState(QStringLiteral("stopping"));
    else
        state_ = QStringLiteral("stopping");
    if (notify && !destroying_) {
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("host.stopping")},
            {QStringLiteral("pid"), static_cast<double>(hostPid_)},
        });
    }

    if (idle && process_.state() == QProcess::Running) {
        const QJsonObject shutdownRequest{
            {QStringLiteral("protocol"), QString::fromLatin1(kExtensionProtocol)},
            {QStringLiteral("id"), QStringLiteral("__host_shutdown__")},
            {QStringLiteral("op"), QStringLiteral("host.shutdown")},
        };
        QByteArray bytes = QJsonDocument(shutdownRequest).toJson(QJsonDocument::Compact) + '\n';
        if (bytes.size() <= options_.maxFrameBytes && process_.write(bytes) == bytes.size())
            process_.waitForBytesWritten(250);
    }

    {
        QSignalBlocker blocker(&process_);
        if (process_.state() != QProcess::NotRunning) {
            if (idle)
                process_.waitForFinished(800);
            if (process_.state() != QProcess::NotRunning) {
#if defined(Q_OS_WIN)
                if (hostJob_)
                    hostJob_->terminate();
#endif
                process_.terminate();
                process_.waitForFinished(400);
            }
            if (process_.state() != QProcess::NotRunning) {
                process_.kill();
                process_.waitForFinished(400);
            }
        }
    }

    cleanupProcessResources();
    clearCatalog();
    killing_ = false;
    killReason_.clear();
    state_ = QStringLiteral("stopped");
    hostPid_ = 0;
    stopping_ = false;
    allowLaunch_ = options_.lazyRestart;

    if (notify && !destroying_) {
        emit owner_->stateChanged();
        emit owner_->runningChanged();
        emitEvent(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("host.stopped")},
            {QStringLiteral("reason"), QStringLiteral("stopped")},
        });
        if (deadActive) {
            QJsonObject response = failureResponse(deadActive->pending.id,
                QStringLiteral("host_stopped"), QStringLiteral("扩展宿主已停止。"));
            response.insert(QStringLiteral("logs"), stringArray(deadActive->logs));
            emit owner_->requestFinished(deadActive->pending.id, response);
        }
        failQueue(stranded, QStringLiteral("host_stopped"), QStringLiteral("扩展宿主已停止。"));
    }
}

bool ExtensionManager::Impl::start(QString* error)
{
    if (running())
        return true;
    allowLaunch_ = true;
    const QJsonObject response = dispatch(QJsonObject{
        {QStringLiteral("protocol"), QString::fromLatin1(kExtensionProtocol)},
        {QStringLiteral("op"), QStringLiteral("catalog.get")},
    },
        nullptr);
    if (!response.value(QStringLiteral("ok")).toBool(false)) {
        const QString message = response.value(QStringLiteral("error")).toString(
            QStringLiteral("扩展宿主启动失败。"));
        if (error != nullptr)
            *error = message;
        setLastError(message);
        return false;
    }
    if (error != nullptr)
        error->clear();
    return running();
}

bool ExtensionManager::Impl::restart(QString* error)
{
    stop(true);
    return start(error);
}

QJsonObject ExtensionManager::Impl::dispatch(QJsonObject requestObject, std::atomic_bool* cancelSignal)
{
    prepareRequest(&requestObject);
    const QString id = requestObject.value(QStringLiteral("id")).toString();
    if (cancelSignal != nullptr && cancelSignal->load(std::memory_order_relaxed)) {
        QJsonObject response = failureResponse(id, QStringLiteral("cancelled"),
            QStringLiteral("扩展请求在提交前已取消。"));
        response.insert(QStringLiteral("logs"), QJsonArray{});
        return response;
    }

    QEventLoop loop;
    bool done = false;
    QJsonObject response;
    const QMetaObject::Connection connection = QObject::connect(owner_,
        &ExtensionManager::requestFinished, owner_,
        [&](const QString& responseId, const QJsonObject& value) {
            if (!done && responseId == id) {
                response = value;
                done = true;
                loop.quit();
            }
        });

    QTimer cancelPoll;
    cancelPoll.setInterval(25);
    if (cancelSignal != nullptr) {
        QObject::connect(&cancelPoll, &QTimer::timeout, &loop, [&] {
            if (!done && cancelSignal->load(std::memory_order_relaxed)) {
                cancelPoll.stop();
                cancel(id);
            }
        });
        cancelPoll.start();
    }

    submitPrepared(std::move(requestObject));
    if (!done)
        loop.exec();
    cancelPoll.stop();
    QObject::disconnect(connection);

    if (!done) {
        response = failureResponse(id, QStringLiteral("internal_error"),
            QStringLiteral("扩展请求未产生响应。"));
    }
    return response;
}

bool ExtensionManager::Impl::running() const
{
    return state_ == QStringLiteral("ready") && process_.state() == QProcess::Running;
}

QString ExtensionManager::Impl::state() const
{
    return state_;
}

QString ExtensionManager::Impl::lastError() const
{
    return lastError_;
}

qint64 ExtensionManager::Impl::hostPid() const
{
    return hostPid_;
}

ExtensionCatalog ExtensionManager::Impl::catalog() const
{
    return catalog_;
}

QJsonObject ExtensionManager::Impl::catalogJson() const
{
    return catalogJson_;
}

void ExtensionManager::Impl::setState(const QString& value)
{
    const bool changed = state_ != value;
    state_ = value;
    if (destroying_)
        return;
    if (changed)
        emit owner_->stateChanged();
    const bool currentRunning = value == QStringLiteral("ready");
    if (currentRunning != lastRunningState_ || changed) {
        lastRunningState_ = currentRunning;
        emit owner_->runningChanged();
    }
}

void ExtensionManager::Impl::setLastError(const QString& error)
{
    if (lastError_ == error)
        return;
    lastError_ = error;
    if (!destroying_)
        emit owner_->lastErrorChanged();
}

void ExtensionManager::Impl::clearCatalog()
{
    const bool hadCatalog = !catalog_.extensions.isEmpty() || !catalog_.pages.isEmpty()
        || !catalog_.commands.isEmpty() || !catalog_.failures.isEmpty();
    catalog_ = ExtensionCatalog{};
    catalog_.protocol = QString::fromLatin1(kExtensionProtocol);
    catalogJson_ = catalog_.toJson();
    if (hadCatalog && !destroying_)
        emit owner_->catalogChanged();
}

void ExtensionManager::Impl::emitEvent(QJsonObject event)
{
    if (destroying_)
        return;
    emit owner_->eventReceived(event);
    if (options_.eventSink) {
        try {
            options_.eventSink(event);
        } catch (const std::exception& exception) {
            setLastError(QStringLiteral("扩展事件回调失败：") + QString::fromUtf8(exception.what()));
        } catch (...) {
            setLastError(QStringLiteral("扩展事件回调失败。"));
        }
    }
}

ExtensionManager::ExtensionManager(ExtensionHostOptions options, QObject* parent)
    : QObject(parent),
      impl_(std::make_unique<Impl>(this, std::move(options)))
{
}

ExtensionManager::~ExtensionManager() = default;

bool ExtensionManager::start(QString* error)
{
    return impl_->start(error);
}

bool ExtensionManager::restart(QString* error)
{
    return impl_->restart(error);
}

void ExtensionManager::stop()
{
    impl_->stop(true);
}

bool ExtensionManager::isRunning() const
{
    return impl_->running();
}

QString ExtensionManager::state() const
{
    return impl_->state();
}

QString ExtensionManager::lastError() const
{
    return impl_->lastError();
}

qint64 ExtensionManager::hostPid() const
{
    return impl_->hostPid();
}

ExtensionCatalog ExtensionManager::catalog() const
{
    return impl_->catalog();
}

QJsonObject ExtensionManager::catalogJson() const
{
    return impl_->catalogJson();
}

ExtensionCallResult ExtensionManager::executeCommand(
    const QString& commandId, const QJsonValue& profile, std::atomic_bool* cancelSignal)
{
    QJsonObject request{
        {QStringLiteral("op"), QStringLiteral("command.execute")},
        {QStringLiteral("commandId"), commandId},
    };
    if (!profile.isUndefined() && !profile.isNull())
        request.insert(QStringLiteral("profile"), profile);
    return callResultFromResponse(impl_->dispatch(std::move(request), cancelSignal));
}

ExtensionHookResult ExtensionManager::invokeHooks(
    ExtensionHookEvent event, const QJsonValue& profile, std::atomic_bool* cancelSignal)
{
    QJsonObject request{
        {QStringLiteral("op"), QStringLiteral("hook.invoke")},
        {QStringLiteral("event"), extensionHookEventName(event)},
    };
    if (!profile.isUndefined() && !profile.isNull())
        request.insert(QStringLiteral("profile"), profile);
    return hookResultFromResponse(impl_->dispatch(std::move(request), cancelSignal));
}

ExtensionArgumentsResult ExtensionManager::collectArguments(
    const QJsonObject& profile, std::atomic_bool* cancelSignal)
{
    QJsonObject request{
        {QStringLiteral("op"), QStringLiteral("arguments.resolve")},
        {QStringLiteral("profile"), profile},
    };
    const QJsonObject response = impl_->dispatch(std::move(request), cancelSignal);
    ExtensionArgumentsResult result;
    const ExtensionCallResult call = callResultFromResponse(response);
    result.ok = call.ok;
    result.cancelled = call.cancelled;
    result.timedOut = call.timedOut;
    result.code = call.code;
    result.error = call.error;
    result.logs = call.logs;
    if (result.ok && call.result.isObject()) {
        const QJsonObject object = call.result.toObject();
        const QJsonValue providers = object.value(QStringLiteral("providerIds"));
        const QJsonValue arguments = object.value(QStringLiteral("arguments"));
        if (!providers.isArray() || !arguments.isArray()) {
            result.ok = false;
            result.code = QStringLiteral("protocol_error");
            result.error = QStringLiteral("扩展参数响应结构无效。");
            return result;
        }
        for (const QJsonValue& value : providers.toArray()) {
            if (value.isString())
                result.providerIds.append(value.toString());
        }
        for (const QJsonValue& value : arguments.toArray()) {
            if (!value.isString()) {
                result.ok = false;
                result.code = QStringLiteral("protocol_error");
                result.error = QStringLiteral("扩展参数响应包含非字符串参数。");
                return result;
            }
            result.arguments.append(value.toString());
        }
    }
    return result;
}

QJsonObject ExtensionManager::dispatch(QJsonObject request, std::atomic_bool* cancelSignal)
{
    return impl_->dispatch(std::move(request), cancelSignal);
}

QString ExtensionManager::request(const QJsonObject& requestObject)
{
    return impl_->request(requestObject);
}

QString ExtensionManager::executeCommandAsync(const QString& commandId, const QJsonValue& profile)
{
    QJsonObject request{
        {QStringLiteral("op"), QStringLiteral("command.execute")},
        {QStringLiteral("commandId"), commandId},
    };
    if (!profile.isUndefined())
        request.insert(QStringLiteral("profile"), profile);
    return impl_->request(request);
}

QString ExtensionManager::invokeHooksAsync(const QString& event, const QJsonValue& profile)
{
    QJsonObject request{
        {QStringLiteral("op"), QStringLiteral("hook.invoke")},
        {QStringLiteral("event"), event},
    };
    if (!profile.isUndefined())
        request.insert(QStringLiteral("profile"), profile);
    return impl_->request(request);
}

QString ExtensionManager::collectArgumentsAsync(const QJsonObject& profile)
{
    return impl_->request(QJsonObject{
        {QStringLiteral("op"), QStringLiteral("arguments.resolve")},
        {QStringLiteral("profile"), profile},
    });
}

void ExtensionManager::cancelRequest(const QString& requestId)
{
    impl_->cancel(requestId);
}

bool ExtensionManager::restartHost()
{
    QString error;
    return restart(&error);
}

} // namespace cj::business::extensions
