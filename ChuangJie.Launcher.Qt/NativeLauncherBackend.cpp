#include "NativeLauncherBackend.hpp"
#include "cj/native/desktop_commands.hpp"
#include "LauncherUpdate.hpp"
#include "network_transport.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>
#include <QThreadPool>
#include <QUuid>
#include <QUrl>

#include <algorithm>
#ifndef NOMINMAX
#    define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

struct NativeLauncherBackend::NativeLibrary
{
    using InvokeFunction = void* (__cdecl*)(const char*, std::size_t*);
    using FreeFunction = void (__cdecl*)(void*);
    using VersionFunction = std::uint32_t (__cdecl*)();
    using PollEventFunction = void* (__cdecl*)(std::size_t*);
    using ShutdownFunction = void (__cdecl*)();

    explicit NativeLibrary(const QString& path) : library(path)
    {
        if (!library.load()) {
            error = library.errorString();
            return;
        }
        invokeFunction = reinterpret_cast<InvokeFunction>(library.resolve("cj_launcher_invoke"));
        freeFunction = reinterpret_cast<FreeFunction>(library.resolve("cj_launcher_free"));
        versionFunction = reinterpret_cast<VersionFunction>(library.resolve("cj_launcher_abi_version"));
        pollEventFunction = reinterpret_cast<PollEventFunction>(library.resolve("cj_launcher_poll_event"));
        shutdownFunction = reinterpret_cast<ShutdownFunction>(library.resolve("cj_launcher_shutdown"));
        if (invokeFunction == nullptr || freeFunction == nullptr || versionFunction == nullptr
            || pollEventFunction == nullptr || shutdownFunction == nullptr) {
            error = QStringLiteral("Native DLL 缺少 ABI v1 调用、事件或关闭接口。");
            invokeFunction = nullptr;
            freeFunction = nullptr;
            versionFunction = nullptr;
            pollEventFunction = nullptr;
            shutdownFunction = nullptr;
            library.unload();
            return;
        }
        if (versionFunction() != 1) {
            error = QStringLiteral("Native DLL 的 ABI 版本不是 v1。");
            library.unload();
            invokeFunction = nullptr;
            freeFunction = nullptr;
            versionFunction = nullptr;
            pollEventFunction = nullptr;
            shutdownFunction = nullptr;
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

    QJsonObject pollEvent() const
    {
        if (pollEventFunction == nullptr || freeFunction == nullptr)
            return {};
        std::size_t responseSize = 0;
        void* response = pollEventFunction(&responseSize);
        if (response == nullptr)
            return {};
        const QByteArray responseBytes(static_cast<const char*>(response),
                                       static_cast<qsizetype>(responseSize));
        freeFunction(response);
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(responseBytes, &parseError);
        return parseError.error == QJsonParseError::NoError && document.isObject()
            ? document.object() : QJsonObject{};
    }

    void shutdown()
    {
        if (shutdownFunction != nullptr)
            shutdownFunction();
    }

    QLibrary library;
    InvokeFunction invokeFunction = nullptr;
    FreeFunction freeFunction = nullptr;
    VersionFunction versionFunction = nullptr;
    PollEventFunction pollEventFunction = nullptr;
    ShutdownFunction shutdownFunction = nullptr;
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

QString canonicalTheme(const QString& value)
{
    const QString theme = value.trimmed().toLower();
    if (theme == QStringLiteral("gold") || theme == QStringLiteral("dark")
        || theme == QStringLiteral("graphite") || theme == QStringLiteral("ink"))
        return QStringLiteral("Gold");
    if (theme == QStringLiteral("aurora")) return QStringLiteral("Aurora");
    if (theme == QStringLiteral("nebula")) return QStringLiteral("Nebula");
    return {};
}

QJsonObject launchDefaults()
{
    return {
        {QStringLiteral("Host"), QStringLiteral("127.0.0.1")},
        {QStringLiteral("Port"), 8188},
        {QStringLiteral("Device"), QStringLiteral("auto")},
        {QStringLiteral("VramMode"), QStringLiteral("auto")},
        {QStringLiteral("Attention"), QStringLiteral("auto")},
        {QStringLiteral("Precision"), QStringLiteral("auto")},
        {QStringLiteral("PreviewMethod"), QStringLiteral("none")},
        {QStringLiteral("DisableCustomNodes"), false},
        {QStringLiteral("EnableCors"), false},
        {QStringLiteral("DisableCudaMalloc"), false},
        {QStringLiteral("DisableSmartMemory"), false},
        {QStringLiteral("Deterministic"), false},
        {QStringLiteral("VaePrecision"), QStringLiteral("auto")},
        {QStringLiteral("UnetPrecision"), QStringLiteral("auto")},
        {QStringLiteral("ExtraModelPaths"), QString()},
        {QStringLiteral("InputDirectory"), QString()},
        {QStringLiteral("OutputDirectory"), QString()},
        {QStringLiteral("TempDirectory"), QString()},
        {QStringLiteral("ExtraArguments"), QJsonArray{}},
    };
}

QString quotedArgument(const QString& value)
{
    return QLatin1Char('"') + QString(value).replace(QLatin1Char('"'), QStringLiteral("\\\""))
        + QLatin1Char('"');
}

QString firstExistingFile(const QStringList& candidates)
{
    for (const QString& candidate : candidates)
        if (QFileInfo(candidate).isFile())
            return QDir::cleanPath(candidate);
    return {};
}

QJsonObject detectEnvironmentProfile(const QString& selectedPath)
{
    const QString root = QDir::cleanPath(QFileInfo(selectedPath).absoluteFilePath());
    const QString comfy = QFileInfo(QDir(root).filePath(QStringLiteral("main.py"))).isFile()
        ? root : QDir(root).filePath(QStringLiteral("ComfyUI"));
    if (!QFileInfo(QDir(comfy).filePath(QStringLiteral("main.py"))).isFile())
        return {};
    const QString parent = QFileInfo(comfy).absolutePath();
    QString python = firstExistingFile({
        QDir(root).filePath(QStringLiteral("python/python.exe")),
        QDir(root).filePath(QStringLiteral("python_embeded/python.exe")),
        QDir(root).filePath(QStringLiteral("python_embedded/python.exe")),
        QDir(comfy).filePath(QStringLiteral("venv/Scripts/python.exe")),
        QDir(root).filePath(QStringLiteral(".venv/Scripts/python.exe")),
        QDir(parent).filePath(QStringLiteral("python/python.exe")),
        QDir(parent).filePath(QStringLiteral("python_embeded/python.exe")),
        QDir(parent).filePath(QStringLiteral(".venv/Scripts/python.exe")),
    });
    if (python.isEmpty())
        python = QStandardPaths::findExecutable(QStringLiteral("python.exe"));
    QString git = firstExistingFile({
        QDir(root).filePath(QStringLiteral("git/cmd/git.exe")),
        QDir(root).filePath(QStringLiteral("git/bin/git.exe")),
        QDir(parent).filePath(QStringLiteral("git/cmd/git.exe")),
        QDir(parent).filePath(QStringLiteral("git/bin/git.exe")),
    });
    if (git.isEmpty()) {
        git = QStandardPaths::findExecutable(QStringLiteral("git.exe"));
        if (git.isEmpty())
            git = QStringLiteral("git");
    }
    const QString name = QFileInfo(root).fileName().isEmpty()
        ? QStringLiteral("ComfyUI") : QFileInfo(root).fileName();
    return {
        {QStringLiteral("Id"), QUuid::createUuid().toString(QUuid::Id128)},
        {QStringLiteral("Name"), name},
        {QStringLiteral("RootPath"), root},
        {QStringLiteral("ComfyPath"), QDir::cleanPath(comfy)},
        {QStringLiteral("PythonPath"), python},
        {QStringLiteral("GitPath"), git},
        {QStringLiteral("Launch"), launchDefaults()},
    };
}

QString chooseEnvironmentFolder(QString& error)
{
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    FILEOPENDIALOGOPTIONS options{};
    if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.GetAddressOf())))
        || FAILED(dialog->GetOptions(&options))
        || FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM))
        || FAILED(dialog->SetTitle(L"选择 ComfyUI 整合包根目录或 ComfyUI 目录"))) {
        error = QStringLiteral("无法打开环境目录选择窗口。");
        return {};
    }
    const HRESULT result = dialog->Show(GetActiveWindow());
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return {};
    Microsoft::WRL::ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(result) || FAILED(dialog->GetResult(item.GetAddressOf()))
        || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        error = QStringLiteral("无法读取所选环境目录。");
        return {};
    }
    const QString folder = QString::fromWCharArray(path);
    CoTaskMemFree(path);
    return folder;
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

NativeLauncherBackend::NativeLauncherBackend(cj::native::RoutePaths paths,
                                             bool skipLauncherUpdateOnce, QObject* parent)
    : LauncherBackend(parent), m_paths(std::move(paths)),
      m_dataRoot(m_paths.dataRoot), m_settingsPath(m_paths.settingsPath),
      m_skipLauncherUpdateOnce(skipLauncherUpdateOnce),
      m_destroying(std::make_shared<std::atomic_bool>(false))
{
    m_workerPool.setMaxThreadCount(1);
    m_workerPool.setExpiryTimeout(-1);
    // Preserve the order of writes without queuing ComfyUI stop behind a render or chat.
    m_businessPool.setMaxThreadCount(1);
    m_businessPool.setExpiryTimeout(-1);
    m_corePool.setMaxThreadCount(1);
    m_corePool.setExpiryTimeout(-1);
    const QString libraryPath = QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("ChuangJie.Launcher.Native.dll"));
    m_library = std::make_shared<NativeLibrary>(libraryPath);
    if (m_library->invokeFunction == nullptr) {
        m_startupError = QStringLiteral("无法加载 Native 后端：") + m_library->error;
        return;
    }
    const QJsonObject configured = invoke({
        {QStringLiteral("op"), QStringLiteral("runtime.configure")},
        {QStringLiteral("applicationDir"), QCoreApplication::applicationDirPath()},
        {QStringLiteral("dataRoot"), m_dataRoot},
        {QStringLiteral("installationRoot"), m_paths.installationRoot},
        {QStringLiteral("appRoot"), m_paths.appRoot},
        {QStringLiteral("imageLibraryRoot"), m_paths.imageLibraryRoot},
        {QStringLiteral("extensionsRoot"), m_paths.extensionsRoot},
    });
    if (!configured.value(QStringLiteral("ok")).toBool()) {
        m_startupError = QStringLiteral("无法配置 Native 运行路径：")
            + configured.value(QStringLiteral("message")).toString(m_library->error);
        return;
    }
    connect(&m_pollTimer, &QTimer::timeout, this, &NativeLauncherBackend::pollSession);
    m_pollTimer.setInterval(350);
    connect(&m_eventTimer, &QTimer::timeout, this, &NativeLauncherBackend::drainNativeEvents);
    m_eventTimer.setInterval(50);
    m_eventTimer.start();
    m_update = new LauncherUpdate(m_dataRoot, this);
    connect(m_update, &LauncherUpdate::eventReceived, this, &NativeLauncherBackend::eventReceived);
    connect(m_update, &LauncherUpdate::downloadRequested, this,
            &NativeLauncherBackend::requestLauncherUpdateInstall);
    connect(m_update, &LauncherUpdate::installRequested, this, [this] {
        if (canApplyUpdateNow()) {
            if (m_update->launchInstaller()) {
                requestShutdown();
            }
        } else if (!m_shutdownRequested) {
            m_update->waitForIdle();
        }
    });
}

