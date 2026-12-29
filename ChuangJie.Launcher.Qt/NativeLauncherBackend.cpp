#include "NativeLauncherBackend.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>
#include <QThreadPool>

#include <algorithm>

struct NativeLauncherBackend::NativeLibrary
{
    using InvokeFunction = void* (__cdecl*)(const char*, std::size_t*);
    using FreeFunction = void (__cdecl*)(void*);
    using VersionFunction = std::uint32_t (__cdecl*)();

    explicit NativeLibrary(const QString& path) : library(path)
    {
        if (!library.load()) {
            error = library.errorString();
            return;
        }
        invokeFunction = reinterpret_cast<InvokeFunction>(library.resolve("cj_launcher_invoke"));
        freeFunction = reinterpret_cast<FreeFunction>(library.resolve("cj_launcher_free"));
        versionFunction = reinterpret_cast<VersionFunction>(library.resolve("cj_launcher_abi_version"));
        if (invokeFunction == nullptr || freeFunction == nullptr || versionFunction == nullptr) {
            error = QStringLiteral("Native DLL 缺少 ABI v1 导出函数。");
            library.unload();
            return;
        }
        if (versionFunction() != 1) {
            error = QStringLiteral("Native DLL 的 ABI 版本不是 v1。");
            library.unload();
            invokeFunction = nullptr;
            freeFunction = nullptr;
            versionFunction = nullptr;
        }
    }

    QJsonObject call(const QJsonObject& request) const
    {
        if (invokeFunction == nullptr || freeFunction == nullptr)
            return {{QStringLiteral("ok"), false}, {QStringLiteral("code"), QStringLiteral("native_unavailable")},
                    {QStringLiteral("message"), error}};
        const QByteArray bytes = QJsonDocument(request).toJson(QJsonDocument::Compact);
        std::size_t responseSize = 0;
        void* response = invokeFunction(bytes.constData(), &responseSize);
        if (response == nullptr)
            return {{QStringLiteral("ok"), false}, {QStringLiteral("code"), QStringLiteral("native_error")},
                    {QStringLiteral("message"), QStringLiteral("Native ABI 未能生成响应。")}};
        const QByteArray responseBytes(static_cast<const char*>(response), static_cast<qsizetype>(responseSize));
        freeFunction(response);
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(responseBytes, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject())
            return {{QStringLiteral("ok"), false}, {QStringLiteral("code"), QStringLiteral("invalid_native_response")},
                    {QStringLiteral("message"), QStringLiteral("Native ABI 返回了无效 JSON。")}};
        return document.object();
    }

    QLibrary library;
    InvokeFunction invokeFunction = nullptr;
    FreeFunction freeFunction = nullptr;
    VersionFunction versionFunction = nullptr;
    QString error;
};

