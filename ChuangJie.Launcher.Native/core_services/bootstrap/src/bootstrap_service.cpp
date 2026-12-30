#include "cj/core/bootstrap.hpp"

#include "bootstrap_filesystem.hpp"
#include "cj/core/environment.hpp"
#include "cj/core/launch.hpp"
#include "cj/core/packages.hpp"
#include "cj/core/repositories_composition.hpp"
#include "network_transport.hpp"
#include "process_runner.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QLockFile>
#include <QNetworkProxy>
#include <QScopeGuard>
#include <QSet>
#include <QStandardPaths>
#include <QStringList>
#include <QTcpServer>
#include <QUuid>

#include <algorithm>
#include <mutex>
#include <thread>

#if defined(Q_OS_WIN)
#include <windows.h>
#endif

namespace cj::bootstrap {
namespace {

const QString kPythonVersion = QStringLiteral("3.13.11");
const QString kGitVersion = QStringLiteral("2.39.2.windows.1");
const QString kComfyVersion = QStringLiteral("0.46.0");
const QString kComfyCommit = QStringLiteral("a277b5bf213e8a44fa34817b7770b54f86ef4cea");
const QString kPythonUrl =
    QStringLiteral("https://www.python.org/ftp/python/3.13.11/python-3.13.11-amd64.exe");
const QString kPythonSha256 =
    QStringLiteral("30D4654B3EAC7DDFDF2682DB4C8DCB490F3055F4F33C6906D6B828F680152101");
const QString kPythonInstallerName = QStringLiteral("python-3.13.11-amd64.exe");
const QString kGitUrl =
    QStringLiteral("https://github.com/git-for-windows/git/releases/download/"
                   "v2.39.2.windows.1/MinGit-2.39.2-64-bit.zip");
const QString kGitSha256 =
    QStringLiteral("A53B90A42D9A5E3AC992F525B5805C4DBB8A013B09A32EDFDCF9A551FD8CFE2D");
const QString kGitArchiveName = QStringLiteral("mingit-2.39.2-64-bit.zip");
const QString kStagingMarker = QStringLiteral("ChuangJie Launcher managed staging");
const QString kTorchIndexUrl = QStringLiteral("https://download.pytorch.org/whl/cu130");

thread_local QJsonObject currentNetwork;
thread_local QJsonObject currentBootstrapRequest;
thread_local LogCallback currentLog;

struct BootstrapError final {
    QString code;
    QString message;
    bool retryable = false;
};

QJsonObject failure(const QString& code, const QString& message, bool retryable = false)
{
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
        {QStringLiteral("retryable"), retryable},
    };
}

[[noreturn]] void fail(const QString& code, const QString& message, bool retryable = false)
{
    throw BootstrapError{code, message, retryable};
}

QJsonValue property(const QJsonObject& object, const QString& name)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
            return it.value();
        }
    }
    return QJsonValue(QJsonValue::Undefined);
}

QString optionalString(const QJsonObject& object, const QString& name,
    const QString& fallback = {})
{
    const QJsonValue value = property(object, name);
    if (value.isUndefined() || value.isNull()) {
        return fallback;
    }
    if (!value.isString()) {
        fail(QStringLiteral("invalid_arguments"),
            QStringLiteral("%1 must be a string").arg(name));
    }
    return value.toString();
}

bool optionalBool(const QJsonObject& object, const QString& name, bool fallback)
{
    const QJsonValue value = property(object, name);
    if (value.isUndefined() || value.isNull()) {
        return fallback;
    }
    if (!value.isBool()) {
        fail(QStringLiteral("invalid_arguments"),
            QStringLiteral("%1 must be a boolean").arg(name));
    }
    return value.toBool();
}

QString normalizedAbsolutePath(const QString& input, const QString& field)
{
    if (input.trimmed().isEmpty() || input.contains(QChar::Null)) {
        fail(QStringLiteral("invalid_path"), QStringLiteral("%1 must not be empty").arg(field));
    }
    if (!QDir::isAbsolutePath(input)) {
        fail(QStringLiteral("invalid_path"),
            QStringLiteral("%1 must be an absolute path").arg(field));
    }
    return QDir::cleanPath(QFileInfo(input).absoluteFilePath());
}

QString configuredRoot(const QJsonObject& request)
{
    return normalizedAbsolutePath(optionalString(request, QStringLiteral("root")),
        QStringLiteral("root"));
}

QJsonObject currentNetworkObject(const QJsonObject& request)
{
    const QJsonValue networkValue = property(request, QStringLiteral("network"));
    if (networkValue.isObject()) {
        return networkValue.toObject();
    }
    if (!currentNetwork.isEmpty()) {
        return currentNetwork;
    }
    return {};
}

void logLine(const QString& line)
{
    if (currentLog) {
        currentLog(line);
    }
}

void checkCancelled(const CancelledCallback& cancelled)
{
    if (cancelled && cancelled()) {
        fail(QStringLiteral("cancelled"), QStringLiteral("operation was cancelled"));
    }
}

struct ProcessResult {
    bool ok = false;
    int exitCode = -1;
    QString standardOutput;
    QString standardError;
    QString code;
    QString message;
};