NativeLauncherBackend::~NativeLauncherBackend()
{
    m_destroying->store(true);
    m_eventTimer.stop();
    m_pollTimer.stop();
    if (m_library && m_library->invokeFunction != nullptr) {
        (void)m_library->call({{QStringLiteral("op"), QStringLiteral("task.cancelAll")}});
    }
    m_workerPool.clear();
    m_businessPool.clear();
    m_corePool.clear();
    m_workerPool.waitForDone();
    m_businessPool.waitForDone();
    m_corePool.waitForDone();
    if (m_library && m_library->invokeFunction != nullptr) {
        if (!m_sessionId.isEmpty()) {
            const QString sessionId = m_sessionId;
            m_library->call({{QStringLiteral("op"), QStringLiteral("launch.stop")},
                             {QStringLiteral("sessionId"), sessionId}});
            qint64 cursor = m_logCursor;
            bool logsOk = false;
            const QJsonArray ignoredEntries = fetchLogs(m_library, sessionId, cursor, logsOk);
            Q_UNUSED(ignoredEntries)
            Q_UNUSED(logsOk)
            m_library->call({{QStringLiteral("op"), QStringLiteral("launch.release")},
                             {QStringLiteral("sessionId"), sessionId}});
        }
        m_library->shutdown();
    }
}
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
    if (!m_skipLauncherUpdateOnce && !m_updateCheckStarted) requestLauncherUpdateCheck();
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
    m_settingsRevision = response.value(QStringLiteral("revision")).toString();
    refreshActiveProfile();
    return true;
}

void NativeLauncherBackend::refreshActiveProfile()
{
    const auto previous = m_profile;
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
    if (previous.value("Id") != m_profile.value("Id")
        || previous.value("ComfyPath") != m_profile.value("ComfyPath")
        || previous.value("PythonPath") != m_profile.value("PythonPath")
        || previous.value("GitPath") != m_profile.value("GitPath")) {
        m_versions.clear();
        m_plugins.clear();
        m_packages.clear();
        m_componentPages.clear();
        m_attention.clear();
        m_diagnostics.clear();
        m_environmentSnapshot.clear();
    }
}

bool NativeLauncherBackend::saveSettings(const QJsonObject& candidate, QString& error)
{
    QJsonObject request{
        {QStringLiteral("op"), QStringLiteral("config.schema.save")},
        {QStringLiteral("path"), m_settingsPath},
        {QStringLiteral("settings"), candidate},
    };
    if (!m_settingsRevision.isEmpty()) {
        request.insert(QStringLiteral("expectedRevision"), m_settingsRevision);
    }
    const QJsonObject response = invoke(request);
    if (!response.value(QStringLiteral("ok")).toBool()) {
        const QString code = response.value(QStringLiteral("code")).toString();
        if (code == QStringLiteral("settings_conflict")) {
            const QJsonObject latest = response.value(QStringLiteral("settings")).toObject();
            if (!latest.isEmpty()) {
                m_settings = latest;
                refreshActiveProfile();
            }
            m_settingsRevision = response.value(QStringLiteral("revision")).toString();
            publishSnapshot();
            error = QStringLiteral("配置已被其他任务更新，已刷新当前设置，请重试。");
            return false;
        }
        error = response.value(QStringLiteral("message")).toString(QStringLiteral("保存启动器配置失败。"));
        return false;
    }
    m_settingsRevision = response.value(QStringLiteral("revision")).toString();
    error.clear();
    return true;
}

void NativeLauncherBackend::saveConsoleLogs(const QUrl& destination)
{
    QString path = destination.toLocalFile();
    if (destination.isEmpty()) {
        const QString logDirectory = QDir(m_dataRoot).filePath(QStringLiteral("logs"));
        if (!QDir().mkpath(logDirectory)) {
            emitToast(QStringLiteral("无法创建日志目录。"), true, QStringLiteral("log_save_failed"));
            return;
        }
        const QString fileName = QStringLiteral("console-%1.log")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")));
        path = QDir(logDirectory).filePath(fileName);
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        emitToast(QStringLiteral("无法写入日志文件：") + file.errorString(), true,
                  QStringLiteral("log_save_failed"));
        return;
    }
    QByteArray content = m_logs.join(QLatin1Char('\n')).toUtf8();
    content.append('\n');
    if (file.write(content) != content.size() || !file.commit()) {
        emitToast(QStringLiteral("日志文件保存失败。"), true, QStringLiteral("log_save_failed"));
        return;
    }
    emitToast(QStringLiteral("日志已保存：") + file.fileName(), false);
}

void NativeLauncherBackend::appendDailyLog(const QStringList& lines)
{
    if (lines.isEmpty()) return;
    const QDateTime observedAt = QDateTime::currentDateTime();
    const QString prefix = QStringLiteral("[%1] ").arg(observedAt.time().toString(QStringLiteral("HH:mm:ss")));
    QByteArray content;
    for (const QString& line : lines)
        content.append((prefix + line + QLatin1Char('\n')).toUtf8());

    const QString logDirectory = QDir(m_dataRoot).filePath(QStringLiteral("logs"));
    QFile file(QDir(logDirectory).filePath(observedAt.date().toString(Qt::ISODate) + QStringLiteral(".log")));
    const bool saved = QDir().mkpath(logDirectory) && file.open(QIODevice::WriteOnly | QIODevice::Append)
        && file.write(content) == content.size() && file.flush();
    if (!saved && !m_dailyLogWriteFailed)
        emitToast(QStringLiteral("无法写入日期日志。"), true, QStringLiteral("daily_log_save_failed"));
    m_dailyLogWriteFailed = !saved;
}

void NativeLauncherBackend::openFolderPath(const QString& path)
{
    const QFileInfo info(path);
    if (!info.exists() || !info.isDir()) {
        emitToast(QStringLiteral("文件夹不存在：") + path, true, QStringLiteral("folder_not_found"));
        return;
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(info.absoluteFilePath())))
        emitToast(QStringLiteral("无法打开文件夹：") + path, true, QStringLiteral("folder_open_failed"));
}

void NativeLauncherBackend::postDeviceStatus()
{
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    QVariantMap memoryStatus;
    if (GlobalMemoryStatusEx(&memory)) {
        const qint64 totalMiB = static_cast<qint64>(memory.ullTotalPhys / (1024 * 1024));
        const qint64 usedMiB = static_cast<qint64>((memory.ullTotalPhys - memory.ullAvailPhys) / (1024 * 1024));
        memoryStatus = QVariantMap{
            {QStringLiteral("usedMiB"), usedMiB},
            {QStringLiteral("totalMiB"), totalMiB},
        };
    }
    emit eventReceived({
        {QStringLiteral("type"), QStringLiteral("deviceStatus")},
        {QStringLiteral("status"), QVariantMap{
            {QStringLiteral("memory"), memoryStatus},
            {QStringLiteral("gpu"), QVariant{}},
        }},
    });
}

