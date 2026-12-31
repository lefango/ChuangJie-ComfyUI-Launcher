#include "LauncherUpdate.hpp"

#include "cj/native/launcher_paths.hpp"
#include "network_transport.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QNetworkProxy>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QTextDocumentFragment>
#include <QVersionNumber>

#include <windows.h>

#include <utility>

namespace {
const QString repository = QStringLiteral("https://github.com/lefango/ChuangJie-ComfyUI-Launcher");
const QUrl latestApi(QStringLiteral("https://api.github.com/repos/lefango/ChuangJie-ComfyUI-Launcher/releases/latest"));
const QVersionNumber currentVersion = QVersionNumber::fromString(QStringLiteral(CJ_LAUNCHER_VERSION));
constexpr qsizetype maxReleaseBytes = 2 * 1024 * 1024;

QString installerName(const QString& version)
{
    return QStringLiteral("ChuangJie-ComfyUI-Launcher-%1-win-x64-Setup.exe").arg(version);
}

QString installerUrl(const QString& version)
{
    return repository + QStringLiteral("/releases/download/v") + version + u'/' + installerName(version);
}

bool isReleaseVersion(const QString& version)
{
    static const QRegularExpression pattern(QStringLiteral(R"(\A(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\z)"));
    const auto parsed = QVersionNumber::fromString(version);
    return pattern.match(version).hasMatch() && parsed.segmentCount() == 3 && parsed.toString() == version;
}

bool validHash(const QString& hash)
{
    static const QRegularExpression pattern(QStringLiteral(R"(\A[0-9a-fA-F]{64}\z)"));
    return pattern.match(hash).hasMatch();
}

QString readableNotes(QString body, bool html)
{
    static const QRegularExpression details(QStringLiteral(R"(<details\b[^>]*>.*?</details\s*>)"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    body.remove(details);
    return (html ? QTextDocumentFragment::fromHtml(body).toPlainText() : body).trimmed();
}

bool isInstalled(const QString& installationRoot, const QString& appRoot)
{
    const QString actualRoot = cj::native::resolveLauncherPaths(appRoot).installationRoot;
    const QString target = QFileInfo(installationRoot).canonicalFilePath();
    if (target.isEmpty() || target.compare(QFileInfo(actualRoot).canonicalFilePath(), Qt::CaseInsensitive) != 0)
        return false;
    QSettings uninstall(QStringLiteral(R"(HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Uninstall\{C421811F-07ED-47AF-9AC6-F92FBD56A392}_is1)"), QSettings::NativeFormat);
    const QString registeredRoot = QFileInfo(uninstall.value(QStringLiteral("InstallLocation")).toString()).canonicalFilePath();
    if (registeredRoot.compare(target, Qt::CaseInsensitive) == 0) {
        return true;
    }
    const QDir appDirectory(appRoot);
    return appDirectory.dirName().compare(QStringLiteral("app"), Qt::CaseInsensitive) == 0
        && !appDirectory.entryList({QStringLiteral("unins*.dat")}, QDir::Files).isEmpty()
        && !appDirectory.entryList({QStringLiteral("unins*.exe")}, QDir::Files).isEmpty();
}

bool verifyInstaller(const QString& path, qint64 size, const QByteArray& expected,
                     const std::atomic_bool& cancelled)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() != size || file.peek(2) != "MZ") return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd() && !cancelled.load()) {
        const QByteArray chunk = file.read(1024 * 1024);
        if (chunk.isEmpty()) return false;
        hash.addData(chunk);
    }
    return !cancelled.load() && hash.result().toHex() == expected;
}

QString psLiteral(QString value)
{
    return u'\'' + value.replace(QStringLiteral("'"), QStringLiteral("''")) + u'\'';
}
} // namespace

LauncherUpdate::LauncherUpdate(QString dataRoot, QObject* parent)
    : QObject(parent), m_dataRoot(std::move(dataRoot))
{
    const auto paths = cj::native::resolveLauncherPaths(QCoreApplication::applicationDirPath(), m_dataRoot);
    m_appRoot = paths.appRoot;
    m_installationRoot = paths.installationRoot;
    m_idleRetry.setInterval(1000);
    connect(&m_idleRetry, &QTimer::timeout, this, &LauncherUpdate::downloadRequested);
    m_worker.setMaxThreadCount(1);
    m_progress.setInterval(250);
    connect(&m_progress, &QTimer::timeout, this, &LauncherUpdate::updateProgress);
}