ProcessResult runProcess(const QString& executable, const QStringList& arguments,
    const QString& workingDirectory, const QJsonObject& environment = {},
    int timeoutMs = 60'000, const CancelledCallback& cancelled = {})
{
    checkCancelled(cancelled);
    const QString operationId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonArray argumentArray;
    for (const QString& argument : arguments) {
        argumentArray.append(argument);
    }
    QJsonObject request{
        {QStringLiteral("operationId"), operationId},
        {QStringLiteral("executable"), executable},
        {QStringLiteral("arguments"), argumentArray},
        {QStringLiteral("workingDirectory"), workingDirectory},
        {QStringLiteral("timeoutMs"), timeoutMs},
    };
    if (!environment.isEmpty()) {
        request.insert(QStringLiteral("environment"), environment);
    }
    std::jthread watcher;
    if (cancelled) {
        watcher = std::jthread([&cancelled, &operationId](std::stop_token stop) {
            const QJsonObject cancelRequest{{QStringLiteral("operationId"), operationId}};
            while (!stop.stop_requested()) {
                if (cancelled() && cj::process::cancel(cancelRequest)
                        .value(QStringLiteral("cancelRequested")).toBool()) {
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
            }
        });
    }
    const QJsonObject response = cj::process::run(request);
    watcher.request_stop();
    checkCancelled(cancelled);
    ProcessResult result;
    result.ok = response.value(QStringLiteral("ok")).toBool()
        && response.value(QStringLiteral("exitCode")).toInt(-1) == 0
        && !response.value(QStringLiteral("timedOut")).toBool()
        && !response.value(QStringLiteral("cancelled")).toBool();
    result.exitCode = response.value(QStringLiteral("exitCode")).toInt(-1);
    result.standardOutput = response.value(QStringLiteral("standardOutput")).toString();
    result.standardError = response.value(QStringLiteral("standardError")).toString();
    result.code = response.value(QStringLiteral("code")).toString();
    result.message = response.value(QStringLiteral("message")).toString();
    if (response.value(QStringLiteral("cancelled")).toBool()) {
        result.code = QStringLiteral("cancelled");
    } else if (response.value(QStringLiteral("timedOut")).toBool()) {
        result.code = QStringLiteral("timeout");
    }
    return result;
}

QString resolveExecutable(const QString& hint)
{
    if (hint.trimmed().isEmpty()) {
        return {};
    }
    if (!QDir::isAbsolutePath(hint)
        && !hint.contains(QLatin1Char('/')) && !hint.contains(QLatin1Char('\\'))) {
        return QStandardPaths::findExecutable(hint);
    }
    if (!QDir::isAbsolutePath(hint)) {
        return {};
    }
    const QString clean = QDir::cleanPath(QFileInfo(hint).absoluteFilePath());
    return QFileInfo(clean).isFile() ? clean : QString();
}

QString executableFile(const QString& directory, const QString& suffix)
{
    if (directory.trimmed().isEmpty()) {
        return {};
    }
    return QDir(directory).filePath(suffix);
}

struct DetectedTool {
    bool found = false;
    QString path;
    QString version;
    QString source;
    QString errorCode;
    QString errorMessage;
};

DetectedTool inspectPython(const QString& path, const QString& source,
    const CancelledCallback& cancelled)
{
    DetectedTool tool;
    tool.path = path;
    tool.source = source;
    if (path.isEmpty() || !QFileInfo(path).isFile()) {
        tool.errorCode = QStringLiteral("python_missing");
        tool.errorMessage = QStringLiteral("Python executable was not found");
        return tool;
    }
    checkCancelled(cancelled);
    const ProcessResult result = runProcess(path,
        {QStringLiteral("-I"), QStringLiteral("-B"), QStringLiteral("-c"),
            QStringLiteral("import sys; print(f'{sys.version_info.major}."
                           "{sys.version_info.minor}.{sys.version_info.micro}')")},
        QFileInfo(path).absolutePath(), {}, 20'000);
    if (!result.ok) {
        tool.errorCode = result.code.isEmpty() ? QStringLiteral("python_invalid") : result.code;
        tool.errorMessage = result.standardError.trimmed().isEmpty()
            ? QStringLiteral("Python version query failed")
            : result.standardError.trimmed();
        return tool;
    }
    tool.version = result.standardOutput.trimmed();
    tool.found = !tool.version.isEmpty();
    return tool;
}

DetectedTool inspectGit(const QString& path, const QString& source,
    const CancelledCallback& cancelled)
{
    DetectedTool tool;
    tool.path = path;
    tool.source = source;
    if (path.isEmpty() || !QFileInfo(path).isFile()) {
        tool.errorCode = QStringLiteral("git_missing");
        tool.errorMessage = QStringLiteral("Git executable was not found");
        return tool;
    }
    checkCancelled(cancelled);
    const ProcessResult result = runProcess(path, {QStringLiteral("--version")},
        QFileInfo(path).absolutePath(), {}, 20'000);
    if (!result.ok) {
        tool.errorCode = result.code.isEmpty() ? QStringLiteral("git_invalid") : result.code;
        tool.errorMessage = result.standardError.trimmed().isEmpty()
            ? QStringLiteral("Git version query failed")
            : result.standardError.trimmed();
        return tool;
    }
    const QString version = result.standardOutput.trimmed();
    tool.version = version.startsWith(QStringLiteral("git version "))
        ? version.mid(12)
        : version;
    tool.found = !tool.version.isEmpty();
    return tool;
}

QString registeredPythonDirectory(bool machine)
{
#if defined(Q_OS_WIN)
    HKEY rootKey = machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    HKEY key = nullptr;
    if (RegOpenKeyExW(rootKey, L"Software\\Python\\PythonCore\\3.13\\InstallPath", 0,
            KEY_READ | KEY_WOW64_64KEY, &key)
        != ERROR_SUCCESS) {
        return {};
    }
    wchar_t buffer[32768]{};
    DWORD size = sizeof(buffer);
    DWORD type = 0;
    const LSTATUS status = RegQueryValueExW(key, nullptr, nullptr, &type,
        reinterpret_cast<LPBYTE>(buffer), &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_SZ) {
        return {};
    }
    return QString::fromWCharArray(buffer).trimmed();
#else
    Q_UNUSED(machine)
    return {};
#endif
}

DetectedTool detectPython(const QString& root, const QJsonObject& request,
    const CancelledCallback& cancelled)
{
    const QString explicitPath =
        resolveExecutable(optionalString(request, QStringLiteral("seedPython"),
            optionalString(request, QStringLiteral("pythonPath"))));
    if (!explicitPath.isEmpty()) {
        return inspectPython(explicitPath, QStringLiteral("explicit"), cancelled);
    }
    if (!root.isEmpty()) {
        const QString bundled = executableFile(
            QDir(root).filePath(QStringLiteral("tools/python-") + kPythonVersion),
            QStringLiteral("python.exe"));
        if (QFileInfo(bundled).isFile()) {
            return inspectPython(bundled, QStringLiteral("bundled"), cancelled);
        }
    }
    const QString registered = registeredPythonDirectory(false);
    if (!registered.isEmpty()) {
        const QString path = executableFile(registered, QStringLiteral("python.exe"));
        if (QFileInfo(path).isFile()) {
            return inspectPython(path, QStringLiteral("registry-user"), cancelled);
        }
    }
    const QString machineRegistered = registeredPythonDirectory(true);
    if (!machineRegistered.isEmpty()) {
        const QString path = executableFile(machineRegistered, QStringLiteral("python.exe"));
        if (QFileInfo(path).isFile()) {
            return inspectPython(path, QStringLiteral("registry-machine"), cancelled);
        }
    }
    const QString onPath = QStandardPaths::findExecutable(QStringLiteral("python.exe"));
    if (!onPath.isEmpty()) {
        return inspectPython(onPath, QStringLiteral("path"), cancelled);
    }
    DetectedTool tool;
    tool.errorCode = QStringLiteral("python_missing");
    tool.errorMessage = QStringLiteral("Python 3.13.11 was not found");
    return tool;
}

DetectedTool detectGit(const QString& root, const QJsonObject& request,
    const CancelledCallback& cancelled)
{
    const QString explicitHint = optionalString(request, QStringLiteral("gitPath"));
    if (!explicitHint.trimmed().isEmpty()) {
        const QString explicitPath = resolveExecutable(explicitHint);
        if (!explicitPath.isEmpty()) {
            return inspectGit(explicitPath, QStringLiteral("explicit"), cancelled);
        }
    }
    if (!root.isEmpty()) {
        for (const auto& relative : {QStringLiteral("tools/git-") + kGitVersion,
                 QStringLiteral("tools/git-2.39.2")}) {
            const QString bundled = QDir(root).filePath(relative + QStringLiteral("/cmd/git.exe"));
            if (QFileInfo(bundled).isFile()) {
                return inspectGit(bundled, QStringLiteral("bundled"), cancelled);
            }
        }
    }
    const QString onPath = QStandardPaths::findExecutable(QStringLiteral("git.exe"));
    if (!onPath.isEmpty()) {
        return inspectGit(onPath, QStringLiteral("path"), cancelled);
    }
    DetectedTool tool;
    tool.errorCode = QStringLiteral("git_missing");
    tool.errorMessage = QStringLiteral("Git was not found");
    return tool;
}

QJsonObject toolToJson(const DetectedTool& tool, bool pinnedCompatible)
{
    QJsonObject object{
        {QStringLiteral("found"), tool.found},
        {QStringLiteral("path"), tool.path},
        {QStringLiteral("version"), tool.version},
        {QStringLiteral("source"), tool.source},
        {QStringLiteral("pinnedCompatible"), pinnedCompatible},
    };
    if (!tool.found) {
        object.insert(QStringLiteral("code"), tool.errorCode);
        object.insert(QStringLiteral("message"), tool.errorMessage);
    }
    return object;
}

QJsonObject networkProxy(const QJsonObject& network, QNetworkProxy* proxy)
{
    *proxy = QNetworkProxy(QNetworkProxy::DefaultProxy);
    const QString address = optionalString(network, QStringLiteral("proxyAddress"));
    if (address.trimmed().isEmpty()) {
        return {};
    }
    QString safeError;
    if (!cj::network::MirrorRouter::parseProxy(address, proxy, &safeError)) {
        fail(QStringLiteral("proxy_configuration"), safeError);
    }
    return {};
}

QString cachePath(const QString& root, const QString& fileName)
{
    const QString managed = QDir(root).filePath(QStringLiteral("tools/downloads/") + fileName);
    const QString previous = QDir(root).filePath(QStringLiteral("downloads/") + fileName);
    if (!detail::pathExistsNoFollow(managed) && detail::pathExistsNoFollow(previous))
        return previous;
    return managed;
}

void verifyCachedHashOrThrow(const QString& path, const QString& expected)
{
    bool hashOk = false;
    const QString actual = detail::sha256File(path, &hashOk);
    if (!hashOk || actual.compare(expected, Qt::CaseInsensitive) != 0) {
        fail(QStringLiteral("cache_hash_mismatch"),
            QStringLiteral("Cached installer failed SHA-256 verification; file was preserved: ")
                + path);
    }
}

QString downloadPinned(const QString& root, const QString& tool,
    const QJsonObject& network, const ProgressCallback& progress,
    const CancelledCallback& cancelled)
{
    const bool gitTool = tool.compare(QStringLiteral("git"), Qt::CaseInsensitive) == 0;
    if (!gitTool && tool.compare(QStringLiteral("python"), Qt::CaseInsensitive) != 0) {
        fail(QStringLiteral("invalid_arguments"), QStringLiteral("tool must be python or git"));
    }
    const QString urlText = gitTool ? kGitUrl : kPythonUrl;
    const QString expectedHash = gitTool ? kGitSha256 : kPythonSha256;
    const QString fileName = gitTool ? kGitArchiveName : kPythonInstallerName;
    const QString destination = cachePath(root, fileName);
    const QString downloads = QFileInfo(destination).absolutePath();
    if (!detail::ensureManagedDirectory(downloads)) {
        fail(QStringLiteral("io_error"),
            QStringLiteral("Unable to create a managed downloads directory: ") + downloads);
    }
    checkCancelled(cancelled);
    if (detail::pathExistsNoFollow(destination)) {
        if (!QFileInfo(destination).isFile() || detail::isReparsePoint(destination)) {
            fail(QStringLiteral("cache_invalid"),
                QStringLiteral("Cached installer is not a regular file: ") + destination);
        }
        verifyCachedHashOrThrow(destination, expectedHash);
        logLine(QStringLiteral("使用已缓存安装文件：%1").arg(fileName));
        return destination;
    }

    QNetworkProxy proxy;
    networkProxy(network, &proxy);
    cj::network::DownloadPolicy policy;
    const int timeoutMs = property(network, QStringLiteral("downloadTimeoutMs")).toInteger(0);
    if (timeoutMs > 0) {
        policy.idleTimeout = std::chrono::milliseconds(timeoutMs);
    }
    logLine(QStringLiteral("下载：%1").arg(fileName));
    const cj::network::DownloadResult result = cj::network::DownloadService::download(
        {QUrl(urlText)}, destination, expectedHash.toLatin1(), proxy, policy,
        [&](qint64 bytes, std::optional<qint64> total) {
            if (!progress) {
                return;
            }
            QJsonObject event{
                {QStringLiteral("operation"), QStringLiteral("bootstrap.tools.download")},
                {QStringLiteral("tool"), tool.toLower()},
                {QStringLiteral("bytes"), bytes},
            };
            if (total && *total > 0) {
                event.insert(QStringLiteral("totalBytes"), *total);
                event.insert(QStringLiteral("percent"),
                    qBound(0.0, static_cast<double>(bytes) * 100.0 / static_cast<double>(*total),
                        100.0));
            }
            progress(event);
        },
        cancelled);
    if (!result.succeeded()) {
        fail(result.error == cj::network::ErrorKind::Cancelled
                ? QStringLiteral("cancelled")
                : QStringLiteral("download_failed"),
            result.message.isEmpty() ? QStringLiteral("Installer download failed") : result.message,
            result.error != cj::network::ErrorKind::Integrity
                && result.error != cj::network::ErrorKind::InvalidInput
                && result.error != cj::network::ErrorKind::Cancelled);
    }
    if (!QFileInfo(destination).isFile() || QFileInfo(destination).size() <= 0
        || detail::isReparsePoint(destination)) {
        fail(QStringLiteral("download_empty"),
            QStringLiteral("Downloaded installer is missing or empty: ") + destination);
    }
    verifyCachedHashOrThrow(destination, expectedHash);
    return destination;
}

QString powershellExecutable()
{
#if defined(Q_OS_WIN)
    const QString systemRoot = qEnvironmentVariable("SystemRoot");
    if (!systemRoot.isEmpty()) {
        const QString path =
            QDir(systemRoot).filePath(QStringLiteral(
                "System32/WindowsPowerShell/v1.0/powershell.exe"));
        if (QFileInfo(path).isFile()) {
            return QDir::cleanPath(path);
        }
    }
#endif
    return QStandardPaths::findExecutable(QStringLiteral("powershell.exe"));
}

void verifyPythonSignature(const QString& installer)
{
    if (!QFileInfo(installer).isFile()) {
        fail(QStringLiteral("cache_missing"), QStringLiteral("Python installer is missing"));
    }
    const QString powershell = powershellExecutable();
    if (powershell.isEmpty()) {
        fail(QStringLiteral("signature_tool_missing"),
            QStringLiteral("Windows PowerShell is required to verify the Python installer signature"));
    }
    const QString script = QStringLiteral(
        "$s=Get-AuthenticodeSignature -LiteralPath $env:CHUANGJIE_PYTHON_INSTALLER; "
        "if ($s.Status -ne 'Valid' -or $s.SignerCertificate.Subject -notmatch "
        "'Python Software Foundation') { exit 23 }; $s.Status");
    const QJsonObject environment{
        {QStringLiteral("CHUANGJIE_PYTHON_INSTALLER"), installer},
    };
    const ProcessResult result = runProcess(powershell,
        {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
            QStringLiteral("-Command"), script},
        QFileInfo(installer).absolutePath(), environment, 60'000);
    if (!result.ok || !result.standardOutput.contains(QStringLiteral("Valid"))) {
        fail(QStringLiteral("python_signature_invalid"),
            QStringLiteral("Python installer Authenticode signature could not be verified as PSF"));
    }
    logLine(QStringLiteral("Python 安装器签名验证通过。"));
}

QString ensurePython(const QString& root, const QJsonObject& network,
    const ProgressCallback& progress,
    const CancelledCallback& cancelled)
{
    const QString toolsRoot = QDir(root).filePath(QStringLiteral("tools"));
    if (!detail::ensureManagedDirectory(toolsRoot)) {
        fail(QStringLiteral("io_error"), QStringLiteral("Unable to prepare the Python tools directory"));
    }
    QLockFile lock(QDir(toolsRoot).filePath(QStringLiteral(".bootstrap-python.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) {
        fail(QStringLiteral("tool_install_locked"), QStringLiteral("Unable to lock the Python install directory"), true);
    }
    const QString directory = QDir(root).filePath(QStringLiteral("tools/python-") + kPythonVersion);
    const QString executable = executableFile(directory, QStringLiteral("python.exe"));
    const QString userRegistered = registeredPythonDirectory(false);
    const QString machineRegistered = registeredPythonDirectory(true);
    const bool sameUser = !userRegistered.isEmpty()
        && QDir::cleanPath(userRegistered).compare(QDir::cleanPath(directory),
               Qt::CaseInsensitive)
            == 0;
    const bool sameMachine = !machineRegistered.isEmpty()
        && QDir::cleanPath(machineRegistered).compare(QDir::cleanPath(directory),
               Qt::CaseInsensitive)
            == 0;
    const bool ownedRegistration = sameUser && (machineRegistered.isEmpty() || sameMachine);

    if (QFileInfo(executable).isFile() && !detail::isReparsePoint(directory)
        && !detail::isReparsePoint(executable)) {
        const DetectedTool tool = inspectPython(executable, QStringLiteral("bundled"), cancelled);
        if (tool.found && tool.version == kPythonVersion) {
            return executable;
        }
        if (!ownedRegistration) {
            fail(QStringLiteral("python_invalid"),
                QStringLiteral("Existing private Python failed verification and is not owned"));
        }
    }
    if (!userRegistered.isEmpty() && !sameUser) {
        fail(QStringLiteral("python_registered_elsewhere"),
            QStringLiteral("Python 3.13 is registered in another directory; stopped to protect it: ")
                + userRegistered);
    }
    if (!machineRegistered.isEmpty()) {
        fail(QStringLiteral("python_machine_registered"),
            QStringLiteral("A system-level Python installation is registered; automatic "
                           "installation was stopped to protect it: ")
                + machineRegistered);
    }
    if (detail::pathExistsNoFollow(directory)) {
        if (detail::isReparsePoint(directory) || !QFileInfo(directory).isDir()) {
            fail(QStringLiteral("unknown_directory"),
                QStringLiteral("Python target is not a regular directory: ") + directory);
        }
        static const QSet<QString> knownFiles{
            QStringLiteral("python.exe"), QStringLiteral("pythonw.exe"),
            QStringLiteral("python3.dll"), QStringLiteral("python313.dll"),
            QStringLiteral("vcruntime140.dll"), QStringLiteral("vcruntime140_1.dll"),
            QStringLiteral("license.txt"), QStringLiteral("news.txt"),
        };
        static const QSet<QString> knownDirectories{
            QStringLiteral("dlls"), QStringLiteral("lib"), QStringLiteral("libs"),
            QStringLiteral("include"), QStringLiteral("scripts"), QStringLiteral("doc"),
            QStringLiteral("tcl"), QStringLiteral("tools"),
        };
        const QFileInfoList entries = QDir(directory).entryInfoList(
            QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        for (const QFileInfo& entry : entries) {
            const QString name = entry.fileName().toLower();
            const bool known = entry.isDir()
                ? knownDirectories.contains(name)
                : knownFiles.contains(name);
            if (!ownedRegistration || detail::isReparsePoint(entry.absoluteFilePath()) || !known) {
                fail(QStringLiteral("unknown_directory"),
                    QStringLiteral("Python target contains unknown entries; refusing to overwrite: ")
                        + directory);
            }
        }
    }
    const bool repair = !userRegistered.isEmpty() && ownedRegistration;
    const QString installer = downloadPinned(root, QStringLiteral("python"), network, progress,
        cancelled);
    verifyPythonSignature(installer);
    const QString logs = QDir(root).filePath(QStringLiteral("data/logs"));
    if (!detail::ensureManagedDirectory(logs)) {
        fail(QStringLiteral("io_error"), QStringLiteral("Unable to create Python install log directory"));
    }
    const QString installerLog = QDir(logs).filePath(
        QStringLiteral("python-3.13.11-%1-%2.log")
            .arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")),
                QUuid::createUuid().toString(QUuid::WithoutBraces)));
    QStringList arguments{
        QStringLiteral("/quiet"), QStringLiteral("/norestart"),
        QStringLiteral("/log"), installerLog,
        QStringLiteral("InstallAllUsers=0"), QStringLiteral("PrependPath=0"),
        QStringLiteral("Include_launcher=0"), QStringLiteral("Include_test=0"),
        QStringLiteral("Include_doc=0"), QStringLiteral("Include_tcltk=0"),
        QStringLiteral("Include_dev=0"), QStringLiteral("Include_pip=1"),
        QStringLiteral("Include_exe=1"), QStringLiteral("Include_lib=1"),
        QStringLiteral("Include_symbols=0"), QStringLiteral("Include_debug=0"),
        QStringLiteral("Shortcuts=0"), QStringLiteral("AssociateFiles=0"),
        QStringLiteral("TargetDir=") + directory,
    };
    if (repair) {
        arguments.prepend(QStringLiteral("/repair"));
        logLine(QStringLiteral("检测到当前私有 Python 已登记但文件缺失，正在修复安装。"));
    }
    logLine(QStringLiteral("Python 安装日志：%1").arg(installerLog));
    logLine(repair ? QStringLiteral("修复私有 Python 运行时…")
                   : QStringLiteral("安装私有 Python 运行时…"));
    checkCancelled(cancelled);
    const QString temp = QDir(root).filePath(QStringLiteral("tools/temp"));
    if (!detail::ensureManagedDirectory(temp)) {
        fail(QStringLiteral("io_error"), QStringLiteral("Unable to create Python installer temp directory"));
    }
    const QJsonObject environment{{QStringLiteral("TEMP"), temp}, {QStringLiteral("TMP"), temp}};
    const ProcessResult result = runProcess(installer, arguments, root, environment, 30 * 60'000,
        cancelled);
    if (result.code == QStringLiteral("cancelled")) {
        fail(QStringLiteral("cancelled"), QStringLiteral("Python installation was cancelled"));
    }
    if (!result.ok && result.exitCode != 3010) {
        fail(QStringLiteral("python_install_failed"),
            QStringLiteral("Python installer failed (exit %1): %2")
                .arg(result.exitCode)
                .arg(result.standardError.trimmed().isEmpty()
                        ? result.standardOutput.trimmed()
                        : result.standardError.trimmed()));
    }
    const DetectedTool verify =
        inspectPython(executable, QStringLiteral("bundled"), cancelled);
    if (!verify.found || verify.version != kPythonVersion) {
        fail(QStringLiteral("python_verify_failed"),
            QStringLiteral("Installed Python did not report version %1; log: %2")
                .arg(kPythonVersion, installerLog));
    }
    return executable;
}

void extractGitArchive(const QString& archive, const QString& staging,
    const CancelledCallback& cancelled)
{
    const QString systemTar = QDir(qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows")))
                                 .filePath(QStringLiteral("System32/tar.exe"));
    const QString tar = QFileInfo(systemTar).isFile() ? systemTar
        : QStandardPaths::findExecutable(QStringLiteral("tar.exe"));
    if (!tar.isEmpty()) {
        const ProcessResult result = runProcess(tar,
            {QStringLiteral("-xf"), archive, QStringLiteral("-C"), staging}, staging, {}, 10 * 60'000,
            cancelled);
        if (result.ok) {
            return;
        }
    }
    const QString powershell = powershellExecutable();
    if (powershell.isEmpty()) {
        fail(QStringLiteral("extract_tool_missing"),
            QStringLiteral("No archive extraction tool is available for the Git archive"));
    }
    const QJsonObject environment{
        {QStringLiteral("CHUANGJIE_GIT_ARCHIVE"), archive},
        {QStringLiteral("CHUANGJIE_GIT_STAGING"), staging},
    };
    const ProcessResult result = runProcess(powershell,
        {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
            QStringLiteral("-Command"),
            QStringLiteral("Expand-Archive -LiteralPath $env:CHUANGJIE_GIT_ARCHIVE "
                           "-DestinationPath $env:CHUANGJIE_GIT_STAGING -Force")},
        staging, environment, 10 * 60'000, cancelled);
    if (!result.ok) {
        fail(QStringLiteral("archive_extract_failed"),
            QStringLiteral("Git archive extraction failed: ")
                + (result.standardError.trimmed().isEmpty()
                        ? result.standardOutput.trimmed()
                        : result.standardError.trimmed()));
    }
}

QString ensureGit(const QString& root, const QJsonObject& network,
    const ProgressCallback& progress,
    const CancelledCallback& cancelled)
{
    const QString toolsRoot = QDir(root).filePath(QStringLiteral("tools"));
    if (!detail::ensureManagedDirectory(toolsRoot)) {
        fail(QStringLiteral("io_error"), QStringLiteral("Unable to prepare the Git tools directory"));
    }
    QLockFile lock(QDir(toolsRoot).filePath(QStringLiteral(".bootstrap-git.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) {
        fail(QStringLiteral("tool_install_locked"), QStringLiteral("Unable to lock the Git install directory"), true);
    }
    const QString directory = QDir(root).filePath(QStringLiteral("tools/git-") + kGitVersion);
    const QString executable = executableFile(directory, QStringLiteral("cmd/git.exe"));
    if (QFileInfo(executable).isFile() && !detail::isReparsePoint(directory)
        && !detail::isReparsePoint(QFileInfo(executable).absolutePath())
        && !detail::isReparsePoint(executable)) {
        const DetectedTool tool = inspectGit(executable, QStringLiteral("bundled"), cancelled);
        if (tool.found && tool.version == kGitVersion) {
            return executable;
        }
        fail(QStringLiteral("git_version_mismatch"),
            QStringLiteral("Bundled Git version is not %1: %2")
                .arg(kGitVersion, tool.version));
    }
    if (detail::pathExistsNoFollow(directory)) {
        if (!QFileInfo(directory).isDir() || detail::isReparsePoint(directory)
            || !QDir(directory).isEmpty()) {
            fail(QStringLiteral("unknown_directory"),
                QStringLiteral("Git target directory contains unknown files; refusing to overwrite: ")
                    + directory);
        }
    }
    const QString archive =
        downloadPinned(root, QStringLiteral("git"), network, progress, cancelled);
    verifyCachedHashOrThrow(archive, kGitSha256);

    const QString tempRoot = QDir(root).filePath(QStringLiteral("tools/temp"));
    if (!detail::ensureManagedDirectory(tempRoot)) {
        fail(QStringLiteral("io_error"), QStringLiteral("Unable to create bootstrap staging directory"));
    }
    const QString staging = QDir(tempRoot).filePath(QStringLiteral("git-2.39.2-staging"));
    const QString marker = QDir(staging).filePath(QStringLiteral(".chuangjie-owned"));
    if (detail::pathExistsNoFollow(staging)) {
        QFile markerFile(marker);
        const bool owned = !detail::isReparsePoint(staging)
            && QFileInfo(staging).isDir() && markerFile.open(QIODevice::ReadOnly)
            && QString::fromUtf8(markerFile.readAll()) == kStagingMarker;
        markerFile.close();
        if (!owned) {
            fail(QStringLiteral("staging_not_owned"),
                QStringLiteral("Bootstrap staging directory is not owned; preserved: ") + staging);
        }
        if (!detail::removeTreeNoFollow(staging)) {
            fail(QStringLiteral("io_error"),
                QStringLiteral("Unable to clean owned bootstrap staging directory: ") + staging);
        }
    }
    if (!QDir().mkpath(staging)) {
        fail(QStringLiteral("io_error"),
            QStringLiteral("Unable to create bootstrap staging directory: ") + staging);
    }
    auto cleanupStaging = [&]() {
        if (detail::pathExistsNoFollow(staging) && !detail::isReparsePoint(staging)) {
            detail::removeTreeNoFollow(staging);
        }
    };
    try {
        QFile markerFile(marker);
        if (!markerFile.open(QIODevice::WriteOnly | QIODevice::Truncate)
            || markerFile.write(kStagingMarker.toUtf8()) != kStagingMarker.toUtf8().size()) {
            fail(QStringLiteral("io_error"), QStringLiteral("Unable to write staging ownership marker"));
        }
        markerFile.close();
        logLine(QStringLiteral("正在校验并解压 Git for Windows portable。"));
        checkCancelled(cancelled);
        extractGitArchive(archive, staging, cancelled);
        const QString stagedExecutable = executableFile(staging, QStringLiteral("cmd/git.exe"));
        if (!QFileInfo(stagedExecutable).isFile()) {
            fail(QStringLiteral("archive_shape_invalid"),
                QStringLiteral("Git portable archive does not contain cmd/git.exe"));
        }
        const DetectedTool verified = inspectGit(stagedExecutable, QStringLiteral("bundled"), cancelled);
        if (!verified.found || verified.version != kGitVersion) {
            fail(QStringLiteral("git_verify_failed"),
                QStringLiteral("Extracted Git did not report version %1: %2")
                    .arg(kGitVersion, verified.version));
        }
        if (!detail::removeTreeNoFollow(marker)) {
            fail(QStringLiteral("io_error"),
                QStringLiteral("Unable to remove bootstrap staging ownership marker"));
        }
        if (detail::pathExistsNoFollow(directory)) {
            if (!QFileInfo(directory).isDir() || detail::isReparsePoint(directory)
                || !QDir(directory).isEmpty() || !QDir().rmdir(directory)) {
                fail(QStringLiteral("unknown_directory"),
                    QStringLiteral("Git target became non-empty; preserved: ") + directory);
            }
        }
        if (!QDir().rename(staging, directory)) {
            fail(QStringLiteral("move_failed"),
                QStringLiteral("Unable to move staged Git portable to ") + directory);
        }
    } catch (...) {
        cleanupStaging();
        throw;
    }
    return executable;
}

QString resolvePythonForWorkflow(const QString& root, const QJsonObject& request,
    const QJsonObject& network, const ProgressCallback& progress,
    const CancelledCallback& cancelled, bool pinned)
{
    const QString hint = optionalString(request, QStringLiteral("seedPython"));
    if (!hint.trimmed().isEmpty()) {
        const QString path = resolveExecutable(hint);
        if (path.isEmpty()) {
            fail(QStringLiteral("seed_python_missing"),
                QStringLiteral("Seed Python was not found: ") + hint);
        }
        const DetectedTool detected =
            inspectPython(path, QStringLiteral("explicit"), cancelled);
        if (!detected.found) {
            fail(QStringLiteral("seed_python_invalid"),
                detected.errorMessage.isEmpty()
                    ? QStringLiteral("Seed Python could not be verified")
                    : detected.errorMessage);
        }
        if (pinned && detected.version != kPythonVersion)
            fail(QStringLiteral("seed_python_version"), QStringLiteral("First install requires Python ") + kPythonVersion);
        return detected.path;
    }
    return ensurePython(root, network, progress, cancelled);
}

QString resolveGitForWorkflow(const QString& root, const QJsonObject& request,
    const QJsonObject& network, const ProgressCallback& progress,
    const CancelledCallback& cancelled, bool pinned)
{
    const QString hint = optionalString(request, QStringLiteral("gitPath"));
    if (!hint.trimmed().isEmpty() && hint.compare(QStringLiteral("git"), Qt::CaseInsensitive) != 0) {
        const QString path = resolveExecutable(hint);
        if (path.isEmpty()) {
            fail(QStringLiteral("git_missing"), QStringLiteral("Git executable was not found: ") + hint);
        }
        const DetectedTool detected = inspectGit(path, QStringLiteral("explicit"), cancelled);
        if (!detected.found) {
            fail(QStringLiteral("git_invalid"),
                detected.errorMessage.isEmpty() ? QStringLiteral("Git could not be verified")
                                                : detected.errorMessage);
        }
        if (pinned && detected.version != kGitVersion)
            fail(QStringLiteral("git_version"), QStringLiteral("First install requires Git ") + kGitVersion);
        return detected.path;
    }
    const DetectedTool detected = detectGit(root, {}, cancelled);
    if (detected.found && (!pinned || detected.version == kGitVersion)) {
        return detected.path;
    }
    return ensureGit(root, network, progress, cancelled);
}

QJsonArray existingPaths(const QStringList& paths)
{
    QJsonArray result;
    for (const QString& path : paths) {
        if (!path.isEmpty() && detail::pathExistsNoFollow(path)) {
            result.append(QDir::cleanPath(path));
        }
    }
    return result;
}

QJsonObject rollbackWorkflow(const cj::environment::WorkflowContext& context)
{
    const QJsonObject plan = context.request.value(QStringLiteral("plan")).toObject();
    const QString target =
        QDir::cleanPath(plan.value(QStringLiteral("RootPath")).toString());
    const QJsonObject rollback = context.request.value(QStringLiteral("rollback")).toObject();
    const QString token = optionalString(rollback, QStringLiteral("token"));
    if (token != context.ownershipToken) {
        return failure(QStringLiteral("invalid_ownership"),
            QStringLiteral("Rollback token does not match the active environment workflow"));
    }
    if (target.isEmpty() || !QDir::isAbsolutePath(target)) {
        return failure(QStringLiteral("invalid_plan"),
            QStringLiteral("Rollback plan does not contain an absolute target"));
    }

    QJsonObject ownership{
        {QStringLiteral("token"), token},
        {QStringLiteral("target"), target},
    };
    QJsonObject rollbackRequest{
        {QStringLiteral("ownership"), ownership},
        {QStringLiteral("reason"), property(context.request, QStringLiteral("reason"))},
    };
    const QJsonObject packagesResult = cj::packages::invoke(
        QStringLiteral("packages.environment.rollback"), rollbackRequest,
        context.progress, context.cancelled, currentLog);
    if (!packagesResult.value(QStringLiteral("ok")).toBool()) {
        return packagesResult;
    }

    const QString comfyPath =
        QDir::cleanPath(plan.value(QStringLiteral("ComfyPath")).toString());
    const QString toolsPath = QDir(target).filePath(QStringLiteral("tools"));
    QJsonArray preserved = packagesResult.value(QStringLiteral("preserved")).toArray();
    const auto reportedPaths = rollback.value(QStringLiteral("preservedPaths")).toArray();
    auto remainingPaths = existingPaths({comfyPath, toolsPath});
    for (const auto& value : reportedPaths) {
        if (detail::pathExistsNoFollow(value.toString())) remainingPaths.append(value);
    }
    for (const QJsonValue& value : remainingPaths) {
        if (!preserved.contains(value)) {
            preserved.append(value);
        }
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("owned"), true},
        {QStringLiteral("token"), token},
        {QStringLiteral("removed"), packagesResult.value(QStringLiteral("removed"))},
        {QStringLiteral("preserved"), preserved},
        {QStringLiteral("packagesRollback"), packagesResult},
    };
}

void forwardOptional(const QJsonObject& source, QJsonObject& target,
    std::initializer_list<const char*> keys)
{
    for (const char* key : keys) {
        const QString name = QString::fromLatin1(key);
        const QJsonValue value = property(source, name);
        if (!value.isUndefined() && !value.isNull()) {
            target.insert(name, value);
        }
    }
}

QJsonValue configuredTorch(const QJsonObject& request)
{
    const QJsonValue override = property(request, QStringLiteral("torch"));
    if (!override.isUndefined()) {
        if (override.isObject() && !override.toObject().isEmpty()) {
            return override;
        }
        return QJsonValue(QJsonValue::Undefined);
    }
    return QJsonObject{
        {QStringLiteral("packages"),
         QJsonArray{
             QStringLiteral("torch==2.14.0+cu130"),
             QStringLiteral("torchvision==0.29.0+cu130"),
             QStringLiteral("torchaudio==2.11.0+cu130"),
         }},
        {QStringLiteral("indexUrl"), kTorchIndexUrl},
        {QStringLiteral("expectedCuda"), QStringLiteral("13.0")},
        {QStringLiteral("requireCuda"), true},
    };
}

void ensureFirstInstallTarget(const QString& target, const QJsonObject& request)
{
    const QString clean = QDir::cleanPath(target);
    QString cursor = clean;
    while (!cursor.isEmpty()) {
        if (detail::isReparsePoint(cursor)) {
            fail(QStringLiteral("reparse_path"),
                QStringLiteral("Install path traverses a reparse point: ") + cursor);
        }
        const QString parent = QDir::cleanPath(QFileInfo(cursor).absolutePath());
        if (parent.isEmpty() || parent == cursor) break;
        cursor = parent;
    }
    if (!optionalBool(request, QStringLiteral("enforceFirstInstall"), true)) {
        return;
    }
    const QString driveRoot = clean.size() >= 2 && clean.at(1) == QLatin1Char(':')
        ? clean.left(2) + QStringLiteral("/")
        : QString();
    if (!driveRoot.isEmpty()
        && driveRoot.at(0).toUpper() == QLatin1Char('C')) {
        fail(QStringLiteral("unsafe_install_drive"),
            QStringLiteral("First install must not target the system drive"));
    }
#if defined(Q_OS_WIN)
    if (!driveRoot.isEmpty()) {
        ULARGE_INTEGER available{};
        ULARGE_INTEGER total{};
        ULARGE_INTEGER free{};
        if (!GetDiskFreeSpaceExW(
                reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(driveRoot).utf16()),
                &available, &total, &free)) {
            fail(QStringLiteral("install_drive_unavailable"),
                QStringLiteral("Unable to query free space for the install drive"));
        }
        constexpr quint64 kRequiredBytes = 15ull * 1024ull * 1024ull * 1024ull;
        if (available.QuadPart < kRequiredBytes) {
            fail(QStringLiteral("insufficient_space"),
                QStringLiteral("First install requires at least 15 GB of free space"));
        }
    }
#endif
}

int freeLoopbackPort()
{
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) {
        return 0;
    }
    const int port = server.serverPort();
    server.close();
    return port;
}

QJsonObject processEnvironment(const QString& python, const QString& gitPath)
{
    QJsonObject environment{
        {QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8")},
        {QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1")},
        {QStringLiteral("PYTHONNOUSERSITE"), QStringLiteral("1")},
#if defined(Q_OS_WIN)
        {QStringLiteral("PIP_CONFIG_FILE"), QStringLiteral("NUL")},
#else
        {QStringLiteral("PIP_CONFIG_FILE"), QStringLiteral("/dev/null")},
#endif
    };
    QStringList pathEntries;
    if (!python.isEmpty()) {
        pathEntries.append(QDir::toNativeSeparators(QFileInfo(python).absolutePath()));
    }
    if (!gitPath.isEmpty()) {
        pathEntries.append(QDir::toNativeSeparators(QFileInfo(gitPath).absolutePath()));
    }
    if (!qEnvironmentVariable("PATH").isEmpty()) {
        pathEntries.append(qEnvironmentVariable("PATH"));
    }
    environment.insert(QStringLiteral("PATH"), pathEntries.join(QDir::listSeparator()));
    return environment;
}

QJsonObject healthCheck(const QString& python, const QString& comfyPath,
    const QString& gitPath, const QString& overlay, const QJsonObject& request,
    const ProgressCallback& progress, const CancelledCallback& cancelled)
{
    const int port = freeLoopbackPort();
    if (port <= 0) {
        return failure(QStringLiteral("health_port_unavailable"),
            QStringLiteral("Unable to reserve a loopback port for the health check"));
    }
    int timeoutMs = property(request, QStringLiteral("healthTimeoutMs")).toInteger(180'000);
    if (timeoutMs < 1000 || timeoutMs > 30 * 60'000) {
        timeoutMs = 180'000;
    }
    QJsonArray arguments{
        QStringLiteral("-u"), QStringLiteral("main.py"),
        overlay.isEmpty() ? QStringLiteral("--cpu") : QStringLiteral("--use-sage-attention"),
        QStringLiteral("--disable-auto-launch"), QStringLiteral("--listen"),
        QStringLiteral("127.0.0.1"), QStringLiteral("--port"), QString::number(port),
    };
    auto environment = processEnvironment(python, gitPath);
    environment.insert(QStringLiteral("PYTHONHOME"), QJsonValue::Null);
    environment.insert(QStringLiteral("PYTHONPATH"), overlay.isEmpty() ? QJsonValue::Null : QJsonValue(overlay));
    environment.insert(QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1"));
    const QJsonObject startRequest{
        {QStringLiteral("executable"), python},
        {QStringLiteral("arguments"), arguments},
        {QStringLiteral("workingDirectory"), comfyPath},
        {QStringLiteral("environment"), environment},
        {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
        {QStringLiteral("port"), port},
        {QStringLiteral("readyTimeoutMs"), timeoutMs},
    };
    QJsonObject started = cj::launch_control::invoke(
        QStringLiteral("launch.start"), startRequest, progress, cancelled);
    const QString sessionId = started.value(QStringLiteral("sessionId")).toString();
    if (!started.value(QStringLiteral("ok")).toBool()) {
        started.insert(QStringLiteral("port"), port);
        return started;
    }
    const QJsonObject sessionRequest{{QStringLiteral("sessionId"), sessionId}};
    const auto stop = [&] { return cj::launch_control::invoke(QStringLiteral("launch.stop"), sessionRequest); };
    const auto release = [&] { return cj::launch_control::invoke(QStringLiteral("launch.release"), sessionRequest); };
    auto cleanup = qScopeGuard([&] { stop(); release(); });

    QJsonObject waited = cj::launch_control::invoke(
        QStringLiteral("launch.waitReady"),
        QJsonObject{
            {QStringLiteral("SessionId"), sessionId},
            {QStringLiteral("TimeoutMs"), timeoutMs + 5'000},
            {QStringLiteral("PollIntervalMs"), 250},
            {QStringLiteral("StopOnTimeout"), true},
            {QStringLiteral("StopOnCancel"), true},
        },
        progress, cancelled);
    const bool ready = waited.value(QStringLiteral("ok")).toBool()
        && waited.value(QStringLiteral("state")).toString() == QStringLiteral("running")
        && waited.value(QStringLiteral("ready")).toBool();
    QJsonObject diagnostic;
    if (!ready) {
        diagnostic = cj::launch_control::invoke(
            QStringLiteral("launch.diagnose"),
            QJsonObject{{QStringLiteral("SessionId"), sessionId}});
    }
    const QJsonObject stopped = stop();
    const QJsonObject released = release();
    cleanup.dismiss();
    const bool cleanedUp = stopped.value(QStringLiteral("ok")).toBool()
        && released.value(QStringLiteral("ok")).toBool();
    if (!ready || !cleanedUp) {
        const QString waitMessage = waited.value(QStringLiteral("message")).toString().trimmed();
        QJsonObject response = failure(cancelled && cancelled() ? QStringLiteral("cancelled")
                : (cleanedUp ? QStringLiteral("health_check_failed") : QStringLiteral("health_cleanup_failed")),
            !cleanedUp ? QStringLiteral("ComfyUI health check session could not be stopped and released")
            : waitMessage.isEmpty()
                ? QStringLiteral("ComfyUI did not pass the local HTTP health check")
                : waitMessage,
            true);
        response.insert(QStringLiteral("port"), port);
        response.insert(QStringLiteral("sessionId"), sessionId);
        response.insert(QStringLiteral("health"), waited);
        response.insert(QStringLiteral("diagnostic"), diagnostic);
        response.insert(QStringLiteral("stopped"), stopped.value(QStringLiteral("ok")));
        response.insert(QStringLiteral("released"), released.value(QStringLiteral("ok")));
        return response;
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("port"), port},
        {QStringLiteral("sessionId"), sessionId},
        {QStringLiteral("stopped"), stopped.value(QStringLiteral("ok"))},
        {QStringLiteral("released"), released.value(QStringLiteral("ok"))},
    };
}

QJsonObject createEnvironmentWorkflow(const cj::environment::WorkflowContext& context)
{
    logLine(QStringLiteral("首装工作流：读取环境计划。"));
    const QJsonObject bootstrapRequest = currentBootstrapRequest;
    const QJsonObject plan = context.request.value(QStringLiteral("plan")).toObject();
    if (plan.isEmpty()) {
        return failure(QStringLiteral("invalid_plan"), QStringLiteral("Environment plan is missing"));
    }
    const QString target =
        QDir::cleanPath(plan.value(QStringLiteral("RootPath")).toString());
    const QString proposedComfy =
        QDir::cleanPath(plan.value(QStringLiteral("ComfyPath")).toString());
    const QString plannedProfileId = plan.value(QStringLiteral("Id")).toString();
    if (target.isEmpty() || !QDir::isAbsolutePath(target)
        || proposedComfy.compare(QDir(target).filePath(QStringLiteral("ComfyUI")),
               Qt::CaseInsensitive)
            != 0) {
        return failure(QStringLiteral("invalid_plan"),
            QStringLiteral("Environment plan paths are not in the expected layout"));
    }
    logLine(QStringLiteral("首装工作流：解析 Python 与 Git。"));

    const QJsonObject network = currentNetwork;
    const QString repository = property(context.request, QStringLiteral("repository")).toString();
    const bool pinned = optionalBool(bootstrapRequest, QStringLiteral("enforceFirstInstall"), true);
    const QString plannedComfy = pinned ? QDir(target).filePath(QStringLiteral("comfyui-") + kComfyVersion)
                                        : proposedComfy;
    const QString venvPath = QDir(target).filePath(pinned
        ? QStringLiteral("tools/envs/comfyui-") + kComfyVersion + QStringLiteral("-py") + kPythonVersion
            + QStringLiteral("-cu130")
        : QStringLiteral(".venv"));
    const QString toolsPath = QDir(target).filePath(QStringLiteral("tools"));
    bool packagesInvoked = false;
    auto withRollback = [&](QJsonObject response, bool owned) {
        QJsonObject rollback{
            {QStringLiteral("Owned"), owned},
            {QStringLiteral("Token"), context.ownershipToken},
            {QStringLiteral("PreservedPaths"),
             existingPaths({plannedComfy, toolsPath})},
        };
        response.insert(QStringLiteral("Rollback"), rollback);
        return response;
    };
    try {
        checkCancelled(context.cancelled);
        ensureFirstInstallTarget(target, bootstrapRequest);
        if (detail::pathExistsNoFollow(target)) {
            if (!QFileInfo(target).isDir() || detail::isReparsePoint(target)
                || !QDir(target).isEmpty()) {
                return failure(QStringLiteral("target_not_empty"),
                    QStringLiteral("Environment target is not an empty regular directory: ") + target);
            }
        } else if (!detail::ensureManagedDirectory(target)) {
            return failure(QStringLiteral("io_error"),
                QStringLiteral("Unable to create environment target directory"));
        }
        const QString lockName = QStringLiteral(".bootstrap-install.lock");
        QLockFile targetLock(QDir(target).filePath(lockName));
        targetLock.setStaleLockTime(0);
        if (!targetLock.tryLock()) {
            return failure(QStringLiteral("target_locked"),
                QStringLiteral("Another operation is preparing this environment target"), true);
        }
        const auto entries = QDir(target).entryList(
            QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        if (entries != QStringList{lockName}) {
            return failure(QStringLiteral("target_not_empty"),
                QStringLiteral("Environment target became non-empty: ") + target);
        }
        for (const QString& name : {QStringLiteral("tools/downloads"), QStringLiteral("data/logs"),
                 QStringLiteral("tools/temp"), QStringLiteral("tools/envs")}) {
            const QString directory = QDir(target).filePath(name);
            if (!detail::ensureManagedDirectory(directory)) {
                return failure(QStringLiteral("io_error"),
                    QStringLiteral("Unable to create managed bootstrap directory: ") + directory);
            }
        }
        const QString seedPython = resolvePythonForWorkflow(target, context.request, network,
            context.progress, context.cancelled, pinned);
        const QString gitPath = resolveGitForWorkflow(target, context.request, network,
            context.progress, context.cancelled, pinned);
        logLine(QStringLiteral("首装工作流：准备 ComfyUI 内核工作树。"));
        checkCancelled(context.cancelled);

        QJsonObject cloneProfile{
            {QStringLiteral("id"), plannedProfileId},
            {QStringLiteral("comfyPath"), plannedComfy},
            {QStringLiteral("gitPath"), gitPath},
        };
        QJsonObject cloneRequest{
            {QStringLiteral("profile"), cloneProfile},
            {QStringLiteral("repository"), repository},
        };
        if (!network.isEmpty()) {
            cloneRequest.insert(QStringLiteral("network"), network);
        }
        cj::repositories::CompositionOptions compositionOptions;
        compositionOptions.hooks.isCancelled = context.cancelled;
        compositionOptions.progress = context.progress;
        compositionOptions.hooks.log = currentLog;
        cj::repositories::CompositionService composition(compositionOptions);
        const QJsonObject cloned = composition.invoke(QStringLiteral("kernel.installFirst"), cloneRequest);
        logLine(QStringLiteral("首装工作流：ComfyUI 内核工作树已就绪。"));
        if (!cloned.value(QStringLiteral("ok")).toBool()) {
            return withRollback(cloned, false);
        }
        const QString revision = pinned ? kComfyCommit
            : optionalString(bootstrapRequest, QStringLiteral("revision"), kComfyCommit);
        if (revision.trimmed().isEmpty()) {
            return withRollback(failure(QStringLiteral("invalid_revision"),
                QStringLiteral("ComfyUI revision must not be empty")), false);
        }
        QJsonObject checkoutRequest{
            {QStringLiteral("profile"), cloneProfile},
            {QStringLiteral("revision"), revision},
        };
        if (!network.isEmpty()) {
            checkoutRequest.insert(QStringLiteral("network"), network);
        }
        const QJsonObject checkedOut =
            composition.invoke(QStringLiteral("git.checkout"), checkoutRequest);
        if (!checkedOut.value(QStringLiteral("ok")).toBool()) {
            return withRollback(checkedOut, false);
        }
        const QString head = checkedOut.value(QStringLiteral("head")).toString();
        if (head.isEmpty()
            || (head.compare(revision, Qt::CaseInsensitive) != 0
                && !head.startsWith(revision, Qt::CaseInsensitive))) {
            return withRollback(failure(QStringLiteral("checkout_invalid"),
                QStringLiteral("ComfyUI checkout did not reach the pinned revision: ")
                    + revision), false);
        }
        if (!QFileInfo(QDir(plannedComfy).filePath(QStringLiteral("main.py"))).isFile()) {
            return withRollback(failure(QStringLiteral("checkout_invalid"),
                QStringLiteral("Cloned ComfyUI checkout is missing main.py")), false);
        }
        checkCancelled(context.cancelled);

        QJsonObject packageRequest{
            {QStringLiteral("target"), target},
            {QStringLiteral("workingDirectory"), target},
            {QStringLiteral("comfyPath"), plannedComfy},
            {QStringLiteral("pythonPath"), seedPython},
            {QStringLiteral("seedPython"), seedPython},
            {QStringLiteral("venvPath"), venvPath},
            {QStringLiteral("installRequirements"),
             pinned || optionalBool(bootstrapRequest, QStringLiteral("installRequirements"), true)},
            {QStringLiteral("requirementsPath"),
             QDir(plannedComfy).filePath(QStringLiteral("requirements.txt"))},
            {QStringLiteral("gitPath"), gitPath},
            {QStringLiteral("repository"), repository},
            {QStringLiteral("ownershipToken"), context.ownershipToken},
            {QStringLiteral("profile"), QJsonObject{
                 {QStringLiteral("id"), plannedProfileId},
                 {QStringLiteral("name"), plan.value(QStringLiteral("Name")).toString()},
             }},
        };
        forwardOptional(bootstrapRequest, packageRequest,
            {"timeoutMs", "network", "environment", "noIndex", "allowHttpIndex", "indexUrl", "retry"});
        if (!pinned) {
            forwardOptional(bootstrapRequest, packageRequest, {"requirementsPath", "clearVenv"});
        }
        const QJsonValue torch = configuredTorch(pinned ? QJsonObject{} : bootstrapRequest);
        if (torch.isObject()) {
            packageRequest.insert(QStringLiteral("torch"), torch);
        }
        if (!packageRequest.contains(QStringLiteral("timeoutMs"))) {
            packageRequest.insert(QStringLiteral("timeoutMs"), 15 * 60 * 1000);
        }
        if (!network.isEmpty()) {
            packageRequest.insert(QStringLiteral("network"), network);
        }
        packagesInvoked = true;
        logLine(QStringLiteral("首装工作流：创建 Python 环境并安装依赖。"));
        const QJsonObject prepared = cj::packages::invoke(
            QStringLiteral("packages.environment.create"), packageRequest,
            context.progress, context.cancelled, currentLog);
        logLine(QStringLiteral("首装工作流：Python 环境创建已返回。"));
        const QJsonObject ownership = prepared.value(QStringLiteral("ownership")).toObject();
        const bool ownershipConfirmed = ownership.value(QStringLiteral("owned")).toBool()
            && ownership.value(QStringLiteral("token")).toString() == context.ownershipToken;
        if (!prepared.value(QStringLiteral("ok")).toBool()) {
            return withRollback(prepared, ownershipConfirmed);
        }
        if (!ownershipConfirmed) {
            return withRollback(failure(QStringLiteral("invalid_ownership"),
                QStringLiteral("packages.environment.create did not return the expected ownership token")),
                false);
        }
        checkCancelled(context.cancelled);

        QString pythonPath = prepared.value(QStringLiteral("pythonPath")).toString();
        if (pythonPath.isEmpty()) {
            pythonPath = prepared.value(QStringLiteral("profile")).toObject()
                             .value(QStringLiteral("pythonPath")).toString();
        }
        if (pythonPath.isEmpty() || !QFileInfo(pythonPath).isFile()) {
            return withRollback(failure(QStringLiteral("environment_incomplete"),
                QStringLiteral("Environment creation did not produce a usable Python interpreter")),
                true);
        }
        checkCancelled(context.cancelled);
        QJsonObject attention;
        QString overlay;
        const auto sage = property(bootstrapRequest, QStringLiteral("sageAttention"));
        if (sage.isObject()) {
            const QString launcherRoot = context.request.value(QStringLiteral("launcherRoot")).toString();
            const QString overlayRoot = QDir(launcherRoot.isEmpty() ? target : launcherRoot)
                .filePath(QStringLiteral("tools/attention"));
            if (!detail::ensureManagedDirectory(overlayRoot)) {
                return withRollback(failure(QStringLiteral("io_error"),
                    QStringLiteral("Unable to create the SageAttention overlay directory")), true);
            }
            QJsonObject attentionRequest = sage.toObject();
            attentionRequest.insert(QStringLiteral("pythonPath"), pythonPath);
            attentionRequest.insert(QStringLiteral("workingDirectory"), plannedComfy);
            attentionRequest.insert(QStringLiteral("overlayRoot"), overlayRoot);
            attentionRequest.insert(QStringLiteral("network"), network);
            attention = cj::packages::invoke(QStringLiteral("packages.attention.install"), attentionRequest,
                context.progress, context.cancelled, currentLog);
            if (!attention.value(QStringLiteral("ok")).toBool()
                && attention.value(QStringLiteral("code")) != QStringLiteral("unsupported")) {
                return withRollback(attention, true);
            }
            if (attention.value(QStringLiteral("gpuTested")).toBool())
                overlay = attention.value(QStringLiteral("overlayPath")).toString();
        }
        logLine(QStringLiteral("首装工作流：执行 ComfyUI 本地 HTTP 健康检查。"));
        const QJsonObject health = healthCheck(pythonPath, plannedComfy, gitPath, overlay,
            bootstrapRequest, context.progress, context.cancelled);
        if (!health.value(QStringLiteral("ok")).toBool()) {
            return withRollback(health, true);
        }
        logLine(QStringLiteral("首装工作流：HTTP 健康检查通过。"));
        QJsonObject profile{
            {QStringLiteral("Id"), plannedProfileId},
            {QStringLiteral("RootPath"), target},
            {QStringLiteral("ComfyPath"), plannedComfy},
            {QStringLiteral("PythonPath"), pythonPath},
            {QStringLiteral("GitPath"), gitPath},
        };
        const QJsonValue instanceRoot = property(plan, QStringLiteral("InstanceRoot"));
        if (instanceRoot.isString() && !instanceRoot.toString().isEmpty()) {
            profile.insert(QStringLiteral("InstanceRoot"), instanceRoot);
        }
        if (!overlay.isEmpty()) {
            auto launch = plan.value(QStringLiteral("Launch")).toObject();
            launch.insert(QStringLiteral("Attention"), QStringLiteral("sage"));
            profile.insert(QStringLiteral("Launch"), launch);
            profile.insert(QStringLiteral("SageAttention"), QJsonObject{
                {QStringLiteral("Available"), true},
                {QStringLiteral("PythonPath"), pythonPath},
                {QStringLiteral("OverlayPath"), overlay},
            });
        }
        return withRollback(QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("Profile"), profile},
            {QStringLiteral("Ownership"), ownership},
            {QStringLiteral("PackagesResult"), prepared},
            {QStringLiteral("Kernel"), QJsonObject{
                 {QStringLiteral("version"), kComfyVersion},
                 {QStringLiteral("commit"), revision},
                 {QStringLiteral("head"), head},
             }},
            {QStringLiteral("Health"), health},
            {QStringLiteral("SageAttention"), attention},
        }, true);
    } catch (const BootstrapError& error) {
        return withRollback(failure(error.code, error.message, error.retryable),
            packagesInvoked);
    } catch (const std::exception& error) {
        return withRollback(failure(QStringLiteral("workflow_failed"),
            QStringLiteral("Environment workflow failed: %1").arg(QString::fromUtf8(error.what()))),
            packagesInvoked);
    }
}

QJsonObject environmentWorkflow(const cj::environment::WorkflowContext& context)
{
    if (context.action == QStringLiteral("environment.rollback")) {
        return rollbackWorkflow(context);
    }
    if (context.action == QStringLiteral("environment.create")) {
        return createEnvironmentWorkflow(context);
    }
    return failure(QStringLiteral("unsupported_workflow"),
        QStringLiteral("Unsupported environment workflow action: ") + context.action);
}

QJsonObject handleCatalog(const QJsonObject& request)
{
    const QString root = optionalString(request, QStringLiteral("root")).trimmed();
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("python"), QJsonObject{
             {QStringLiteral("version"), kPythonVersion},
             {QStringLiteral("url"), kPythonUrl},
             {QStringLiteral("sha256"), kPythonSha256},
             {QStringLiteral("installerName"), kPythonInstallerName},
             {QStringLiteral("signer"), QStringLiteral("Python Software Foundation")},
         }},
        {QStringLiteral("git"), QJsonObject{
             {QStringLiteral("version"), kGitVersion},
             {QStringLiteral("url"), kGitUrl},
             {QStringLiteral("sha256"), kGitSha256},
             {QStringLiteral("archiveName"), kGitArchiveName},
         }},
        {QStringLiteral("comfyui"), QJsonObject{
             {QStringLiteral("version"), kComfyVersion},
             {QStringLiteral("commit"), kComfyCommit},
             {QStringLiteral("repository"),
              QStringLiteral("https://github.com/Comfy-Org/ComfyUI.git")},
         }},
        {QStringLiteral("torch"), QJsonObject{
             {QStringLiteral("packages"),
              QJsonArray{
                  QStringLiteral("torch==2.14.0+cu130"),
                  QStringLiteral("torchvision==0.29.0+cu130"),
                  QStringLiteral("torchaudio==2.11.0+cu130"),
              }},
             {QStringLiteral("indexUrl"), kTorchIndexUrl},
             {QStringLiteral("expectedCuda"), QStringLiteral("13.0")},
             {QStringLiteral("requireCuda"), true},
         }},
        {QStringLiteral("root"), root},
    };
}

QJsonObject handleDetect(const QJsonObject& request, const CancelledCallback& cancelled)
{
    const QString root = optionalString(request, QStringLiteral("root"));
    const QString normalizedRoot =
        root.trimmed().isEmpty() ? QString() : normalizedAbsolutePath(root, QStringLiteral("root"));
    const DetectedTool python = detectPython(normalizedRoot, request, cancelled);
    const DetectedTool git = detectGit(normalizedRoot, request, cancelled);
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("python"),
         toolToJson(python,
             python.found && python.version == kPythonVersion)},
        {QStringLiteral("git"),
         toolToJson(git, git.found && git.version == kGitVersion)},
    };
}

QJsonObject handleDownload(const QJsonObject& request, const ProgressCallback& progress,
    const CancelledCallback& cancelled)
{
    const QString root = configuredRoot(request);
    const QString tool = optionalString(request, QStringLiteral("tool"));
    const QString path =
        downloadPinned(root, tool, currentNetworkObject(request), progress, cancelled);
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("tool"), tool.toLower()},
        {QStringLiteral("path"), path},
        {QStringLiteral("sha256"),
         tool.compare(QStringLiteral("git"), Qt::CaseInsensitive) == 0 ? kGitSha256 : kPythonSha256},
    };
}

QJsonObject handleEnsure(const QJsonObject& request, const ProgressCallback& progress,
    const CancelledCallback& cancelled)
{
    const QString root = configuredRoot(request);
    const QJsonObject network = currentNetworkObject(request);
    const QString only = optionalString(request, QStringLiteral("tool")).trimmed().toLower();
    QJsonObject result{{QStringLiteral("ok"), true}, {QStringLiteral("root"), root}};
    if (only.isEmpty() || only == QStringLiteral("python")) {
        const QString python = ensurePython(root, network, progress, cancelled);
        result.insert(QStringLiteral("python"), QJsonObject{
            {QStringLiteral("path"), python}, {QStringLiteral("version"), kPythonVersion}});
    }
    if (only.isEmpty() || only == QStringLiteral("git")) {
        const QString git = ensureGit(root, network, progress, cancelled);
        result.insert(QStringLiteral("git"), QJsonObject{
            {QStringLiteral("path"), git}, {QStringLiteral("version"), kGitVersion}});
    }
    if (!only.isEmpty() && only != QStringLiteral("python") && only != QStringLiteral("git")) {
        fail(QStringLiteral("invalid_arguments"), QStringLiteral("tool must be python, git or empty"));
    }
    return result;
}

struct ExecutionScope {
    QJsonObject previousNetwork;
    QJsonObject previousRequest;
    LogCallback previousLog;
    ExecutionScope(const QJsonObject& network, const QJsonObject& request, LogCallback log)
        : previousNetwork(currentNetwork), previousRequest(currentBootstrapRequest),
          previousLog(currentLog)
    {
        currentNetwork = network;
        currentBootstrapRequest = request;
        currentLog = std::move(log);
    }
    ~ExecutionScope()
    {
        currentNetwork = previousNetwork;
        currentBootstrapRequest = previousRequest;
        currentLog = previousLog;
    }
};

QJsonObject dispatch(const QString& operation, const QJsonObject& request,
    const ProgressCallback& progress, const CancelledCallback& cancelled,
    const LogCallback& log)
{
    if (operation == QStringLiteral("bootstrap.catalog")) {
        return handleCatalog(request);
    }
    if (operation == QStringLiteral("bootstrap.tools.detect")) {
        ExecutionScope scope(currentNetworkObject(request), request, log);
        return handleDetect(request, cancelled);
    }
    if (operation == QStringLiteral("bootstrap.tools.download")) {
        ExecutionScope scope(currentNetworkObject(request), request, log);
        return handleDownload(request, progress, cancelled);
    }
    if (operation == QStringLiteral("bootstrap.tools.ensure")
        || operation == QStringLiteral("bootstrap.tools.ensurePython")
        || operation == QStringLiteral("bootstrap.tools.ensureGit")) {
        ExecutionScope scope(currentNetworkObject(request), request, log);
        QJsonObject effective = request;
        if (operation == QStringLiteral("bootstrap.tools.ensurePython")) {
            effective.insert(QStringLiteral("tool"), QStringLiteral("python"));
        } else if (operation == QStringLiteral("bootstrap.tools.ensureGit")) {
            effective.insert(QStringLiteral("tool"), QStringLiteral("git"));
        }
        return handleEnsure(effective, progress, cancelled);
    }
    if (operation == QStringLiteral("bootstrap.environment.create")) {
        ExecutionScope scope(currentNetworkObject(request), request, log);
        return cj::environment::invoke(QStringLiteral("environment.create"), request, progress,
            cancelled, environmentWorkflow);
    }
    return failure(QStringLiteral("invalid_operation"),
        QStringLiteral("Unsupported bootstrap operation: ") + operation);
}

} // namespace

QStringList operations()
{
    return {
        QStringLiteral("bootstrap.catalog"),
        QStringLiteral("bootstrap.environment.create"),
        QStringLiteral("bootstrap.tools.detect"),
        QStringLiteral("bootstrap.tools.download"),
        QStringLiteral("bootstrap.tools.ensure"),
        QStringLiteral("bootstrap.tools.ensureGit"),
        QStringLiteral("bootstrap.tools.ensurePython"),
    };
}

QJsonObject invoke(const QString& operation, const QJsonObject& request,
    ProgressCallback progress, CancelledCallback cancelled, LogCallback log)
{
    if (operation.trimmed().isEmpty()) {
        return failure(QStringLiteral("invalid_operation"),
            QStringLiteral("operation must not be empty"));
    }
    if (!operations().contains(operation)) {
        return failure(QStringLiteral("invalid_operation"),
            QStringLiteral("Unsupported bootstrap operation: ") + operation);
    }
    try {
        return dispatch(operation, request, progress, cancelled, log);
    } catch (const BootstrapError& error) {
        return failure(error.code, error.message, error.retryable);
    } catch (const std::exception& error) {
        return failure(QStringLiteral("internal_error"), QString::fromUtf8(error.what()));
    }
}

QJsonObject invoke(const QJsonObject& request, ProgressCallback progress,
    CancelledCallback cancelled, LogCallback log)
{
    const QJsonValue operationValue = property(request, QStringLiteral("operation"));
    const QJsonValue opValue = property(request, QStringLiteral("op"));
    const QString operation = operationValue.isString()
        ? operationValue.toString()
        : (opValue.isString() ? opValue.toString() : QString());
    return invoke(operation, request, std::move(progress), std::move(cancelled), std::move(log));
}

void registerEnvironmentExecutor()
{
    cj::environment::setWorkflowExecutor(
        [](const cj::environment::WorkflowContext& context) {
            return environmentWorkflow(context);
        });
}

void clearEnvironmentExecutor()
{
    cj::environment::clearWorkflowExecutor();
}

} // namespace cj::bootstrap