void NativeLauncherBackend::publishSnapshot()
{
    const QJsonObject launch = m_profile.value(QStringLiteral("Launch")).toObject();
    const QString profileId = m_profile.value(QStringLiteral("Id")).toString();
    const auto profileToMap = [](const QJsonObject& profile) {
        return QVariantMap{
            {QStringLiteral("id"), profile.value(QStringLiteral("Id")).toString()},
            {QStringLiteral("name"), profile.value(QStringLiteral("Name")).toString()},
            {QStringLiteral("rootPath"), profile.value(QStringLiteral("RootPath")).toString()},
            {QStringLiteral("comfyPath"), profile.value(QStringLiteral("ComfyPath")).toString()},
            {QStringLiteral("pythonPath"), profile.value(QStringLiteral("PythonPath")).toString()},
            {QStringLiteral("gitPath"), profile.value(QStringLiteral("GitPath")).toString()},
        };
    };
    QVariantList profiles;
    for (const QJsonValue& value : m_settings.value(QStringLiteral("Profiles")).toArray())
        if (value.isObject())
            profiles.append(profileToMap(value.toObject()));
    const QVariantMap environment = m_profile.isEmpty() ? QVariantMap{} : profileToMap(m_profile);
    const QString configuredTheme = m_settings.value(QStringLiteral("Theme")).toString().toLower();
    const QString theme = QStringList{QStringLiteral("gold"), QStringLiteral("aurora"),
                                      QStringLiteral("nebula")}.contains(configuredTheme)
        ? configuredTheme : QStringLiteral("gold");
    const bool busy = !m_coreQueue.isEmpty() || m_launchPending || m_releasing || m_launchState == QStringLiteral("Starting")
        || m_launchState == QStringLiteral("Stopping");
    const QJsonObject network = m_settings.value(QStringLiteral("Network")).toObject();
    const QVariantMap launchMap{
        {QStringLiteral("host"), launch.value(QStringLiteral("Host")).toString(QStringLiteral("127.0.0.1"))},
        {QStringLiteral("port"), launch.value(QStringLiteral("Port")).toInt(8188)},
        {QStringLiteral("device"), launch.value(QStringLiteral("Device")).toString(QStringLiteral("auto"))},
        {QStringLiteral("vramMode"), launch.value(QStringLiteral("VramMode")).toString(QStringLiteral("auto"))},
        {QStringLiteral("attention"), launch.value(QStringLiteral("Attention")).toString(QStringLiteral("auto"))},
        {QStringLiteral("precision"), launch.value(QStringLiteral("Precision")).toString(QStringLiteral("auto"))},
        {QStringLiteral("previewMethod"), launch.value(QStringLiteral("PreviewMethod")).toString(QStringLiteral("none"))},
        {QStringLiteral("vaePrecision"), launch.value(QStringLiteral("VaePrecision")).toString(QStringLiteral("auto"))},
        {QStringLiteral("unetPrecision"), launch.value(QStringLiteral("UnetPrecision")).toString(QStringLiteral("auto"))},
        {QStringLiteral("extraModelPaths"), launch.value(QStringLiteral("ExtraModelPaths")).toString()},
        {QStringLiteral("inputDirectory"), launch.value(QStringLiteral("InputDirectory")).toString()},
        {QStringLiteral("outputDirectory"), launch.value(QStringLiteral("OutputDirectory")).toString()},
        {QStringLiteral("tempDirectory"), launch.value(QStringLiteral("TempDirectory")).toString()},
        {QStringLiteral("extraArguments"), launch.value(QStringLiteral("ExtraArguments")).toVariant()},
        {QStringLiteral("disableCudaMalloc"), launch.value(QStringLiteral("DisableCudaMalloc")).toBool()},
        {QStringLiteral("disableSmartMemory"), launch.value(QStringLiteral("DisableSmartMemory")).toBool()},
        {QStringLiteral("deterministic"), launch.value(QStringLiteral("Deterministic")).toBool()},
        {QStringLiteral("enableCors"), launch.value(QStringLiteral("EnableCors")).toBool()},
        {QStringLiteral("disableCustomNodes"), launch.value(QStringLiteral("DisableCustomNodes")).toBool()},
    };
    const QVariantMap settingsMap{
        {QStringLiteral("autoOpenBrowser"), m_settings.value(QStringLiteral("AutoOpenBrowser")).toBool(true)},
        {QStringLiteral("autoUpdatePlugins"), m_settings.value(QStringLiteral("AutoUpdatePlugins")).toBool(true)},
        {QStringLiteral("browserPath"), m_settings.value(QStringLiteral("BrowserPath")).toString()},
        {QStringLiteral("launchDestination"), m_settings.value(QStringLiteral("LaunchDestination")).toString(QStringLiteral("canvas"))},
        {QStringLiteral("network"), QVariantMap{
            {QStringLiteral("proxyAddress"), network.value(QStringLiteral("ProxyAddress")).toString()},
            {QStringLiteral("pipIndexUrl"), network.value(QStringLiteral("PipIndexUrl")).toString(QStringLiteral("https://pypi.org/simple"))},
            {QStringLiteral("gitMirrorPrefix"), network.value(QStringLiteral("GitMirrorPrefix")).toString()},
            {QStringLiteral("huggingFaceEndpoint"), network.value(QStringLiteral("HuggingFaceEndpoint")).toString()},
        }},
    };
    const QJsonObject configuredMirrors =
        cj::network::MirrorRouter::configuredChoices(network);
    QVariantMap mirrors;
    for (const QString& channel : {QStringLiteral("git"), QStringLiteral("files"),
                                   QStringLiteral("plugins"), QStringLiteral("launcher"),
                                   QStringLiteral("kernel"), QStringLiteral("torch"),
                                   QStringLiteral("cuda"), QStringLiteral("models"),
                                   QStringLiteral("python"), QStringLiteral("pip")}) {
        QVariantList sources;
        for (const cj::network::Source& source :
             cj::network::MirrorRouter::catalog(channel)) {
            sources.append(QVariantMap{
                {QStringLiteral("name"), source.name},
                {QStringLiteral("key"), source.key},
            });
        }
        mirrors.insert(channel, QVariantMap{
            {QStringLiteral("choice"),
             configuredMirrors.value(channel).toString(QStringLiteral("auto"))},
            {QStringLiteral("sources"), sources},
        });
    }
    const QString statusText = !m_status.isEmpty()
        ? m_status
        : (m_profile.isEmpty() ? QStringLiteral("请先添加 ComfyUI 环境。")
                               : QStringLiteral("Native 后端已就绪。"));
    const QVariantMap state{
        {QStringLiteral("appVersion"), QStringLiteral(CJ_LAUNCHER_VERSION)},
        {QStringLiteral("theme"), theme},
        {QStringLiteral("status"), statusText},
        {QStringLiteral("running"), m_running},
        {QStringLiteral("launchState"), m_launchState},
        {QStringLiteral("taskBusy"), busy},
        {QStringLiteral("comfyAddress"), m_comfyAddress.isEmpty() ? QVariant{} : QVariant(m_comfyAddress)},
        {QStringLiteral("currentProfileId"), profileId},
        {QStringLiteral("profiles"), profiles},
        {QStringLiteral("environment"), m_profile.isEmpty() ? QVariant{} : QVariant(environment)},
        {QStringLiteral("launch"), launchMap},
        {QStringLiteral("settings"), settingsMap},
        {QStringLiteral("launchDestination"), settingsMap.value(QStringLiteral("launchDestination"))},
        {QStringLiteral("mirrors"), mirrors},
        {QStringLiteral("tela"), QVariantMap{}},
        {QStringLiteral("versions"), m_versions},
        {QStringLiteral("plugins"), m_plugins},
        {QStringLiteral("packages"), m_packages},
        {QStringLiteral("componentPages"), m_componentPages},
        {QStringLiteral("attention"), m_attention},
        {QStringLiteral("canRollbackComponents"), m_settings.value("PreviousComponents").toObject().contains(profileId)},
        {QStringLiteral("diagnostics"), m_diagnostics},
        {QStringLiteral("logs"), m_logs},
        {QStringLiteral("launcherUpdate"), m_update ? m_update->state() : QVariantMap{}},
        {QStringLiteral("requiredPluginName"), QStringLiteral("ComfyUI-ChuangJie")},
        {QStringLiteral("progress"), m_progress},
        {QStringLiteral("extensions"), m_extensions},
        {QStringLiteral("environmentSnapshot"), m_environmentSnapshot},
        {QStringLiteral("backendLabel"), label()},
    };
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("snapshot")}, {QStringLiteral("state"), state}});
}