LauncherUpdate::~LauncherUpdate()
{
    m_cancelled = true;
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
    }
    m_worker.waitForDone();
}

bool LauncherUpdate::active() const
{
    return m_stage != Stage::Idle;
}

QVariantMap LauncherUpdate::state() const
{
    const bool available = !m_release.version.isEmpty();
    return {{QStringLiteral("type"), QStringLiteral("launcherUpdate")},
            {QStringLiteral("message"), m_message},
            {QStringLiteral("busy"), active()},
            {QStringLiteral("available"), available},
            {QStringLiteral("canInstall"), available && isInstalled(m_installationRoot, m_appRoot)},
            {QStringLiteral("canCancel"), m_stage == Stage::Waiting || (!m_cancelled.load()
                && (m_stage == Stage::Checking || m_stage == Stage::Downloading))},
            {QStringLiteral("releaseNotes"), m_release.notes},
            {QStringLiteral("version"), m_release.version}};
}

void LauncherUpdate::execute(const QVariantMap& payload, const QJsonObject& settings)
{
    const QString action = payload.value(QStringLiteral("action"), QStringLiteral("check")).toString();
    const auto network = settings.value(QStringLiteral("Network")).toObject();
    if (action == QStringLiteral("cancel")) {
        cancel();
    } else if (!active() && action == QStringLiteral("check")) {
        check(network);
    } else if ((!active() || m_stage == Stage::Waiting) && action == QStringLiteral("install")) {
        m_idleRetry.stop();
        download(network);
    } else if (!active() && action == QStringLiteral("releasePage") && !m_release.version.isEmpty()) {
        const QUrl page(repository + QStringLiteral("/releases/tag/v") + m_release.version);
        if (!QDesktopServices::openUrl(page)) publish(QStringLiteral("无法打开发布页面。"));
    }
}

void LauncherUpdate::cancel()
{
    if (m_stage == Stage::Waiting) {
        m_idleRetry.stop();
        finish(QStringLiteral("已取消更新。"));
        return;
    }
    if (m_stage != Stage::Checking && m_stage != Stage::Downloading) return;
    if (m_cancelled.exchange(true)) return;
    if (m_reply) {
        m_reply->abort();
    } else {
        publish(QStringLiteral("正在取消启动器更新…"));
    }
}

void LauncherUpdate::publish(const QString& message)
{
    m_message = message;
    emit eventReceived(state());
}

void LauncherUpdate::finish(const QString& message)
{
    m_stage = Stage::Idle;
    publish(message);
}

void LauncherUpdate::check(const QJsonObject& network)
{
    m_release = {};
    QNetworkProxy proxy;
    QString error;
    if (!cj::network::MirrorRouter::parseProxy(network.value(QStringLiteral("ProxyAddress")).toString(), &proxy, &error)) {
        finish(QStringLiteral("无法检查更新：%1").arg(error));
        return;
    }
    m_network.setProxy(proxy);
    m_cancelled = false;
    m_stage = Stage::Checking;
    publish(QStringLiteral("正在检查 GitHub 新版本…"));
    requestRelease(false);
}

void LauncherUpdate::requestRelease(bool fallback)
{
    const QUrl address = fallback ? QUrl(repository + QStringLiteral("/releases/latest")) : latestApi;
    QNetworkRequest request(address);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setRawHeader("User-Agent", "ChuangJie-ComfyUI-Launcher/" CJ_LAUNCHER_VERSION);
    request.setRawHeader("Accept", fallback ? "text/html" : "application/vnd.github+json");
    if (!fallback) request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    m_response.clear();
    auto* reply = m_network.get(request);
    m_reply = reply;
    reply->setReadBufferSize(maxReleaseBytes + 1);
    QTimer::singleShot(20000, reply, [reply] {
        if (reply->isRunning()) reply->abort();
    });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        m_response.append(reply->read(maxReleaseBytes + 1 - m_response.size()));
        if (m_response.size() > maxReleaseBytes) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, fallback] {
        m_reply.clear();
        finishCheck(reply, fallback);
        reply->deleteLater();
    });
}