namespace {

QString nativeState(const QString& state)
{
    if (state == QStringLiteral("starting")) return QStringLiteral("Starting");
    if (state == QStringLiteral("running")) return QStringLiteral("Running");
    if (state == QStringLiteral("stopping")) return QStringLiteral("Stopping");
    if (state == QStringLiteral("failed")) return QStringLiteral("Failed");
    return QStringLiteral("Stopped");
}

void appendFlag(QStringList& arguments, bool enabled, const QString& flag)
{
    if (enabled) arguments.append(flag);
}

QStringList launchArguments(const QJsonObject& launch, const QString& host, int port)
{
    QStringList arguments{QStringLiteral("-u"), QStringLiteral("main.py"),
                          QStringLiteral("--disable-auto-launch"),
                          QStringLiteral("--listen"), host,
                          QStringLiteral("--port"), QString::number(port)};
    const QString device = launch.value(QStringLiteral("Device")).toString();
    if (device == QStringLiteral("cpu")) arguments.append(QStringLiteral("--cpu"));
    else if (device == QStringLiteral("directml")) arguments.append(QStringLiteral("--directml"));
    else if (device.startsWith(QStringLiteral("cuda:"))) {
        arguments << QStringLiteral("--cuda-device") << device.mid(5);
    }
    const QString vram = launch.value(QStringLiteral("VramMode")).toString();
    if (QStringList{QStringLiteral("highvram"), QStringLiteral("normalvram"), QStringLiteral("lowvram"), QStringLiteral("novram")}.contains(vram))
        arguments.append(QStringLiteral("--") + vram);
    const QString attention = launch.value(QStringLiteral("Attention")).toString();
    const QHash<QString, QString> attentionFlags{
        {QStringLiteral("pytorch"), QStringLiteral("--use-pytorch-cross-attention")},
        {QStringLiteral("split"), QStringLiteral("--use-split-cross-attention")},
        {QStringLiteral("quad"), QStringLiteral("--use-quad-cross-attention")},
        {QStringLiteral("sage"), QStringLiteral("--use-sage-attention")},
        {QStringLiteral("flash"), QStringLiteral("--use-flash-attention")},
    };
    if (attentionFlags.contains(attention)) arguments.append(attentionFlags.value(attention));
    else if (attention == QStringLiteral("disable-xformers")) arguments.append(QStringLiteral("--disable-xformers"));
    const QString precision = launch.value(QStringLiteral("Precision")).toString();
    if (precision == QStringLiteral("fp16") || precision == QStringLiteral("fp32"))
        arguments.append(QStringLiteral("--force-") + precision);
    const QString preview = launch.value(QStringLiteral("PreviewMethod")).toString();
    if (QStringList{QStringLiteral("none"), QStringLiteral("auto"), QStringLiteral("latent2rgb"), QStringLiteral("taesd")}.contains(preview))
        arguments << QStringLiteral("--preview-method") << preview;
    appendFlag(arguments, launch.value(QStringLiteral("DisableCustomNodes")).toBool(), QStringLiteral("--disable-all-custom-nodes"));
    appendFlag(arguments, launch.value(QStringLiteral("EnableCors")).toBool(), QStringLiteral("--enable-cors-header"));
    appendFlag(arguments, launch.value(QStringLiteral("DisableCudaMalloc")).toBool(), QStringLiteral("--disable-cuda-malloc"));
    appendFlag(arguments, launch.value(QStringLiteral("DisableSmartMemory")).toBool(), QStringLiteral("--disable-smart-memory"));
    appendFlag(arguments, launch.value(QStringLiteral("Deterministic")).toBool(), QStringLiteral("--deterministic"));
    const QString vae = launch.value(QStringLiteral("VaePrecision")).toString();
    if (QStringList{QStringLiteral("fp16"), QStringLiteral("fp32"), QStringLiteral("bf16")}.contains(vae))
        arguments.append(QStringLiteral("--") + vae + QStringLiteral("-vae"));
    const QString unet = launch.value(QStringLiteral("UnetPrecision")).toString();
    if (QStringList{QStringLiteral("fp16"), QStringLiteral("fp32"), QStringLiteral("bf16"), QStringLiteral("fp8_e4m3fn"), QStringLiteral("fp8_e5m2")}.contains(unet))
        arguments.append(QStringLiteral("--") + unet + QStringLiteral("-unet"));
    const QList<QPair<QString, QString>> valuedFlags{
        {QStringLiteral("ExtraModelPaths"), QStringLiteral("--extra-model-paths-config")},
        {QStringLiteral("InputDirectory"), QStringLiteral("--input-directory")},
        {QStringLiteral("OutputDirectory"), QStringLiteral("--output-directory")},
        {QStringLiteral("TempDirectory"), QStringLiteral("--temp-directory")},
    };
    for (const auto& [key, flag] : valuedFlags) {
        const QString value = launch.value(key).toString();
        if (!value.trimmed().isEmpty()) arguments << flag << value;
    }
    for (const QJsonValue& value : launch.value(QStringLiteral("ExtraArguments")).toArray()) {
        if (value.isString()) arguments.append(value.toString());
    }
    return arguments;
}

} // namespace

NativeLauncherBackend::NativeLauncherBackend(QString dataRoot, QObject* parent)
    : LauncherBackend(parent), m_dataRoot(QDir::cleanPath(std::move(dataRoot))),
      m_settingsPath(QDir(m_dataRoot).filePath(QStringLiteral("settings.json")))
{
    const QString libraryPath = QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("ChuangJie.Launcher.Native.dll"));
    m_library = std::make_shared<NativeLibrary>(libraryPath);
    if (m_library->invokeFunction == nullptr) {
        m_startupError = QStringLiteral("无法加载 Native 后端：%1").arg(m_library->error);
        return;
    }
    connect(&m_pollTimer, &QTimer::timeout, this, &NativeLauncherBackend::pollSession);
    m_pollTimer.setInterval(350);
}