void NativeLauncherBackend::execute(const QString& command, const QVariantMap& payload)
{
    if (m_shutdownRequested) return;
    if (command == QStringLiteral("launcher.start")) {
        startLaunch();
        return;
    }
    if (command == QStringLiteral("launcher.checkUpdate")) {
        if (!m_update) {
            emitToast(QStringLiteral("更新服务尚未初始化。"), true,
                      QStringLiteral("update_unavailable"), command);
            return;
        }
        const QString action = payload.value(QStringLiteral("action"), QStringLiteral("check")).toString();
        if (action == QStringLiteral("install")) {
            requestLauncherUpdateInstall();
        } else {
            m_update->execute(payload, m_settings);
        }
        return;
    }
    if (command == QStringLiteral("launcher.stop") || command == QStringLiteral("console.stop")) {
        if (m_launchPending) {
            if (!m_launchRequestId.isEmpty()) {
                cancelNativeTask(m_launchRequestId, m_launchOperationId);
            }
            m_stopRequested = true;
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                                {QStringLiteral("message"), QStringLiteral("正在取消 ComfyUI 启动…")},
                                {QStringLiteral("launchState"), QStringLiteral("Stopping")},
                                {QStringLiteral("running"), false}, {QStringLiteral("taskBusy"), true}});
            emitProgressDone();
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
        emitProgressDone();
        stopAndRelease();
        return;
    }
    if (command == QStringLiteral("settings.setTheme")) {
        const QString theme = canonicalTheme(payload.value(QStringLiteral("theme")).toString());
        if (theme.isEmpty()) {
            rejectSetting(QStringLiteral("主题选项无效。"), QStringLiteral("invalid_payload"), payload);
            return;
        }
        QJsonObject candidate = m_settings;
        candidate.insert(QStringLiteral("Theme"), theme);
        QString error;
        if (!saveSettings(candidate, error)) {
            rejectSetting(error, QStringLiteral("config_save_failed"), payload);
            return;
        }
        m_settings = candidate;
        publishSnapshot();
        return;
    }
    if (command == QStringLiteral("settings.setValue")) {
        const QString scope = payload.value(QStringLiteral("scope")).toString();
        const QString name = payload.value(QStringLiteral("name")).toString();
        const QVariant value = payload.value(QStringLiteral("value"));
        QJsonObject candidate = m_settings;
        QString savedValue = value.toString();
        if (scope == QStringLiteral("app")) {
            if (name == QStringLiteral("autoOpenBrowser")
                || name == QStringLiteral("autoUpdatePlugins")) {
                candidate.insert(name == QStringLiteral("autoOpenBrowser")
                                     ? QStringLiteral("AutoOpenBrowser")
                                     : QStringLiteral("AutoUpdatePlugins"),
                                 value.toBool());
                savedValue = value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
            } else if (name == QStringLiteral("launchDestination")) {
                candidate.insert(QStringLiteral("LaunchDestination"), value.toString());
            } else if (name == QStringLiteral("browserPath")) {
                candidate.insert(QStringLiteral("BrowserPath"), value.toString());
            } else if (name == QStringLiteral("proxyAddress")
                       || name == QStringLiteral("pipIndexUrl")
                       || name == QStringLiteral("gitMirrorPrefix")
                       || name == QStringLiteral("huggingFaceEndpoint")) {
                QJsonObject network = candidate.value(QStringLiteral("Network")).toObject();
                QString networkValue = value.toString();
                if (name == QStringLiteral("pipIndexUrl")) {
                    networkValue = networkValue.trimmed();
                    if (networkValue.isEmpty())
                        networkValue = QStringLiteral("https://pypi.org/simple");
                    savedValue = networkValue;
                }
                const QHash<QString, QString> networkKeys{
                    {QStringLiteral("proxyAddress"), QStringLiteral("ProxyAddress")},
                    {QStringLiteral("pipIndexUrl"), QStringLiteral("PipIndexUrl")},
                    {QStringLiteral("gitMirrorPrefix"), QStringLiteral("GitMirrorPrefix")},
                    {QStringLiteral("huggingFaceEndpoint"), QStringLiteral("HuggingFaceEndpoint")},
                };
                network.insert(networkKeys.value(name), networkValue);
                candidate.insert(QStringLiteral("Network"), network);
            }
        } else if (scope == QStringLiteral("launch")) {
            const QString profileId = payload.value(QStringLiteral("profileId")).toString();
            if (profileId != m_settings.value(QStringLiteral("ActiveProfileId")).toString()) {
                rejectSetting(QStringLiteral("环境已切换，未将旧页面的操作应用到新环境。"),
                              QStringLiteral("identity_mismatch"), payload);
                return;
            }
            QJsonArray profiles = candidate.value(QStringLiteral("Profiles")).toArray();
            bool updated = false;
            for (qsizetype index = 0; index < profiles.size(); ++index) {
                QJsonObject profile = profiles.at(index).toObject();
                if (profile.value(QStringLiteral("Id")).toString() != profileId)
                    continue;
                QJsonObject launch = profile.value(QStringLiteral("Launch")).toObject();
                const QHash<QString, QString> textKeys{
                    {QStringLiteral("device"), QStringLiteral("Device")},
                    {QStringLiteral("vramMode"), QStringLiteral("VramMode")},
                    {QStringLiteral("attention"), QStringLiteral("Attention")},
                    {QStringLiteral("precision"), QStringLiteral("Precision")},
                    {QStringLiteral("previewMethod"), QStringLiteral("PreviewMethod")},
                    {QStringLiteral("vaePrecision"), QStringLiteral("VaePrecision")},
                    {QStringLiteral("unetPrecision"), QStringLiteral("UnetPrecision")},
                    {QStringLiteral("host"), QStringLiteral("Host")},
                    {QStringLiteral("extraModelPaths"), QStringLiteral("ExtraModelPaths")},
                    {QStringLiteral("inputDirectory"), QStringLiteral("InputDirectory")},
                    {QStringLiteral("outputDirectory"), QStringLiteral("OutputDirectory")},
                    {QStringLiteral("tempDirectory"), QStringLiteral("TempDirectory")},
                };
                const QHash<QString, QString> boolKeys{
                    {QStringLiteral("disableCudaMalloc"), QStringLiteral("DisableCudaMalloc")},
                    {QStringLiteral("disableSmartMemory"), QStringLiteral("DisableSmartMemory")},
                    {QStringLiteral("deterministic"), QStringLiteral("Deterministic")},
                    {QStringLiteral("enableCors"), QStringLiteral("EnableCors")},
                    {QStringLiteral("disableCustomNodes"), QStringLiteral("DisableCustomNodes")},
                };
                if (textKeys.contains(name)) {
                    launch.insert(textKeys.value(name), value.toString());
                } else if (boolKeys.contains(name)) {
                    launch.insert(boolKeys.value(name), value.toBool());
                    savedValue = value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
                } else if (name == QStringLiteral("port")) {
                    const int port = value.toString().trimmed().toInt();
                    launch.insert(QStringLiteral("Port"), port);
                    savedValue = QString::number(port);
                } else if (name == QStringLiteral("extraArguments")) {
                    QJsonArray arguments;
                    for (const QString& line : value.toString().split(
                             QRegularExpression(QStringLiteral("[\\r\\n]+")),
                             Qt::SkipEmptyParts)) {
                        const QString trimmed = line.trimmed();
                        if (!trimmed.isEmpty())
                            arguments.append(trimmed);
                    }
                    launch.insert(QStringLiteral("ExtraArguments"), arguments);
                    QStringList joined;
                    for (const QJsonValue& argument : arguments)
                        joined.append(argument.toString());
                    savedValue = joined.join(QLatin1Char('\n'));
                }
                profile.insert(QStringLiteral("Launch"), launch);
                profiles.replace(index, profile);
                updated = true;
                break;
            }
            if (!updated) {
                rejectSetting(QStringLiteral("活动环境不存在或无法读取。"),
                              QStringLiteral("identity_mismatch"), payload);
                return;
            }
            candidate.insert(QStringLiteral("Profiles"), profiles);
        }
        QString error;
        if (!saveSettings(candidate, error)) {
            rejectSetting(error, QStringLiteral("config_save_failed"), payload);
            return;
        }
        m_settings = candidate;
        refreshActiveProfile();
        publishSnapshot();
        const QString editId = payload.value(QStringLiteral("editId")).toString();
        if (!editId.isEmpty()) {
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("settingSaved")},
                                {QStringLiteral("editId"), editId},
                                {QStringLiteral("value"), savedValue}});
        }
        return;
    }
    if (command == QStringLiteral("environment.select")
        || command == QStringLiteral("environment.save")
        || command == QStringLiteral("environment.remove")
        || command == QStringLiteral("environment.add")) {
        const bool blocked = !m_coreQueue.isEmpty() || m_businessInFlight > 0 || m_launchPending || m_releasing || !m_sessionId.isEmpty()
            || m_running || m_launchState == QStringLiteral("Starting")
            || m_launchState == QStringLiteral("Stopping");
        if (blocked) {
            rejectEnvironment(QStringLiteral("请先停止 ComfyUI 并等待当前任务完成后再修改环境。"),
                              QStringLiteral("state_conflict"), payload);
            return;
        }
        QJsonObject candidate = m_settings;
        QJsonArray profiles = candidate.value(QStringLiteral("Profiles")).toArray();
        const QString activeId = candidate.value(QStringLiteral("ActiveProfileId")).toString();
        if (command == QStringLiteral("environment.select")) {
            const QString targetId = payload.value(QStringLiteral("id")).toString();
            bool found = false;
            for (const QJsonValue& value : profiles) {
                if (value.toObject().value(QStringLiteral("Id")).toString() == targetId) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                rejectEnvironment(QStringLiteral("所选环境不存在。"),
                                  QStringLiteral("identity_mismatch"), payload);
                return;
            }
            candidate.insert(QStringLiteral("ActiveProfileId"), targetId);
            QString error;
            if (!saveSettings(candidate, error)) {
                rejectEnvironment(error, QStringLiteral("config_save_failed"), payload);
                return;
            }
            m_settings = candidate;
            refreshActiveProfile();
            publishSnapshot();
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("environmentSelected")},
                                {QStringLiteral("profileId"), targetId}});
            emitToast(QStringLiteral("已切换环境。"), false);
            return;
        }
        if (command == QStringLiteral("environment.add")) {
            QString error;
            const QString folder = chooseEnvironmentFolder(error);
            if (folder.isEmpty()) {
                if (!error.isEmpty())
                    rejectEnvironment(error, QStringLiteral("folder_dialog_failed"), payload);
                return;
            }
            QString targetId;
            QJsonObject detected = detectEnvironmentProfile(folder);
            if (detected.isEmpty()) {
                rejectEnvironment(QStringLiteral("未找到 ComfyUI/main.py，请选择整合包根目录或 ComfyUI 目录。"),
                                  QStringLiteral("environment_not_found"), payload);
                return;
            }
            const QString comfyPath = detected.value(QStringLiteral("ComfyPath")).toString();
            for (const QJsonValue& value : profiles) {
                const QJsonObject profile = value.toObject();
                if (profile.value(QStringLiteral("ComfyPath")).toString().compare(
                        comfyPath, Qt::CaseInsensitive) == 0) {
                    targetId = profile.value(QStringLiteral("Id")).toString();
                    break;
                }
            }
            if (targetId.isEmpty()) {
                targetId = detected.value(QStringLiteral("Id")).toString();
                profiles.append(detected);
                candidate.insert(QStringLiteral("Profiles"), profiles);
            }
            candidate.insert(QStringLiteral("ActiveProfileId"), targetId);
            if (!saveSettings(candidate, error)) {
                rejectEnvironment(error, QStringLiteral("config_save_failed"), payload);
                return;
            }
            m_settings = candidate;
            refreshActiveProfile();
            publishSnapshot();
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("environmentSelected")},
                                {QStringLiteral("profileId"), targetId}});
            emitToast(QStringLiteral("已添加并切换到所选环境。"), false);
            return;
        }
        const QString profileId = payload.value(QStringLiteral("profileId")).toString();
        if (profileId != activeId) {
            rejectEnvironment(QStringLiteral("环境已切换，未将旧页面的操作应用到新环境。"),
                              QStringLiteral("identity_mismatch"), payload);
            return;
        }
        if (command == QStringLiteral("environment.save")) {
            bool updated = false;
            QJsonObject updatedProfile;
            for (qsizetype index = 0; index < profiles.size(); ++index) {
                QJsonObject profile = profiles.at(index).toObject();
                if (profile.value(QStringLiteral("Id")).toString() != profileId)
                    continue;
                const QHash<QString, QString> pathKeys{
                    {QStringLiteral("comfyPath"), QStringLiteral("ComfyPath")},
                    {QStringLiteral("rootPath"), QStringLiteral("RootPath")},
                    {QStringLiteral("pythonPath"), QStringLiteral("PythonPath")},
                    {QStringLiteral("gitPath"), QStringLiteral("GitPath")},
                };
                for (auto it = pathKeys.cbegin(); it != pathKeys.cend(); ++it) {
                    if (payload.contains(it.key()))
                        profile.insert(it.value(), payload.value(it.key()).toString());
                }
                profiles.replace(index, profile);
                updatedProfile = profile;
                updated = true;
                break;
            }
            if (!updated) {
                rejectEnvironment(QStringLiteral("活动环境不存在或无法读取。"),
                                  QStringLiteral("identity_mismatch"), payload);
                return;
            }
            candidate.insert(QStringLiteral("Profiles"), profiles);
            QString error;
            if (!saveSettings(candidate, error)) {
                rejectEnvironment(error, QStringLiteral("config_save_failed"), payload);
                return;
            }
            m_settings = candidate;
            refreshActiveProfile();
            publishSnapshot();
            const QString editId = payload.value(QStringLiteral("editId")).toString();
            if (!editId.isEmpty()) {
                emit eventReceived({
                    {QStringLiteral("type"), QStringLiteral("environmentSaved")},
                    {QStringLiteral("editId"), editId},
                    {QStringLiteral("profileId"), profileId},
                    {QStringLiteral("paths"), QVariantMap{
                        {QStringLiteral("comfyPath"), updatedProfile.value(QStringLiteral("ComfyPath")).toString()},
                        {QStringLiteral("pythonPath"), updatedProfile.value(QStringLiteral("PythonPath")).toString()},
                        {QStringLiteral("gitPath"), updatedProfile.value(QStringLiteral("GitPath")).toString()},
                    }},
                });
            }
            emitToast(QStringLiteral("环境路径已保存。"), false);
            return;
        }
        if (command == QStringLiteral("environment.remove")) {
            bool removed = false;
            for (qsizetype index = 0; index < profiles.size(); ++index) {
                if (profiles.at(index).toObject().value(QStringLiteral("Id")).toString() == profileId) {
                    profiles.removeAt(index);
                    removed = true;
                    break;
                }
            }
            if (!removed) {
                rejectEnvironment(QStringLiteral("活动环境不存在或已移除。"),
                                  QStringLiteral("identity_mismatch"), payload);
                return;
            }
            const QString nextId = profiles.isEmpty()
                ? QString{} : profiles.at(0).toObject().value(QStringLiteral("Id")).toString();
            candidate.insert(QStringLiteral("Profiles"), profiles);
            candidate.insert(QStringLiteral("ActiveProfileId"),
                             nextId.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(nextId));
            QString error;
            if (!saveSettings(candidate, error)) {
                rejectEnvironment(error, QStringLiteral("config_save_failed"), payload);
                return;
            }
            m_settings = candidate;
            refreshActiveProfile();
            publishSnapshot();
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("environmentSelected")},
                                {QStringLiteral("profileId"), nextId}});
            emitToast(QStringLiteral("已移除环境配置。"), false);
            return;
        }
    }
    if (command == QStringLiteral("settings.reset")) {
        const QString profileId = payload.value(QStringLiteral("profileId")).toString();
        if (profileId != m_settings.value(QStringLiteral("ActiveProfileId")).toString()) {
            rejectSetting(QStringLiteral("环境已切换，未将旧页面的操作应用到新环境。"),
                          QStringLiteral("identity_mismatch"), payload);
            return;
        }
        if (m_launchPending || m_releasing || m_running || m_launchState == QStringLiteral("Starting")
            || m_launchState == QStringLiteral("Stopping") || !m_sessionId.isEmpty()) {
            rejectSetting(QStringLiteral("请先停止 ComfyUI 再恢复默认启动参数。"),
                          QStringLiteral("state_conflict"), payload);
            return;
        }
        QJsonObject candidate = m_settings;
        QJsonArray profiles = candidate.value(QStringLiteral("Profiles")).toArray();
        bool updated = false;
        for (qsizetype index = 0; index < profiles.size(); ++index) {
            QJsonObject profile = profiles.at(index).toObject();
            if (profile.value(QStringLiteral("Id")).toString() == profileId) {
                profile.insert(QStringLiteral("Launch"), launchDefaults());
                profiles.replace(index, profile);
                updated = true;
                break;
            }
        }
        if (!updated) {
            rejectSetting(QStringLiteral("活动环境不存在或无法读取。"),
                          QStringLiteral("identity_mismatch"), payload);
            return;
        }
        candidate.insert(QStringLiteral("Profiles"), profiles);
        QString error;
        if (!saveSettings(candidate, error)) {
            rejectSetting(error, QStringLiteral("config_save_failed"), payload);
            return;
        }
        m_settings = candidate;
        refreshActiveProfile();
        publishSnapshot();
        emit eventReceived({{QStringLiteral("type"), QStringLiteral("launchSettingsReset")},
                            {QStringLiteral("profileId"), profileId}});
        emitToast(QStringLiteral("已恢复默认启动参数。"), false);
        return;
    }
    if (command == QStringLiteral("settings.openData")) {
        openFolderPath(m_dataRoot);
        return;
    }
    if (command == QStringLiteral("settings.showLaunchCommand")) {
        if (m_profile.isEmpty()) {
            emitToast(QStringLiteral("没有已配置的活动 ComfyUI 环境。"), true);
            return;
        }
        const QJsonObject launch = m_profile.value(QStringLiteral("Launch")).toObject();
        const QString host = launch.value(QStringLiteral("Host")).toString(QStringLiteral("127.0.0.1"));
        const int port = launch.value(QStringLiteral("Port")).toInt(8188);
        QStringList commandLine;
        commandLine.append(quotedArgument(m_profile.value(QStringLiteral("PythonPath")).toString()));
        for (const QString& argument : launchArguments(launch, host, port))
            commandLine.append(quotedArgument(argument));
        emitToast(commandLine.join(QLatin1Char(' ')), false);
        return;
    }
    if (command == QStringLiteral("console.clear")) {
        m_logs.clear();
        emit eventReceived({{QStringLiteral("type"), QStringLiteral("logs")},
                            {QStringLiteral("logs"), QStringList{}}});
        return;
    }
    if (command == QStringLiteral("console.save")) {
        saveConsoleLogs(QUrl::fromEncoded(payload.value(QStringLiteral("destination")).toString().toUtf8(),
                                          QUrl::StrictMode));
        return;
    }
    if (command == QStringLiteral("console.cancel") || command == QStringLiteral("progress.cancel")) {
        const QString requestId = payload.value("requestId").toString();
        const QString operationId = payload.value("operationId").toString();
        if (!m_coreQueue.isEmpty() && !m_launchPending) {
            const auto current = requestId.isEmpty() ? m_coreQueue.first() : requestId;
            if (const auto token = m_coreRequests.value(current)) token->store(true);
            cancelNativeTask(current, operationId);
            return;
        }
        if (!requestId.isEmpty() || !operationId.isEmpty()) {
            cancelNativeTask(requestId, operationId);
            return;
        }
        if (m_launchPending) {
            if (!m_launchRequestId.isEmpty()) {
                cancelNativeTask(m_launchRequestId, m_launchOperationId);
            }
            m_stopRequested = true;
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                                {QStringLiteral("message"), QStringLiteral("正在取消 ComfyUI 启动…")},
                                {QStringLiteral("launchState"), QStringLiteral("Stopping")},
                                {QStringLiteral("running"), false}, {QStringLiteral("taskBusy"), true}});
            emitProgressDone();
            return;
        }
        if (!m_sessionId.isEmpty()) {
            m_stopRequested = true;
            emitProgressDone();
            stopAndRelease();
            return;
        }
        emitToast(QStringLiteral("当前没有可取消的任务。"), false);
        return;
    }
    if (command == QStringLiteral("folder.open")) {
        const QString folder = payload.value(QStringLiteral("folder")).toString();
        const QString installationRoot = m_paths.installationRoot;
        QString path;
        if (folder == QStringLiteral("output")) {
            path = QDir(installationRoot).filePath(QStringLiteral("materials/output_images"));
        } else if (folder == QStringLiteral("outputMedia")) {
            path = QDir(installationRoot).filePath(QStringLiteral("materials/output_media"));
        } else if (folder == QStringLiteral("mods") || folder.startsWith(QStringLiteral("mods\\"))) {
            path = QDir(installationRoot).filePath(folder);
        } else if (!m_profile.isEmpty()) {
            if (folder == QStringLiteral("root"))
                path = m_profile.value(QStringLiteral("RootPath")).toString();
            else if (folder == QStringLiteral("custom_nodes"))
                path = QDir(m_profile.value(QStringLiteral("ComfyPath")).toString()).filePath(QStringLiteral("custom_nodes"));
            else if (folder == QStringLiteral("input"))
                path = QDir(m_profile.value(QStringLiteral("ComfyPath")).toString()).filePath(QStringLiteral("input"));
        }
        if (path.isEmpty()) {
            emitToast(QStringLiteral("未找到对应文件夹，请先配置 ComfyUI 环境。"), true);
            return;
        }
        if (folder == QStringLiteral("output") || folder == QStringLiteral("outputMedia")
            || folder == QStringLiteral("mods") || folder.startsWith(QStringLiteral("mods\\")))
            QDir().mkpath(path);
        openFolderPath(path);
        return;
    }
    if (command == QStringLiteral("extensions.open")) {
        const QString path = m_paths.extensionsRoot;
        QDir().mkpath(path);
        openFolderPath(path);
        return;
    }
    if (command == QStringLiteral("launcher.openComfy")) {
        if (m_running && !m_comfyAddress.isEmpty()) {
            openComfyAddress();
        } else {
            emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                                {QStringLiteral("message"), QStringLiteral("请先启动 ComfyUI。")}});
            emitToast(QStringLiteral("请先启动 ComfyUI。"), false);
        }
        return;
    }
    if (command == QStringLiteral("device.status")) {
        postDeviceStatus();
        return;
    }
    if (command == QStringLiteral("mirrors.save")) {
        const QString id = payload.value(QStringLiteral("id")).toString();
        const QString choice = payload.value(QStringLiteral("choice")).toString();
        static const QStringList channels = {
            QStringLiteral("git"), QStringLiteral("files"), QStringLiteral("plugins"),
            QStringLiteral("launcher"), QStringLiteral("kernel"), QStringLiteral("torch"),
            QStringLiteral("cuda"), QStringLiteral("models"), QStringLiteral("python"),
            QStringLiteral("pip"),
        };
        bool validChoice = choice == QStringLiteral("auto")
            || choice == QStringLiteral("official");
        if (!validChoice && choice.startsWith(QStringLiteral("https://"))) {
            const QUrl url(choice, QUrl::StrictMode);
            validChoice = url.isValid() && url.scheme() == QStringLiteral("https")
                && !url.host().isEmpty() && url.userInfo().isEmpty()
                && url.query().isEmpty() && url.fragment().isEmpty();
        }
        if (!validChoice && channels.contains(id)) {
            for (const cj::network::Source& source :
                 cj::network::MirrorRouter::catalog(id)) {
                if (source.key == choice) {
                    validChoice = true;
                    break;
                }
            }
        }
        if (!channels.contains(id) || !validChoice) {
            emitToast(QStringLiteral("镜像通道或选项无效。"), true,
                      QStringLiteral("invalid_payload"), command);
            return;
        }
        QJsonObject candidate = m_settings;
        QJsonObject network = candidate.value(QStringLiteral("Network")).toObject();
        QJsonObject mirrors = cj::network::MirrorRouter::configuredChoices(network);
        mirrors.insert(id, choice);
        network.insert(QStringLiteral("Mirrors"), mirrors);
        candidate.insert(QStringLiteral("Network"), network);
        QString error;
        if (!saveSettings(candidate, error)) {
            emitToast(error, true, QStringLiteral("config_save_failed"), command);
            return;
        }
        m_settings = candidate;
        publishSnapshot();
        emitToast(QStringLiteral("已保存镜像设置。"), false);
        return;
    }
    if (command == QStringLiteral("plugins.cancelSwitch")) {
        if (const auto token = m_coreRequests.value(m_pluginVersionRequest)) {
            token->store(true);
            cancelNativeTask(m_pluginVersionRequest);
        }
        return;
    }
    if (isNativeCoreCommand(command)) {
        handleCoreCommand(command, payload);
        return;
    }
    if (command.startsWith(QStringLiteral("ai.")) || command.startsWith(QStringLiteral("tela."))
        || command == QStringLiteral("lora.request") || command == QStringLiteral("materials.request")
        || command == QStringLiteral("shares.request") || command == QStringLiteral("output.request")
        || command == QStringLiteral("models.move")
        || (command.startsWith(QStringLiteral("extensions.")) && command != QStringLiteral("extensions.open"))) {
        handleBusinessCommand(command, payload);
        return;
    }
    rejectUnsupported(command, payload);
}