void LauncherUpdate::finishCheck(QNetworkReply* reply, bool fallback)
{
    if (m_cancelled.load()) {
        finish(QStringLiteral("已取消检查更新。"));
        return;
    }
    if (m_response.size() <= maxReleaseBytes)
        m_response.append(reply->read(maxReleaseBytes + 1 - m_response.size()));
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!fallback && (status == 429 || (status == 403 && (reply->rawHeader("X-RateLimit-Remaining") == "0"
        || reply->hasRawHeader("Retry-After"))))) {
        requestRelease(true);
        return;
    }
    if (m_response.size() > maxReleaseBytes) {
        finish(QStringLiteral("GitHub 发布说明超过允许大小。"));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        finish(QStringLiteral("检查更新失败：%1").arg(reply->errorString()));
        return;
    }

    Release candidate;
    QString digest;
    if (fallback) {
        static const QRegularExpression description(QStringLiteral(R"(<div\b(?=[^>]*\bdata-test-selector="body-content")[^>]*>(.*?)</div\s*>)"),
            QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
        static const QRegularExpression marker(QStringLiteral(R"(CHUANGJIE_UPDATE_V1\|([^|<>\s]+)\|([^|<>\s]+)\|([1-9]\d*)\|([0-9a-fA-F]{64})(?![0-9a-fA-F]))"));
        const auto body = description.match(QString::fromUtf8(m_response));
        const auto fields = marker.match(QTextDocumentFragment::fromHtml(body.captured(1)).toPlainText());
        candidate.version = fields.captured(1);
        candidate.fileName = fields.captured(2);
        candidate.size = fields.captured(3).toLongLong();
        digest = fields.captured(4);
        candidate.notes = readableNotes(body.captured(1), true);
        if (reply->url() == QUrl(repository + QStringLiteral("/releases/tag/v") + candidate.version)) {
            candidate.url = QUrl(installerUrl(candidate.version));
        }
    } else {
        const auto release = QJsonDocument::fromJson(m_response).object();
        const QString tag = release.value(QStringLiteral("tag_name")).toString();
        if (!release.value(QStringLiteral("draft")).isBool() || release.value(QStringLiteral("draft")).toBool()
            || !release.value(QStringLiteral("prerelease")).isBool() || release.value(QStringLiteral("prerelease")).toBool()
            || !tag.startsWith(u'v') || !isReleaseVersion(tag.mid(1))) {
            finish(QStringLiteral("GitHub 未返回有效的正式版本。"));
            return;
        }
        candidate.version = tag.mid(1);
        if (QVersionNumber::fromString(candidate.version) <= currentVersion) {
            m_release = {};
            finish(QStringLiteral("当前已是最新版本 %1").arg(currentVersion.toString()));
            return;
        }
        candidate.notes = readableNotes(release.value(QStringLiteral("body")).toString(), false);
        QJsonObject installer;
        for (const QJsonValue& value : release.value(QStringLiteral("assets")).toArray()) {
            const auto asset = value.toObject();
            if (asset.value(QStringLiteral("name")).toString() != installerName(candidate.version)) continue;
            if (!installer.isEmpty()) {
                finish(QStringLiteral("发布中存在重复的正式安装包。"));
                return;
            }
            installer = asset;
        }
        const QString apiDigest = installer.value(QStringLiteral("digest")).toString();
        if (apiDigest.startsWith(QStringLiteral("sha256:"))) digest = apiDigest.mid(7);
        candidate.fileName = installer.value(QStringLiteral("name")).toString();
        candidate.size = installer.value(QStringLiteral("size")).toInteger();
        if (installer.value(QStringLiteral("state")).toString() == QStringLiteral("uploaded")) {
            candidate.url = QUrl(installer.value(QStringLiteral("browser_download_url")).toString());
        }
    }
    if (!isReleaseVersion(candidate.version) || candidate.url != QUrl(installerUrl(candidate.version))
        || candidate.fileName != installerName(candidate.version) || candidate.size <= 0 || !validHash(digest)) {
        finish(QStringLiteral("新版发布缺少有效的完整安装包及 SHA-256 校验信息。"));
        return;
    }
    if (QVersionNumber::fromString(candidate.version) <= currentVersion) {
        m_release = {};
        finish(QStringLiteral("当前已是最新版本 %1").arg(currentVersion.toString()));
        return;
    }
    candidate.sha256 = digest.toLatin1().toLower();
    m_release = std::move(candidate);
    finish(QStringLiteral("发现新版本 %1，当前版本 %2").arg(m_release.version, currentVersion.toString()));
    if (isInstalled(m_installationRoot, m_appRoot)) emit downloadRequested();
}