NativeLauncherBackend::~NativeLauncherBackend() = default;
QString NativeLauncherBackend::label() const { return QStringLiteral("Native C++23 后端"); }
bool NativeLauncherBackend::ready() const { return m_startupError.isEmpty(); }
QString NativeLauncherBackend::startupError() const { return m_startupError; }
bool NativeLauncherBackend::canvasDestination() const
{
    return m_settings.value(QStringLiteral("LaunchDestination")).toString() == QStringLiteral("canvas");
}

QJsonObject NativeLauncherBackend::invoke(const QJsonObject& request) const
{
    return m_library->call(request);
}

void NativeLauncherBackend::requestSnapshot()
{
    if (!ready()) {
        fail(m_startupError);
        return;
    }
    if (!loadSettings()) return;
    if (m_shutdownRequested) return;
    publishSnapshot();
}

bool NativeLauncherBackend::loadSettings()
{
    const QJsonObject response = invoke({{QStringLiteral("op"), QStringLiteral("config.schema.load")},
                                         {QStringLiteral("path"), m_settingsPath}});
    if (!response.value(QStringLiteral("ok")).toBool()) {
        fail(response.value(QStringLiteral("message")).toString(QStringLiteral("读取启动器配置失败。")));
        return false;
    }
    m_settings = response.value(QStringLiteral("settings")).toObject();
    const QJsonArray profiles = m_settings.value(QStringLiteral("Profiles")).toArray();
    const QString activeId = m_settings.value(QStringLiteral("ActiveProfileId")).toString();
    m_profile = {};
    for (const QJsonValue& value : profiles) {
        if (!value.isObject()) continue;
        const QJsonObject profile = value.toObject();
        if (profile.value(QStringLiteral("Id")).toString() == activeId) {
            m_profile = profile;
            break;
        }
    }
    return true;
}

void NativeLauncherBackend::publishSnapshot()
{
    const QJsonObject launch = m_profile.value(QStringLiteral("Launch")).toObject();
    const QString profileId = m_profile.value(QStringLiteral("Id")).toString();
    const QJsonObject environment{
        {QStringLiteral("id"), profileId},
        {QStringLiteral("name"), m_profile.value(QStringLiteral("Name")).toString()},
        {QStringLiteral("rootPath"), m_profile.value(QStringLiteral("RootPath")).toString()},
        {QStringLiteral("comfyPath"), m_profile.value(QStringLiteral("ComfyPath")).toString()},
        {QStringLiteral("pythonPath"), m_profile.value(QStringLiteral("PythonPath")).toString()},
        {QStringLiteral("gitPath"), m_profile.value(QStringLiteral("GitPath")).toString()},
    };
    const QString configuredTheme = m_settings.value(QStringLiteral("Theme")).toString().toLower();
    const QString theme = configuredTheme == QStringLiteral("light") ? QStringLiteral("light") : QStringLiteral("gold");
    const QString launchState = m_sessionId.isEmpty() ? QStringLiteral("Stopped") : QStringLiteral("Starting");
    const QVariantMap state{
        {QStringLiteral("appVersion"), QStringLiteral("C++23")},
        {QStringLiteral("theme"), theme},
        {QStringLiteral("status"), m_profile.isEmpty() ? QStringLiteral("请先在启动器配置文件中设置活动 ComfyUI 环境。") : QStringLiteral("Native 后端已就绪")},
        {QStringLiteral("running"), false},
        {QStringLiteral("launchState"), launchState},
        {QStringLiteral("taskBusy"), false},
        {QStringLiteral("comfyAddress"), QVariant{}},
        {QStringLiteral("currentProfileId"), profileId},
        {QStringLiteral("profiles"), QVariantList{environment.toVariantMap()}},
        {QStringLiteral("environment"), environment.toVariantMap()},
        {QStringLiteral("launch"), QVariantMap{{QStringLiteral("host"), launch.value(QStringLiteral("Host")).toString(QStringLiteral("127.0.0.1"))},
                                               {QStringLiteral("port"), launch.value(QStringLiteral("Port")).toInt(8188)}}},
        {QStringLiteral("settings"), QVariantMap{{QStringLiteral("launchDestination"), m_settings.value(QStringLiteral("LaunchDestination")).toString(QStringLiteral("canvas"))},
                                                  {QStringLiteral("autoOpenBrowser"), m_settings.value(QStringLiteral("AutoOpenBrowser")).toBool(true)}}},
        {QStringLiteral("launchDestination"), m_settings.value(QStringLiteral("LaunchDestination")).toString(QStringLiteral("canvas"))},
        {QStringLiteral("logs"), QStringList{}},
        {QStringLiteral("progress"), QVariantMap{}},
        {QStringLiteral("extensions"), QVariantMap{}},
        {QStringLiteral("backendLabel"), label()},
    };
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("snapshot")}, {QStringLiteral("state"), state}});
}