void NativeLauncherBackend::drainNativeEvents()
{
    if (!m_library || m_library->invokeFunction == nullptr) return;
    for (int count = 0; count < 200; ++count) {
        const QJsonObject event = m_library->pollEvent();
        if (event.isEmpty()) break;
        observeNativeEvent(event);
        forwardNativeEvent(event);
    }
}

void NativeLauncherBackend::observeNativeEvent(const QJsonObject& event)
{
    const QString type = event.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("versions") || type == QStringLiteral("kernelVersions")) {
        const QJsonArray items = event.value(QStringLiteral("items")).toArray();
        if (event.contains(QStringLiteral("items"))) m_versions = items.toVariantList();
    } else if (type == QStringLiteral("plugins")) {
        if (event.contains(QStringLiteral("plugins"))) {
            m_plugins = event.value(QStringLiteral("plugins")).toArray().toVariantList();
        }
    } else if (type == QStringLiteral("packages") || type == QStringLiteral("packageResult")) {
        if (event.contains(QStringLiteral("packages"))) {
            m_packages = event.value(QStringLiteral("packages")).toArray().toVariantList();
        }
    } else if (type == QStringLiteral("components")) {
        const QString component = event.value(QStringLiteral("component")).toString();
        if (!component.isEmpty()) {
            m_componentPages.insert(component, event.toVariantMap());
        }
    } else if (type == QStringLiteral("attention")) {
        m_attention = event.toVariantMap();
    } else if (type == QStringLiteral("diagnostics")) {
        if (event.contains(QStringLiteral("items"))) {
            m_diagnostics = event.value(QStringLiteral("items")).toArray().toVariantList();
        }
    } else if (type == QStringLiteral("extensions")) {
        const QJsonValue extensions = event.value(QStringLiteral("extensions"));
        if (extensions.isArray()) m_extensions = extensions.toArray().toVariantList();
    } else if (type == QStringLiteral("mirrorResults")) {
        const QJsonValue samples = event.value(QStringLiteral("samples"));
        if (samples.isArray()) m_mirrorSamples = samples.toArray().toVariantList();
    } else if (type == QStringLiteral("mirrorDone")) {
        const QJsonValue samples = event.contains(QStringLiteral("samples"))
            ? event.value(QStringLiteral("samples")) : event.value(QStringLiteral("results"));
        if (samples.isArray()) m_mirrorSamples = samples.toArray().toVariantList();
    } else if (type == QStringLiteral("environmentSnapshot")) {
        m_environmentSnapshot = event.toVariantMap();
    }
}