void LauncherUpdate::download(const QJsonObject& network)
{
    if (m_release.version.isEmpty()) return;
    if (!isInstalled(m_installationRoot, m_appRoot)) {
        finish(QStringLiteral("便携版可从发布页面获取新版。"));
        return;
    }
    QNetworkProxy proxy;
    QString error;
    if (!cj::network::MirrorRouter::parseProxy(network.value(QStringLiteral("ProxyAddress")).toString(), &proxy, &error)) {
        finish(QStringLiteral("无法下载更新：%1").arg(error));
        return;
    }
    const auto selected = network.value(QStringLiteral("Mirrors")).toObject().value(QStringLiteral("launcher")).toString();
    const QString custom = selected.startsWith(QStringLiteral("https://")) ? selected : QString{};
    const QString choice = custom.isEmpty() ? selected : QStringLiteral("custom");
    const auto candidates = cj::network::DownloadMirrors::candidates(m_release.url, QStringLiteral("launcher"),
        !choice.isEmpty(), choice, custom, true);
    const QString cacheRoot = QDir(m_installationRoot).filePath(QStringLiteral("tools/downloads/launcher-updates"));
    if (!QDir().mkpath(cacheRoot)) {
        finish(QStringLiteral("无法创建启动器更新目录。"));
        return;
    }
    m_installerPath = QDir(cacheRoot).filePath(m_release.fileName);
    const Release release = m_release;
    const QString destination = m_installerPath;
    m_cancelled = false;
    m_downloaded = 0;
    m_stage = Stage::Downloading;
    m_elapsed.start();
    m_progress.start();
    publish(QStringLiteral("正在准备下载 %1…").arg(release.version));
    m_worker.start([this, release, destination, candidates, proxy] {
        QString failure;
        bool verified = false;
        QLockFile lock(destination + QStringLiteral(".lock"));
        if (!lock.tryLock()) {
            failure = QStringLiteral("另一个启动器正在下载此版本。");
        } else if (verifyInstaller(destination, release.size, release.sha256, m_cancelled)) {
            verified = true;
        } else if (!m_cancelled.load()) {
            const auto result = cj::network::DownloadService::download(candidates, destination, release.sha256, proxy, {},
                [this](qint64 bytes, std::optional<qint64>) { m_downloaded = bytes; },
                [this] { return m_cancelled.load(); });
            verified = result.succeeded() && verifyInstaller(destination, release.size, release.sha256, m_cancelled);
            if (!verified) {
                failure = result.succeeded() ? QStringLiteral("安装包大小、格式或 SHA-256 校验失败。") : result.message;
            }
        }
        QMetaObject::invokeMethod(this, [this, verified, failure] {
            m_progress.stop();
            if (m_cancelled.load()) {
                finish(QStringLiteral("已取消更新。"));
            } else if (!verified) {
                finish(QStringLiteral("下载更新失败：%1").arg(failure));
            } else {
                m_stage = Stage::Ready;
                publish(QStringLiteral("安装包已通过校验，正在准备安装…"));
                emit installRequested();
            }
        }, Qt::QueuedConnection);
    });
}

void LauncherUpdate::updateProgress()
{
    if (m_cancelled.load()) return;
    constexpr double mib = 1024.0 * 1024.0;
    const qint64 received = qMin(m_downloaded.load(), m_release.size);
    const double seconds = qMax(1.0, m_elapsed.elapsed() / 1000.0);
    const QString counts = QStringLiteral("%1 / %2 MiB").arg(received / mib, 0, 'f', 1).arg(m_release.size / mib, 0, 'f', 1);
    if (received >= m_release.size) {
        publish(QStringLiteral("正在校验安装包 %1").arg(counts));
    } else if (received > 0) {
        const double rate = received / seconds;
        publish(QStringLiteral("正在下载 %1 · %2 MiB/s · 约 %3 秒")
            .arg(counts).arg(rate / mib, 0, 'f', 1).arg(qRound64((m_release.size - received) / rate)));
    }
}