void NativeLauncherBackend::execute(const QString& command, const QVariantMap& payload)
{
    Q_UNUSED(payload)
    if (command == QStringLiteral("launcher.start")) {
        startLaunch();
        return;
    }
    if (command == QStringLiteral("launcher.stop") || command == QStringLiteral("console.stop")) {
        m_shutdownRequested = false;
        if (m_launchPending) {
            m_stopRequested = true;
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                                {QStringLiteral("message"), QStringLiteral("正在取消 ComfyUI 启动…")},
                                {QStringLiteral("launchState"), QStringLiteral("Stopping")},
                                {QStringLiteral("running"), false}, {QStringLiteral("taskBusy"), true}});
            return;
        }
        if (m_sessionId.isEmpty()) {
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                                {QStringLiteral("message"), QStringLiteral("没有可停止的 Native 会话。")},
                                {QStringLiteral("launchState"), QStringLiteral("Stopped")},
                                {QStringLiteral("running"), false}, {QStringLiteral("taskBusy"), false}});
            return;
        }
        m_stopRequested = true;
        emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                            {QStringLiteral("message"), QStringLiteral("正在停止 ComfyUI…")},
                            {QStringLiteral("launchState"), QStringLiteral("Stopping")},
                            {QStringLiteral("running"), true}, {QStringLiteral("taskBusy"), true}});
        stopAndRelease();
        return;
    }
    if (command == QStringLiteral("settings.setTheme")) {
        const QString theme = payload.value(QStringLiteral("theme")).toString();
        m_settings.insert(QStringLiteral("Theme"), theme == QStringLiteral("light") ? QStringLiteral("Light") : QStringLiteral("Gold"));
        const QJsonObject response = invoke({{QStringLiteral("op"), QStringLiteral("config.schema.save")},
                                             {QStringLiteral("path"), m_settingsPath},
                                             {QStringLiteral("settings"), m_settings}});
        if (!response.value(QStringLiteral("ok")).toBool()) {
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("toast")},
                                {QStringLiteral("message"), response.value(QStringLiteral("message")).toString(QStringLiteral("保存主题失败。"))}});
            return;
        }
        publishSnapshot();
    }
}

void NativeLauncherBackend::submitFiles(const QString& command, const QVariantMap& payload,
                                        const QStringList& localPaths)
{
    Q_UNUSED(command)
    Q_UNUSED(payload)
    Q_UNUSED(localPaths)
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("toast")},
                        {QStringLiteral("message"), QStringLiteral("此操作尚未接入 Native 文件服务。")}});
}