void NativeLauncherBackend::forwardNativeEvent(const QJsonObject& event)
{
    if (m_destroying->load()) return;
    const QString type = event.value(QStringLiteral("type")).toString();
    if (type == "progress") {
        const auto id = event.value("requestId").toString();
        if (!m_coreRequests.contains(id)) return;
        m_progress = event.toVariantMap();
        m_progress.insert("operation", id);
        m_progress.insert("title", event.value("title").toString("处理环境任务"));
        m_progress.insert("detail", event.value("detail").toString(event.value("message").toString(event.value("stage").toString())));
        m_progress.insert("cancellable", true);
        emit eventReceived(m_progress);
        return;
    }
    if (type == QStringLiteral("extension.log") || type == QStringLiteral("log")) {
        const QString message = event.value("message").toString(event.value("line").toString());
        if (!message.isEmpty()) {
            appendLogLines({QJsonObject{{QStringLiteral("text"), message}}});
        }
        return;
    }
    if (type == QStringLiteral("aiConfigs") && event.value(QStringLiteral("ok")).toBool()
        && event.value(QStringLiteral("operation")).toString() == QStringLiteral("ai.configs.save")) {
        if (loadSettings()) publishSnapshot();
    }
    emit eventReceived(event.toVariantMap());
}

void NativeLauncherBackend::handleBusinessCommand(const QString& command,
                                                  const QVariantMap& payload)
{
    if (!ready()) {
        emitToast(m_startupError, true, QStringLiteral("native_unavailable"), command,
                  payload.value(QStringLiteral("requestId")).toString());
        return;
    }
    QString requestId;
    const auto request = nativeRequestEnvelope(command, payload, &requestId);

    // Cancellation must reach the route while the blocking call is still
    // running, so it bypasses the single-worker queue.
    if (command == QStringLiteral("tela.cancel") || command == QStringLiteral("extensions.cancel")) {
        const QJsonObject response = invoke(request);
        finishBusinessCommand(command, requestId, response);
        return;
    }

    ++m_businessInFlight;
    auto library = m_library;
    auto destroying = m_destroying;
    QPointer<NativeLauncherBackend> self(this);
    m_businessPool.start([library, destroying, self, command, requestId, request, closing = m_closing] {
        if (destroying->load()) return;
        const auto response = closing->load() ? QJsonObject{} : library->call(request);
        if (!self || destroying->load()) return;
        QMetaObject::invokeMethod(self, [self, command, requestId, response] {
            if (!self) return;
            --self->m_businessInFlight;
            if (!self->m_shutdownRequested) self->finishBusinessCommand(command, requestId, response);
            self->maybeCompleteShutdown();
        }, Qt::QueuedConnection);
    });
}

bool NativeLauncherBackend::isNativeCoreCommand(const QString& command) const
{
    return cj::native::desktopCommands().contains(command);
}

QJsonObject NativeLauncherBackend::nativeRequestEnvelope(
    const QString& command, const QVariantMap& payload, QString* requestId) const
{
    QString effectiveRequestId = payload.value(QStringLiteral("requestId")).toString();
    if (effectiveRequestId.isEmpty()) {
        effectiveRequestId = QUuid::createUuid().toString(QUuid::Id128);
    }
    if (requestId != nullptr) *requestId = effectiveRequestId;
    QJsonObject request{
        {QStringLiteral("op"), command},
        {QStringLiteral("requestId"), effectiveRequestId},
        {QStringLiteral("payload"), QJsonObject::fromVariantMap(payload)},
    };
    const QString operationId = payload.value(QStringLiteral("operationId")).toString();
    if (!operationId.isEmpty()) request.insert(QStringLiteral("operationId"), operationId);
    QString profileId = payload.value(QStringLiteral("profileId")).toString();
    if (profileId.isEmpty()) profileId = m_profile.value(QStringLiteral("Id")).toString();
    if (!profileId.isEmpty()) request.insert(QStringLiteral("profileId"), profileId);
    return request;
}

void NativeLauncherBackend::handleCoreCommand(const QString& command,
                                              const QVariantMap& payload)
{
    if (!ready()) {
        emitToast(m_startupError, true, QStringLiteral("native_unavailable"), command,
                  payload.value(QStringLiteral("requestId")).toString());
        return;
    }
    QString requestId;
    QJsonObject request = nativeRequestEnvelope(command, payload, &requestId);
    request.insert(QStringLiteral("desktop"), true);
    if (m_coreRequests.contains(requestId)) {
        emitToast("该请求正在执行。", true, "busy", command, requestId);
        return;
    }
    if (command == "plugins.switch") m_pluginVersionRequest = requestId;
    if (command == QStringLiteral("plugins.confirmSwitch")
        && !payload.contains(QStringLiteral("plugin"))) {
        emitToast(QStringLiteral("缺少待切换插件名称。"), true,
                  QStringLiteral("invalid_payload"), command, requestId);
        return;
    }

    const auto token = std::make_shared<std::atomic_bool>(false);
    m_coreRequests.insert(requestId, token);
    m_coreQueue.append(requestId);
    if (command.startsWith("attention.")) m_attention.insert("loading", true);
    publishSnapshot();
    auto library = m_library;
    auto destroying = m_destroying;
    QPointer<NativeLauncherBackend> self(this);
    m_corePool.start([library, destroying, self, command, requestId, request, token] {
        if (destroying->load()) return;
        const auto response = token->load()
            ? QJsonObject{{"ok", false}, {"code", "cancelled"}, {"message", "操作已取消。"}}
            : library->call(request);
        if (!self || destroying->load()) return;
        QMetaObject::invokeMethod(self, [self, command, requestId, response] {
            if (!self) return;
            self->finishCoreCommand(command, requestId, response);
            self->maybeCompleteShutdown();
        }, Qt::QueuedConnection);
    });
}

void NativeLauncherBackend::finishCoreCommand(const QString& command,
                                              const QString& requestId,
                                              const QJsonObject& response)
{
    drainNativeEvents();
    m_coreRequests.remove(requestId);
    m_coreQueue.removeOne(requestId);
    if (m_pluginVersionRequest == requestId) m_pluginVersionRequest.clear();
    if (m_shutdownRequested) return;
    if (m_progress.value("operation").toString() == requestId) emitProgressDone();
    if (command.startsWith("attention.")) m_attention.insert("loading", false);
    if (command == "kernel.switch" || command == "kernel.installFirst" || command == "environment.create"
        || command == "packages.installTorch" || command == "attention.install"
        || (command.startsWith("components.") && command != "components.refresh")) {
        if (!loadSettings()) {
            emitToast("配置刷新失败，请重新加载环境。", true, "settings_reload_failed", command, requestId);
            return;
        }
    }
    if (response.value("ok").toBool()) observeNativeEvent(response);
    publishSnapshot();
    if (response.isEmpty()) {
        emitToast(QStringLiteral("Native 核心服务未返回有效响应。"), true,
                  QStringLiteral("native_error"), command, requestId);
        return;
    }
    if (!response.value(QStringLiteral("ok")).toBool()) {
        const QString message = response.value(QStringLiteral("message")).toString(
            response.value(QStringLiteral("error")).toString(
                QStringLiteral("Native 核心请求失败。")));
        const QString code = response.value(QStringLiteral("code")).toString(
            QStringLiteral("core_error"));
        emitToast(message, true, code, command, requestId);
        return;
    }
    forwardNativeEvent(response);
}

void NativeLauncherBackend::cancelNativeTask(const QString& requestId,
                                             const QString& operationId)
{
    if (!m_library || m_library->invokeFunction == nullptr) return;
    QJsonObject request{{QStringLiteral("op"), QStringLiteral("task.cancel")}};
    if (!requestId.isEmpty()) request.insert(QStringLiteral("requestId"), requestId);
    if (!operationId.isEmpty()) request.insert(QStringLiteral("operationId"), operationId);
    (void)m_library->call(request);
}

void NativeLauncherBackend::maybeCompleteShutdown()
{
    if (!m_shutdownRequested || m_shutdownEmitted) return;
    if (!m_coreQueue.isEmpty() || m_businessInFlight > 0 || m_launchPending
        || !m_sessionId.isEmpty() || m_releasing) {
        return;
    }
    m_shutdownEmitted = true;
    emit shutdownComplete();
}

void NativeLauncherBackend::finishBusinessCommand(const QString& command,
                                                  const QString& requestId,
                                                  const QJsonObject& response)
{
    // The route queues typed results before returning. Process those before any ABI failure.
    drainNativeEvents();
    if (response.value(QStringLiteral("type")).isString()
        || response.value(QStringLiteral("event")).isObject()) return;
    if (response.isEmpty()) {
        emitToast(QStringLiteral("Native 业务服务未返回有效响应。"), true,
                  QStringLiteral("native_error"), command, requestId);
        return;
    }
    if (!response.value(QStringLiteral("ok")).toBool()) {
        const QString message = response.value(QStringLiteral("message")).toString(
            response.value(QStringLiteral("error")).toString(QStringLiteral("Native 业务请求失败。")));
        const QString code = response.value(QStringLiteral("code")).toString(
            QStringLiteral("business_error"));
        emitToast(message, true, code, command, requestId);
        return;
    }
}

void NativeLauncherBackend::requestLauncherUpdateCheck()
{
    if (!m_update || m_skipLauncherUpdateOnce) return;
    m_updateCheckStarted = true;
    m_update->execute({{QStringLiteral("action"), QStringLiteral("check")}}, m_settings);
}

void NativeLauncherBackend::requestLauncherUpdateInstall()
{
    if (!m_update || m_shutdownRequested) return;
    if (!canApplyUpdateNow()) {
        m_update->waitForIdle();
        return;
    }
    m_update->execute({{QStringLiteral("action"), QStringLiteral("install")}}, m_settings);
}

bool NativeLauncherBackend::canApplyUpdateNow() const
{
    return !m_shutdownRequested && !m_launchPending && !m_releasing && m_sessionId.isEmpty() && !m_running
        && m_launchState == QStringLiteral("Stopped")
        && m_businessInFlight == 0 && m_coreQueue.isEmpty();
}

void NativeLauncherBackend::rejectUnsupported(const QString& command, const QVariantMap& payload)
{
    QVariantMap event{
        {QStringLiteral("type"), QStringLiteral("toast")},
        {QStringLiteral("severity"), QStringLiteral("error")},
        {QStringLiteral("code"), QStringLiteral("unsupported_command")},
        {QStringLiteral("command"), command},
        {QStringLiteral("message"), QStringLiteral("Native 后端尚未实现该页面命令：") + command},
    };
    const QString requestId = payload.value(QStringLiteral("requestId")).toString();
    if (!requestId.isEmpty()) event.insert(QStringLiteral("requestId"), requestId);
    const QString environmentId = payload.value(QStringLiteral("environmentId")).toString();
    if (!environmentId.isEmpty()) event.insert(QStringLiteral("environmentId"), environmentId);
    emit eventReceived(event);
}