void LauncherUpdate::waitForIdle()
{
    if (m_release.version.isEmpty() || (m_stage != Stage::Idle && m_stage != Stage::Ready)) return;
    m_stage = Stage::Waiting;
    m_idleRetry.start();
    publish(QStringLiteral("新版 %1 已就绪，ComfyUI 停止且当前任务完成后会自动更新。").arg(m_release.version));
}

void LauncherUpdate::deferInstall(const QString& reason)
{
    if (m_stage == Stage::Ready) finish(reason);
}

bool LauncherUpdate::launchInstaller()
{
    if (m_stage != Stage::Ready) return false;
    if (!isInstalled(m_installationRoot, m_appRoot)) {
        deferInstall(QStringLiteral("安装目录已更改，请从发布页面下载安装包。"));
        return false;
    }
    const QString logDirectory = QDir(m_dataRoot).filePath(QStringLiteral("logs"));
    if (!QDir().mkpath(logDirectory)) {
        deferInstall(QStringLiteral("无法创建更新日志目录。"));
        return false;
    }
    const auto path = [](const QString& value) { return psLiteral(QDir::toNativeSeparators(value)); };
    const QString executable = QCoreApplication::applicationFilePath();
    const QString script = QStringLiteral(R"PS(
$ErrorActionPreference = 'Stop'
$setup = %1
$root = %2
$data = %3
$log = %4
$launcher = %5
try {
    $parent = Get-Process -Id %6 -ErrorAction SilentlyContinue
    if ($parent -and !$parent.WaitForExit(120000)) {
        'Launcher did not exit; update deferred' | Out-File -LiteralPath $log -Append -Encoding utf8
        exit 1
    }
    if ((Get-Item -LiteralPath $setup).Length -ne %7 -or (Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash -ne %8) {
        throw 'Installer verification failed'
    }
    $arguments = @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/NOCLOSEAPPLICATIONS',
        '/NORESTARTAPPLICATIONS',('/DIR="'+$root+'"'),('/LOG="'+$log+'"'))
    $process = Start-Process -FilePath $setup -ArgumentList $arguments -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw ('Installer exit code '+$process.ExitCode) }
} catch { $_ | Out-File -LiteralPath $log -Append -Encoding utf8 }
if (Test-Path -LiteralPath $launcher) {
    Start-Process -FilePath $launcher -WorkingDirectory $root -ArgumentList @('--skip-launcher-update-once','--data-root',('"'+$data+'"'))
}
)PS").arg(path(m_installerPath), path(m_installationRoot), path(m_dataRoot),
        path(QDir(logDirectory).filePath(QStringLiteral("launcher-update.log"))), path(executable),
        QString::number(QCoreApplication::applicationPid()), QString::number(m_release.size),
        psLiteral(QString::fromLatin1(m_release.sha256)));
    wchar_t systemDirectory[MAX_PATH]{};
    const UINT length = GetSystemDirectoryW(systemDirectory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        deferInstall(QStringLiteral("无法定位 Windows 更新助手。"));
        return false;
    }
    const QByteArray encoded(reinterpret_cast<const char*>(script.utf16()), script.size() * sizeof(char16_t));
    QProcess helper;
    helper.setProgram(QDir(QString::fromWCharArray(systemDirectory, length)).filePath(QStringLiteral("WindowsPowerShell/v1.0/powershell.exe")));
    helper.setArguments({QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-EncodedCommand"),
                         QString::fromLatin1(encoded.toBase64())});
    helper.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
        arguments->flags |= CREATE_NO_WINDOW;
        arguments->startupInfo->dwFlags |= STARTF_USESHOWWINDOW;
        arguments->startupInfo->wShowWindow = SW_HIDE;
    });
    if (!helper.startDetached()) {
        deferInstall(QStringLiteral("启动更新安装助手失败：%1").arg(helper.errorString()));
        return false;
    }
    m_stage = Stage::Installing;
    publish(QStringLiteral("正在退出启动器并安装 %1…").arg(m_release.version));
    return true;
}