void NativeLauncherBackend::startLaunch()
{
    if (!ready() || m_profile.isEmpty()) {
        fail(ready() ? QStringLiteral("没有已配置的活动 ComfyUI 环境。") : m_startupError);
        return;
    }
    if (m_launchPending || !m_sessionId.isEmpty()) return;
    const QString executable = m_profile.value(QStringLiteral("PythonPath")).toString();
    const QString workingDirectory = m_profile.value(QStringLiteral("ComfyPath")).toString();
    if (!QFileInfo(executable).isFile() || !QFileInfo(QDir(workingDirectory).filePath(QStringLiteral("main.py"))).isFile()) {
        fail(QStringLiteral("活动环境中的 Python 或 ComfyUI main.py 路径无效。"));
        return;
    }
    const QJsonObject launch = m_profile.value(QStringLiteral("Launch")).toObject();
    const QString host = launch.value(QStringLiteral("Host")).toString(QStringLiteral("127.0.0.1"));
    const int port = launch.value(QStringLiteral("Port")).toInt(8188);
    QJsonArray arguments;
    for (const QString& value : launchArguments(launch, host, port)) arguments.append(value);
    const QJsonObject request{
        {QStringLiteral("op"), QStringLiteral("launch.start")},
        {QStringLiteral("executable"), executable},
        {QStringLiteral("workingDirectory"), workingDirectory},
        {QStringLiteral("arguments"), arguments},
        {QStringLiteral("environment"), QJsonObject{}},
        {QStringLiteral("host"), host},
        {QStringLiteral("port"), port},
        {QStringLiteral("readyTimeoutMs"), 180000},
    };
    m_launchPending = true;
    m_stopRequested = false;
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                        {QStringLiteral("message"), QStringLiteral("正在启动 ComfyUI…")},
                        {QStringLiteral("launchState"), QStringLiteral("Starting")},
                        {QStringLiteral("running"), false}, {QStringLiteral("taskBusy"), true}});
    auto library = m_library;
    QPointer<NativeLauncherBackend> self(this);
    QThreadPool::globalInstance()->start([library, self, request] {
        const QJsonObject response = library->call(request);
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, response] {
            if (!self) return;
            self->m_launchPending = false;
            if (!response.value(QStringLiteral("ok")).toBool()) {
                self->fail(response.value(QStringLiteral("message")).toString(QStringLiteral("Native 启动失败。")));
                if (self->m_shutdownRequested) {
                    self->m_shutdownEmitted = true;
                    emit self->shutdownComplete();
                }
                return;
            }
            self->m_sessionId = response.value(QStringLiteral("sessionId")).toString();
            self->m_logCursor = 0;
            self->applySessionStatus(response);
            self->m_pollTimer.start();
            if (self->m_stopRequested || self->m_shutdownRequested) self->stopAndRelease();
        }, Qt::QueuedConnection);
    });
}

void NativeLauncherBackend::pollSession()
{
    if (m_sessionId.isEmpty() || m_stopRequested) return;
    const QJsonObject status = invoke({{QStringLiteral("op"), QStringLiteral("launch.status")},
                                       {QStringLiteral("sessionId"), m_sessionId}});
    if (!status.value(QStringLiteral("ok")).toBool()) {
        m_pollTimer.stop();
        fail(status.value(QStringLiteral("message")).toString(QStringLiteral("Native 会话状态读取失败。")));
        return;
    }
    applySessionStatus(status);
    const QJsonObject logs = invoke({{QStringLiteral("op"), QStringLiteral("launch.logs")},
                                     {QStringLiteral("sessionId"), m_sessionId},
                                     {QStringLiteral("cursor"), static_cast<double>(m_logCursor)},
                                     {QStringLiteral("limit"), 200}});
    if (logs.value(QStringLiteral("ok")).toBool()) {
        for (const QJsonValue& value : logs.value(QStringLiteral("entries")).toArray()) {
            const QJsonObject entry = value.toObject();
            m_logCursor = std::max(m_logCursor, static_cast<qint64>(entry.value(QStringLiteral("cursor")).toDouble()));
            const QString stream = entry.value(QStringLiteral("stream")).toString();
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("log")},
                                {QStringLiteral("line"), (stream == QStringLiteral("stderr") ? QStringLiteral("ERROR ") : QStringLiteral("INFO "))
                                    + entry.value(QStringLiteral("text")).toString()}});
        }
    }
    const QString state = status.value(QStringLiteral("state")).toString();
    if (state == QStringLiteral("failed") || state == QStringLiteral("stopped")) {
        m_pollTimer.stop();
        if (state == QStringLiteral("failed"))
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("toast")},
                                {QStringLiteral("message"), status.value(QStringLiteral("errorMessage")).toString(QStringLiteral("ComfyUI 启动失败。"))}});
        const QString endedId = m_sessionId;
        m_sessionId.clear();
        auto library = m_library;
        QThreadPool::globalInstance()->start([library, endedId] {
            library->call({{QStringLiteral("op"), QStringLiteral("launch.release")},
                           {QStringLiteral("sessionId"), endedId}});
        });
        if (m_shutdownRequested && !m_shutdownEmitted) {
            m_shutdownEmitted = true;
            emit shutdownComplete();
        }
    }
}