void NativeLauncherBackend::rejectSetting(const QString& message, const QString& code,
                                          const QVariantMap& payload)
{
    QVariantMap event{
        {QStringLiteral("type"), QStringLiteral("settingRejected")},
        {QStringLiteral("message"), message},
        {QStringLiteral("code"), code},
    };
    const QString editId = payload.value(QStringLiteral("editId")).toString();
    if (!editId.isEmpty()) event.insert(QStringLiteral("editId"), editId);
    emit eventReceived(event);
    emitToast(message, true, code, QStringLiteral("settings.setValue"));
}

void NativeLauncherBackend::rejectEnvironment(const QString& message, const QString& code,
                                              const QVariantMap& payload)
{
    QVariantMap event{
        {QStringLiteral("type"), QStringLiteral("environmentRejected")},
        {QStringLiteral("message"), message},
        {QStringLiteral("code"), code},
    };
    const QString editId = payload.value(QStringLiteral("editId")).toString();
    if (!editId.isEmpty()) event.insert(QStringLiteral("editId"), editId);
    const QString profileId = payload.value(QStringLiteral("profileId")).toString().isEmpty()
        ? payload.value(QStringLiteral("id")).toString()
        : payload.value(QStringLiteral("profileId")).toString();
    if (!profileId.isEmpty()) event.insert(QStringLiteral("profileId"), profileId);
    emit eventReceived(event);
    emitToast(message, true, code, QStringLiteral("environment"));
}

void NativeLauncherBackend::emitToast(const QString& message, bool error,
                                      const QString& code, const QString& command,
                                      const QString& requestId)
{
    QVariantMap event{
        {QStringLiteral("type"), QStringLiteral("toast")},
        {QStringLiteral("severity"), error ? QStringLiteral("error") : QStringLiteral("info")},
        {QStringLiteral("message"), message},
    };
    if (!code.isEmpty()) event.insert(QStringLiteral("code"), code);
    if (!command.isEmpty()) event.insert(QStringLiteral("command"), command);
    if (!requestId.isEmpty()) event.insert(QStringLiteral("requestId"), requestId);
    emit eventReceived(event);
}

void NativeLauncherBackend::submitFiles(const QString& command, const QVariantMap& payload,
                                        const QStringList& localPaths)
{
    const QString requestId = payload.value(QStringLiteral("requestId")).toString();
    const bool models = command == QStringLiteral("models.move");
    if ((!models && command != QStringLiteral("tela.importAsset")) || localPaths.isEmpty()) {
        emitToast(QStringLiteral("请从本地选择模型文件或 Tela 素材。"), true,
                  QStringLiteral("invalid_payload"), command, requestId);
        return;
    }
    const QString currentId = m_profile.value(QStringLiteral("Id")).toString();
    const QString environmentId = payload.value(QStringLiteral("environmentId"), currentId).toString();
    if ((models && currentId.isEmpty()) || environmentId != currentId) {
        emitToast(QStringLiteral("环境已切换，请刷新后重新选择文件。"), true,
                  QStringLiteral("identity_mismatch"), command, requestId);
        return;
    }
    QVariantMap fields = payload;
    fields.remove(QStringLiteral("paths"));
    fields.insert(QStringLiteral("files"), localPaths);
    fields.insert(QStringLiteral("environmentId"), currentId);
    handleBusinessCommand(command, fields);
}

QJsonArray NativeLauncherBackend::fetchLogs(const std::shared_ptr<NativeLibrary>& library,
                                            const QString& sessionId, qint64& cursor, bool& ok)
{
    QJsonArray allEntries;
    ok = true;
    while (!sessionId.isEmpty()) {
        const QJsonObject response = library->call({
            {QStringLiteral("op"), QStringLiteral("launch.logs")},
            {QStringLiteral("sessionId"), sessionId},
            {QStringLiteral("cursor"), static_cast<double>(cursor)},
            {QStringLiteral("limit"), 200},
        });
        if (!response.value(QStringLiteral("ok")).toBool()) {
            ok = false;
            break;
        }
        const QJsonArray entries = response.value(QStringLiteral("entries")).toArray();
        qint64 advanced = cursor;
        const qint64 previousCursor = cursor;
        for (const QJsonValue& value : entries) {
            const QJsonObject entry = value.toObject();
            const qint64 entryCursor = static_cast<qint64>(entry.value(QStringLiteral("cursor")).toDouble());
            if (entryCursor > advanced)
                advanced = entryCursor;
            allEntries.append(entry);
        }
        cursor = advanced;
        if (entries.size() < 200 || advanced <= previousCursor)
            break;
    }
    return allEntries;
}

void NativeLauncherBackend::appendLogLines(const QJsonArray& entries)
{
    QStringList received;
    received.reserve(entries.size());
    static const QRegularExpression ansi(
        QStringLiteral(R"(\x1B(?:\[[0-?]*[ -/]*[@-~]|\][^\x07]*(?:\x07|\x1B\\)|[@-_]))"));
    for (const QJsonValue& value : entries) {
        const QJsonObject entry = value.toObject();
        const QString stream = entry.value(QStringLiteral("stream")).toString();
        QString text = entry.value(QStringLiteral("text")).toString();
        text.remove(ansi);
        text.remove(QRegularExpression(QStringLiteral(R"([\x00-\x08\x0B\x0C\x0E-\x1F\x7F])")));
        QString prefix;
        const QString upper = text.toUpper();
        if (upper.contains(QStringLiteral("[ERROR]")) || upper.contains(QStringLiteral("[FATAL]"))) {
            prefix = QStringLiteral("ERROR ");
        } else if (upper.contains(QStringLiteral("[WARNING]")) || upper.contains(QStringLiteral("[WARN]"))) {
            prefix = QStringLiteral("WARNING ");
        } else if (upper.contains(QStringLiteral("[INFO]"))) {
            prefix = QStringLiteral("INFO ");
        } else {
            prefix = stream == QStringLiteral("stderr")
                ? QStringLiteral("STDERR ") : QStringLiteral("INFO ");
        }
        const QString line = prefix + text;
        m_logs.append(line);
        received.append(line);
        if (m_logs.size() > 10000)
            m_logs.removeFirst();
        emit eventReceived({
            {QStringLiteral("type"), QStringLiteral("log")},
            {QStringLiteral("line"), line},
        });
    }
    appendDailyLog(received);
}

void NativeLauncherBackend::emitProgressDone()
{
    const QString operation = m_progress.value(QStringLiteral("operation")).toString();
    m_progress.clear();
    if (!operation.isEmpty()) {
        emit eventReceived({{QStringLiteral("type"), QStringLiteral("progressDone")},
                            {QStringLiteral("operation"), operation}});
    }
}

void NativeLauncherBackend::updateProgress(int percent, const QString& detail, bool cancellable)
{
    m_progress = QVariantMap{
        {QStringLiteral("operation"), QStringLiteral("initialization")},
        {QStringLiteral("title"), QStringLiteral("启动 ComfyUI")},
        {QStringLiteral("detail"), detail},
        {QStringLiteral("percent"), percent},
        {QStringLiteral("cancellable"), cancellable},
    };
    QVariantMap event = m_progress;
    event.insert(QStringLiteral("type"), QStringLiteral("progress"));
    emit eventReceived(event);
}

void NativeLauncherBackend::maybeOpenAfterLaunch()
{
    if (!m_settings.value(QStringLiteral("AutoOpenBrowser")).toBool(true))
        return;
    if (m_settings.value(QStringLiteral("LaunchDestination")).toString(QStringLiteral("canvas"))
        == QStringLiteral("browser")) {
        openComfyAddress();
    } else {
        emit eventReceived({{QStringLiteral("type"), QStringLiteral("navigate")},
                            {QStringLiteral("page"), QStringLiteral("canvas")}});
        emit eventReceived({{QStringLiteral("type"), QStringLiteral("canvas.select")},
                            {QStringLiteral("tab"), QStringLiteral("comfy")}});
    }
}

void NativeLauncherBackend::openComfyAddress()
{
    if (m_comfyAddress.isEmpty()) {
        emitToast(QStringLiteral("请先启动 ComfyUI。"), false);
        return;
    }
    const QString browserPath = m_settings.value(QStringLiteral("BrowserPath")).toString().trimmed();
    if (!browserPath.isEmpty() && QFileInfo(browserPath).isFile()) {
        if (QProcess::startDetached(browserPath, {m_comfyAddress}))
            return;
        emitToast(QStringLiteral("无法用配置的浏览器打开，将使用系统默认浏览器。"), true,
                  QStringLiteral("browser_open_failed"));
    }
    if (!QDesktopServices::openUrl(QUrl(m_comfyAddress)))
        emitToast(QStringLiteral("无法打开 ComfyUI 地址。"), true, QStringLiteral("browser_open_failed"));
}