void NativeLauncherBackend::applySessionStatus(const QJsonObject& response)
{
    const QString state = nativeState(response.value(QStringLiteral("state")).toString());
    const QString address = state == QStringLiteral("Running") ? response.value(QStringLiteral("address")).toString() : QString{};
    QString message;
    if (state == QStringLiteral("Starting")) message = QStringLiteral("正在启动 ComfyUI 并检查服务就绪状态…");
    else if (state == QStringLiteral("Running")) message = QStringLiteral("ComfyUI 服务已就绪。\n%1").arg(address);
    else if (state == QStringLiteral("Stopping")) message = QStringLiteral("正在停止 ComfyUI…");
    else if (state == QStringLiteral("Failed")) message = response.value(QStringLiteral("errorMessage")).toString(QStringLiteral("ComfyUI 启动失败。"));
    else message = QStringLiteral("ComfyUI 已停止。 ");
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                        {QStringLiteral("message"), message},
                        {QStringLiteral("launchState"), state},
                        {QStringLiteral("running"), state == QStringLiteral("Running")},
                        {QStringLiteral("taskBusy"), state == QStringLiteral("Starting") || state == QStringLiteral("Stopping")},
                        {QStringLiteral("comfyAddress"), address.isEmpty() ? QVariant{} : QVariant(address)}});
}

void NativeLauncherBackend::stopAndRelease()
{
    if (m_sessionId.isEmpty() || m_launchPending) return;
    m_pollTimer.stop();
    const QString sessionId = m_sessionId;
    m_sessionId.clear();
    auto library = m_library;
    QPointer<NativeLauncherBackend> self(this);
    QThreadPool::globalInstance()->start([library, self, sessionId] {
        const QJsonObject stopped = library->call({{QStringLiteral("op"), QStringLiteral("launch.stop")},
                                                   {QStringLiteral("sessionId"), sessionId}});
        const QJsonObject released = library->call({{QStringLiteral("op"), QStringLiteral("launch.release")},
                                                    {QStringLiteral("sessionId"), sessionId}});
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, stopped, released] {
            if (!self) return;
            if (!stopped.value(QStringLiteral("ok")).toBool())
                self->fail(stopped.value(QStringLiteral("message")).toString(QStringLiteral("停止 Native 会话失败。")));
            else if (!released.value(QStringLiteral("ok")).toBool())
                self->fail(released.value(QStringLiteral("message")).toString(QStringLiteral("释放 Native 会话失败。")));
            else
                self->applySessionStatus(stopped);
            self->m_stopRequested = false;
            if (self->m_shutdownRequested && !self->m_shutdownEmitted) {
                self->m_shutdownEmitted = true;
                emit self->shutdownComplete();
            }
        }, Qt::QueuedConnection);
    });
}

void NativeLauncherBackend::requestShutdown()
{
    m_shutdownRequested = true;
    m_stopRequested = true;
    if (!m_launchPending && m_sessionId.isEmpty()) {
        if (!m_shutdownEmitted) {
            m_shutdownEmitted = true;
            emit shutdownComplete();
        }
        return;
    }
    if (!m_launchPending) stopAndRelease();
}

void NativeLauncherBackend::fail(const QString& message)
{
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                        {QStringLiteral("message"), message},
                        {QStringLiteral("launchState"), QStringLiteral("Failed")},
                        {QStringLiteral("running"), false}, {QStringLiteral("taskBusy"), false},
                        {QStringLiteral("comfyAddress"), QVariant{}}});
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("toast")},
                        {QStringLiteral("severity"), QStringLiteral("error")},
                        {QStringLiteral("message"), message}});
}