void NativeLauncherBackend::startLaunch()
{
    if (!ready() || m_profile.isEmpty()) {
        fail(ready() ? QStringLiteral("没有已配置的活动 ComfyUI 环境。") : m_startupError);
        return;
    }
    if (m_launchPending || m_releasing || !m_sessionId.isEmpty()) return;
    if (!m_coreQueue.isEmpty()) {
        emitToast("请等待环境任务完成。", true, "busy", "launcher.start");
        return;
    }
    const QString profileId = m_profile.value(QStringLiteral("Id")).toString();
    m_launchRequestId = QUuid::createUuid().toString(QUuid::Id128);
    m_launchOperationId = QStringLiteral("launch-") + m_launchRequestId;
    const QJsonObject network = m_settings.value(QStringLiteral("Network")).toObject();
    QJsonObject body{
        {QStringLiteral("profileId"), profileId},
        {QStringLiteral("settingsPath"), m_settingsPath},
        {QStringLiteral("launcherRoot"), m_paths.installationRoot},
        {QStringLiteral("network"), network},
    };
    const QJsonObject request{
        {QStringLiteral("op"), QStringLiteral("launch.start")},
        {QStringLiteral("requestId"), m_launchRequestId},
        {QStringLiteral("operationId"), m_launchOperationId},
        {QStringLiteral("profileId"), profileId},
        {QStringLiteral("settingsPath"), m_settingsPath},
        {QStringLiteral("payload"), body},
    };
    m_launchPending = true;
    m_stopRequested = false;
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                        {QStringLiteral("message"), QStringLiteral("正在启动 ComfyUI…")},
                        {QStringLiteral("launchState"), QStringLiteral("Starting")},
                        {QStringLiteral("running"), false}, {QStringLiteral("taskBusy"), true}});
    updateProgress(8, QStringLiteral("正在启动 ComfyUI…"), true);
    auto library = m_library;
    auto destroying = m_destroying;
    QPointer<NativeLauncherBackend> self(this);
    m_workerPool.start([library, destroying, self, request] {
        const QJsonObject response = library->call(request);
        if (!response.value(QStringLiteral("ok")).toBool()) {
            if (!self || destroying->load()) return;
            QMetaObject::invokeMethod(self, [self, response] {
                if (!self) return;
                self->m_launchPending = false;
                self->emitProgressDone();
                const QString code = response.value(QStringLiteral("code")).toString();
                if (code == QStringLiteral("cancelled") || self->m_stopRequested) {
                    self->m_launchRequestId.clear();
                    self->m_launchOperationId.clear();
                    self->m_launchState = QStringLiteral("Stopped");
                    self->m_running = false;
                    self->m_status = QStringLiteral("已取消 ComfyUI 启动。");
                    emit self->eventReceived({
                        {QStringLiteral("type"), QStringLiteral("status")},
                        {QStringLiteral("message"), self->m_status},
                        {QStringLiteral("launchState"), QStringLiteral("Stopped")},
                        {QStringLiteral("running"), false},
                        {QStringLiteral("taskBusy"), false},
                        {QStringLiteral("comfyAddress"), QVariant{}},
                    });
                    self->maybeCompleteShutdown();
                } else {
                    self->fail(response.value(QStringLiteral("message")).toString(
                        QStringLiteral("Native 启动失败。")));
                }
                self->maybeCompleteShutdown();
            }, Qt::QueuedConnection);
            return;
        }
        if (!self || destroying->load()) {
            const QString orphanSession = response.value(QStringLiteral("sessionId")).toString();
            if (!orphanSession.isEmpty()) {
                library->call({{QStringLiteral("op"), QStringLiteral("launch.stop")},
                               {QStringLiteral("sessionId"), orphanSession}});
                qint64 cursor = 0;
                bool ignored = false;
                Q_UNUSED(fetchLogs(library, orphanSession, cursor, ignored));
                library->call({{QStringLiteral("op"), QStringLiteral("launch.release")},
                               {QStringLiteral("sessionId"), orphanSession}});
            }
            return;
        }
        QMetaObject::invokeMethod(self, [self, response] {
            if (!self) return;
            self->m_launchPending = false;
            self->m_launchRequestId.clear();
            self->m_launchOperationId.clear();
            const QString sessionId = response.value(QStringLiteral("sessionId")).toString();
            if (sessionId.isEmpty()) {
                self->fail(QStringLiteral("Native 启动响应缺少会话标识。"));
                self->maybeCompleteShutdown();
                return;
            }
            self->m_sessionId = sessionId;
            self->m_logCursor = 0;
            self->applySessionStatus(response);
            if (self->m_stopRequested || self->m_shutdownRequested)
                self->stopAndRelease();
            else
                self->m_pollTimer.start();
        }, Qt::QueuedConnection);
    });
}

void NativeLauncherBackend::pollSession()
{
    if (m_sessionId.isEmpty() || m_stopRequested || m_releasing) return;
    const QJsonObject status = invoke({{QStringLiteral("op"), QStringLiteral("launch.status")},
                                       {QStringLiteral("sessionId"), m_sessionId}});
    if (!status.value(QStringLiteral("ok")).toBool()) {
        m_pollTimer.stop();
        emitToast(status.value(QStringLiteral("message")).toString(QStringLiteral("Native 会话状态读取失败。")),
                  true, QStringLiteral("native_status_failed"));
        m_stopRequested = true;
        stopAndRelease();
        return;
    }
    const QString state = status.value(QStringLiteral("state")).toString();
    const bool ended = state == QStringLiteral("failed") || state == QStringLiteral("stopped");
    if (!ended)
        applySessionStatus(status);
    const QJsonObject logs = invoke({{QStringLiteral("op"), QStringLiteral("launch.logs")},
                                     {QStringLiteral("sessionId"), m_sessionId},
                                     {QStringLiteral("cursor"), static_cast<double>(m_logCursor)},
                                     {QStringLiteral("limit"), 200}});
    if (logs.value(QStringLiteral("ok")).toBool()) {
        const QJsonArray entries = logs.value(QStringLiteral("entries")).toArray();
        for (const QJsonValue& value : entries) {
            const QJsonObject entry = value.toObject();
            m_logCursor = std::max(m_logCursor, static_cast<qint64>(entry.value(QStringLiteral("cursor")).toDouble()));
        }
        appendLogLines(entries);
    }
    if (ended) {
        m_pollTimer.stop();
        if (state == QStringLiteral("failed"))
            emitToast(status.value(QStringLiteral("errorMessage")).toString(QStringLiteral("ComfyUI 启动失败。")),
                      true, QStringLiteral("launch_failed"));
        stopAndRelease(false);
        applySessionStatus(status);
    }
}

void NativeLauncherBackend::applySessionStatus(const QJsonObject& response)
{
    const QString state = nativeState(response.value(QStringLiteral("state")).toString());
    const bool wasRunning = m_running;
    const bool wasStarting = m_launchState == QStringLiteral("Starting");
    const QString address = state == QStringLiteral("Running") ? response.value(QStringLiteral("address")).toString() : QString{};
    QString message;
    if (state == QStringLiteral("Starting")) message = QStringLiteral("正在启动 ComfyUI 并检查服务就绪状态…");
    else if (state == QStringLiteral("Running")) message = QStringLiteral("ComfyUI 服务已就绪。\n%1").arg(address);
    else if (state == QStringLiteral("Stopping")) message = QStringLiteral("正在停止 ComfyUI…");
    else if (state == QStringLiteral("Failed")) message = response.value(QStringLiteral("errorMessage")).toString(QStringLiteral("ComfyUI 启动失败。"));
    else message = QStringLiteral("ComfyUI 已停止。 ");
    m_launchState = state;
    m_running = state == QStringLiteral("Running");
    m_status = message;
    m_comfyAddress = address;
    if (state == QStringLiteral("Starting") && !wasStarting)
        updateProgress(35, message, true);
    else if (state != QStringLiteral("Starting"))
        emitProgressDone();
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                        {QStringLiteral("message"), message},
                        {QStringLiteral("launchState"), state},
                        {QStringLiteral("running"), m_running},
                        {QStringLiteral("taskBusy"), state == QStringLiteral("Starting")
                                                       || state == QStringLiteral("Stopping")
                                                       || m_releasing},
                        {QStringLiteral("comfyAddress"), address.isEmpty() ? QVariant{} : QVariant(address)}});
    if (state == QStringLiteral("Running") && !wasRunning)
        maybeOpenAfterLaunch();
}

void NativeLauncherBackend::stopAndRelease(bool stopProcess)
{
    if (m_sessionId.isEmpty() || m_launchPending || m_releasing)
        return;
    m_pollTimer.stop();
    m_releasing = true;
    const QString sessionId = m_sessionId;
    const qint64 startCursor = m_logCursor;
    auto library = m_library;
    auto destroying = m_destroying;
    QPointer<NativeLauncherBackend> self(this);
    m_workerPool.start([library, destroying, self, sessionId, startCursor, stopProcess] {
        QJsonObject stopResponse{{QStringLiteral("ok"), true}};
        if (stopProcess) {
            stopResponse = library->call({{QStringLiteral("op"), QStringLiteral("launch.stop")},
                                          {QStringLiteral("sessionId"), sessionId}});
            if (!stopResponse.value(QStringLiteral("ok")).toBool()) {
                if (!self || destroying->load()) return;
                const QString message = stopResponse.value(QStringLiteral("message"))
                    .toString(QStringLiteral("停止 Native 会话失败。"));
                QMetaObject::invokeMethod(self, [self, message] {
                    if (self) self->handleReleaseFailure(message);
                }, Qt::QueuedConnection);
                return;
            }
        }
        qint64 nextCursor = startCursor;
        bool logsOk = false;
        const QJsonArray entries = NativeLauncherBackend::fetchLogs(
            library, sessionId, nextCursor, logsOk);
        const QJsonObject released = library->call({
            {QStringLiteral("op"), QStringLiteral("launch.release")},
            {QStringLiteral("sessionId"), sessionId},
        });
        if (!self || destroying->load()) return;
        QMetaObject::invokeMethod(self, [self, sessionId, stopResponse, released,
                                         entries, nextCursor, naturalExit = !stopProcess] {
            if (self)
                self->finishRelease(sessionId, stopResponse, released, entries,
                                    nextCursor, naturalExit);
        }, Qt::QueuedConnection);
    });
}

void NativeLauncherBackend::finishRelease(const QString& sessionId,
                                          const QJsonObject& stopResponse,
                                          const QJsonObject& releaseResponse,
                                          const QJsonArray& entries,
                                          qint64 nextLogCursor,
                                          bool naturalExit)
{
    if (sessionId != m_sessionId)
        return;
    if (!releaseResponse.value(QStringLiteral("ok")).toBool()) {
        handleReleaseFailure(releaseResponse.value(QStringLiteral("message"))
                                 .toString(QStringLiteral("释放 Native 会话失败。")));
        return;
    }
    m_logCursor = std::max(m_logCursor, nextLogCursor);
    appendLogLines(entries);
    m_sessionId.clear();
    m_logCursor = 0;
    m_releasing = false;
    m_stopRequested = false;
    if (naturalExit) {
        emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                            {QStringLiteral("message"), m_status},
                            {QStringLiteral("launchState"), m_launchState},
                            {QStringLiteral("running"), false},
                            {QStringLiteral("taskBusy"), false},
                            {QStringLiteral("comfyAddress"), QVariant{}}});
    } else {
        applySessionStatus(stopResponse);
    }
    if (m_shutdownRequested && !m_shutdownEmitted) {
        maybeCompleteShutdown();
    }
}

void NativeLauncherBackend::handleReleaseFailure(const QString& message)
{
    m_releasing = false;
    m_stopRequested = false;
    emitToast(message, true, QStringLiteral("launch_release_failed"));
}

void NativeLauncherBackend::requestShutdown()
{
    m_shutdownRequested = true;
    m_stopRequested = true;
    m_closing->store(true);
    for (const auto& token : std::as_const(m_coreRequests)) token->store(true);
    if (m_update) m_update->cancel();
    if (m_library && m_library->invokeFunction != nullptr) {
        (void)m_library->call({{QStringLiteral("op"), QStringLiteral("task.cancelAll")}});
    }
    if (m_launchPending) {
        if (!m_launchRequestId.isEmpty()) {
            cancelNativeTask(m_launchRequestId, m_launchOperationId);
        }
        return;
    }
    if (!m_sessionId.isEmpty()) {
        stopAndRelease();
        return;
    }
    maybeCompleteShutdown();
}

void NativeLauncherBackend::fail(const QString& message)
{
    emitProgressDone();
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("status")},
                        {QStringLiteral("message"), message},
                        {QStringLiteral("launchState"), QStringLiteral("Failed")},
                        {QStringLiteral("running"), false}, {QStringLiteral("taskBusy"), false},
                        {QStringLiteral("comfyAddress"), QVariant{}}});
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("toast")},
                        {QStringLiteral("severity"), QStringLiteral("error")},
                        {QStringLiteral("message"), message}});
}
