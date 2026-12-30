#include "cj/business/tela/tela_service.hpp"

#include "tela_zip.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThread>
#include <QXmlStreamReader>

#include <algorithm>
#include <chrono>

namespace cj::tela {

namespace {

constexpr qint64 MaxReleaseArchiveBytes = 8LL * 1024 * 1024 * 1024;

bool isHexSha256(const QString& value)
{
    if (value.size() != 64)
        return false;
    return std::all_of(value.cbegin(), value.cend(), [](QChar ch) {
        const ushort code = ch.unicode();
        return (code >= '0' && code <= '9') || (code >= 'a' && code <= 'f')
            || (code >= 'A' && code <= 'F');
    });
}

bool isLoopbackHost(const QString& host)
{
    return host.compare(QStringLiteral("127.0.0.1"), Qt::CaseInsensitive) == 0
        || host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0
        || host == QStringLiteral("::1");
}

bool isControlOrUnsafe(const QString& value)
{
    if (value.trimmed().isEmpty())
        return true;
    return std::any_of(value.cbegin(), value.cend(), [](QChar ch) {
        if (ch.category() == QChar::Other_Control)
            return true;
        return ch == QLatin1Char('/') || ch == QLatin1Char('\\') || ch == QLatin1Char(':')
            || ch == QLatin1Char('"') || ch == QLatin1Char('<') || ch == QLatin1Char('>')
            || ch == QLatin1Char('|');
    });
}

TelaError validateToken(const QString& value, const QString& label)
{
    if (isControlOrUnsafe(value) || value == QStringLiteral(".") || value == QStringLiteral("..")
        || value.size() > 128)
        return failure(QStringLiteral("invalid_version"), QStringLiteral("%1无效。").arg(label));
    return {};
}

bool stableTagText(const QString& tag)
{
    if (tag.isEmpty() || tag.contains(QLatin1Char('-')) || tag.contains(QLatin1Char('/'))
        || tag.contains(QLatin1Char('\\')) || tag.contains(QStringLiteral("..")))
        return false;
    return std::all_of(tag.cbegin(), tag.cend(), [](QChar ch) {
        return ch.isLetterOrNumber() || ch == QLatin1Char('.') || ch == QLatin1Char('_');
    });
}

QString encodedComponent(const QString& value)
{
    return QString::fromLatin1(QUrl::toPercentEncoding(value));
}

TelaError ensureHttpSuccess(const TelaHttpResult& response, const QString& action)
{
    if (!response.networkOk()) {
        if (response.cancelled)
            return failure(QStringLiteral("cancelled"), action + QStringLiteral("已取消。"));
        if (response.timedOut)
            return failure(QStringLiteral("timeout"), action + QStringLiteral("超时。"));
        return failure(QStringLiteral("network_error"),
            action + QStringLiteral("失败：") + response.error);
    }
    if (response.success())
        return {};
    if (response.status == 403 || response.status == 429)
        return failure(QStringLiteral("rate_limited"),
            action + QStringLiteral("被 GitHub 限流（HTTP %1）。").arg(response.status));
    return failure(QStringLiteral("http_error"),
        QStringLiteral("%1（HTTP %2）。").arg(action).arg(response.status));
}

TelaError sha256File(const QString& path, TelaCancelled cancelled, QString* digest,
    qint64* size)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法读取 Tela 安装包。"));
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 total = 0;
    while (!file.atEnd()) {
        if (cancelled && cancelled())
            return failure(QStringLiteral("cancelled"), QStringLiteral("Tela 安装包校验已取消。"));
        const QByteArray chunk = file.read(1024 * 1024);
        if (chunk.isEmpty() && !file.atEnd())
            return failure(QStringLiteral("io_error"), QStringLiteral("读取 Tela 安装包失败。"));
        hash.addData(chunk);
        total += chunk.size();
    }
    if (digest != nullptr)
        *digest = QString::fromLatin1(hash.result().toHex());
    if (size != nullptr)
        *size = total;
    return {};
}

bool sleepInterruptible(std::chrono::milliseconds duration, const TelaCancelled& cancelled)
{
    const auto deadline = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < deadline) {
        if (cancelled && cancelled())
            return false;
        QThread::msleep(
            static_cast<unsigned long>(std::min<std::chrono::milliseconds>(
                std::chrono::milliseconds{100}, duration).count()));
    }
    return true;
}

TelaError findExecutable(const QString& root, QString* executable)
{
    QStringList pending{QFileInfo(root).absoluteFilePath()};
    while (!pending.isEmpty()) {
        const QString directory = pending.takeFirst();
        if (auto error = TelaPathPolicy::ensureNoReparse(directory); !error.ok)
            return error;
        const QFileInfoList entries = QDir(directory).entryInfoList(
            QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
        for (const QFileInfo& entry : entries) {
            if (auto error = TelaPathPolicy::ensureNoReparse(entry.absoluteFilePath());
                !error.ok)
                return error;
            if (entry.isDir()) {
                pending.append(entry.absoluteFilePath());
                continue;
            }
            const QString name = entry.fileName();
            if ((name.compare(QStringLiteral("tela.exe"), Qt::CaseInsensitive) == 0
                    || name.compare(QStringLiteral("tela"), Qt::CaseInsensitive) == 0)
                && entry.size() > 0) {
                *executable = QDir::cleanPath(entry.absoluteFilePath());
                return {};
            }
        }
    }
    return failure(QStringLiteral("invalid_archive"),
        QStringLiteral("Tela ZIP 中缺少 tela.exe。"));
}

QString receiptPath(const QString& directory)
{
    return QDir(directory).filePath(QStringLiteral(".tela-receipt.json"));
}

QString nativeRelative(const QString& directory, const QString& file)
{
    return QDir::toNativeSeparators(QDir(directory).relativeFilePath(file));
}

} // namespace

TelaUpdateService::TelaUpdateService(QString installationRoot, TelaDownloadPort& downloads,
    TelaProcessPort& process, TelaHttpPort& http, TelaUpdateOptions options)
    : installationRoot_(QFileInfo(installationRoot).absoluteFilePath())
    , downloads_(downloads)
    , process_(process)
    , http_(http)
    , options_(std::move(options))
{
}

QString TelaUpdateService::managedRootPath() const
{
    return QDir(installationRoot_).filePath(QStringLiteral("tools/tela"));
}

QString TelaUpdateService::managedRoot() const
{
    return managedRootPath();
}

QString TelaUpdateService::versionsRoot() const
{
    return QDir(managedRootPath()).filePath(QStringLiteral("versions"));
}

QString TelaUpdateService::currentMetadataPath() const
{
    return QDir(managedRootPath()).filePath(QStringLiteral("current.json"));
}

QString TelaUpdateService::repository() const
{
    return QStringLiteral("sfumato-ai/tela");
}

QString TelaUpdateService::versionDirectory(const QString& version,
    const QString& variant) const
{
    if (isControlOrUnsafe(version) || version == QStringLiteral(".")
        || version == QStringLiteral(".."))
        return {};
    if (isControlOrUnsafe(variant) || variant == QStringLiteral(".")
        || variant == QStringLiteral(".."))
        return {};
    return QDir(versionsRoot()).filePath(QStringLiteral("%1-%2").arg(version, variant));
}

bool TelaUpdateService::localEndpointAllowed(const QUrl& url) const
{
    return options_.allowLocalTestEndpoints && url.isValid() && !url.userInfo().contains(QLatin1Char('@'))
        && (url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https"))
        && isLoopbackHost(url.host());
}

bool TelaUpdateService::isAllowedDownloadHost(const QString& host) const
{
    return host.compare(QStringLiteral("github.com"), Qt::CaseInsensitive) == 0
        || host.compare(QStringLiteral("objects.githubusercontent.com"), Qt::CaseInsensitive) == 0
        || host.compare(QStringLiteral("release-assets.githubusercontent.com"), Qt::CaseInsensitive)
        == 0;
}

bool TelaUpdateService::metadataUrlAllowed(const QUrl& url, bool officialApi) const
{
    if (localEndpointAllowed(url))
        return true;
    if (!url.isValid() || url.scheme() != QStringLiteral("https"))
        return false;
    if (officialApi) {
        return url.host().compare(QStringLiteral("api.github.com"), Qt::CaseInsensitive) == 0
            && url.path(QUrl::FullyEncoded)
                .toLower()
                .contains(QStringLiteral("/repos/sfumato-ai/tela/releases"));
    }
    if (url.host().compare(QStringLiteral("github.com"), Qt::CaseInsensitive) != 0)
        return false;
    const QString path = url.path(QUrl::FullyEncoded).toLower();
    return path == QStringLiteral("/sfumato-ai/tela/releases/latest")
        || path == QStringLiteral("/sfumato-ai/tela/releases.atom");
}

bool TelaUpdateService::releaseAssetUrlAllowed(const QUrl& url, const QString& version,
    const QString& fileName) const
{
    if (localEndpointAllowed(url))
        return true;
    if (!url.isValid() || url.scheme() != QStringLiteral("https")
        || !isAllowedDownloadHost(url.host()))
        return false;
    if (url.host().compare(QStringLiteral("github.com"), Qt::CaseInsensitive) == 0) {
        const QString expected = QStringLiteral("/%1/releases/download/%2/%3")
                                     .arg(repository(), encodedComponent(version),
                                         encodedComponent(fileName));
        return url.path(QUrl::FullyEncoded).compare(expected, Qt::CaseInsensitive) == 0;
    }
    return true;
}

TelaError TelaUpdateService::validateReleaseAsset(const TelaReleaseAsset& asset,
    bool allowLocal)
{
    if (auto error = validateToken(asset.version, QStringLiteral("Tela 版本标识")); !error.ok)
        return error;
    if (auto error = validateToken(asset.variant, QStringLiteral("Tela CUDA 变体")); !error.ok)
        return error;
    if (asset.variant != QStringLiteral("cu128") && asset.variant != QStringLiteral("cu134"))
        return failure(QStringLiteral("invalid_variant"),
            QStringLiteral("Tela CUDA 变体必须是 cu128 或 cu134。"));
    const QUrl& url = asset.downloadUrl;
    if (!url.isValid())
        return failure(QStringLiteral("invalid_url"), QStringLiteral("Tela 下载地址无效。"));
    if (allowLocal && (url.scheme() == QStringLiteral("http")
                          || url.scheme() == QStringLiteral("https"))
        && isLoopbackHost(url.host())) {
        // Local loopback endpoints are reserved for injected test fixtures.
    } else {
        if (url.scheme() != QStringLiteral("https"))
            return failure(QStringLiteral("invalid_url"),
                QStringLiteral("Tela 下载地址必须是 HTTPS。"));
        if (url.host().compare(QStringLiteral("github.com"), Qt::CaseInsensitive) == 0) {
            if (!url.path(QUrl::FullyEncoded)
                     .startsWith(QStringLiteral("/sfumato-ai/tela/releases/download/"),
                         Qt::CaseInsensitive))
                return failure(QStringLiteral("invalid_url"),
                    QStringLiteral("Tela 下载地址必须指向官方 Release 资产。"));
        } else if (url.host().compare(QStringLiteral("objects.githubusercontent.com"),
                       Qt::CaseInsensitive)
                != 0
            && url.host().compare(QStringLiteral("release-assets.githubusercontent.com"),
                   Qt::CaseInsensitive)
                != 0) {
            return failure(QStringLiteral("invalid_url"),
                QStringLiteral("Tela 下载地址必须来自 GitHub Release。"));
        }
    }
    if (!isHexSha256(asset.sha256))
        return failure(QStringLiteral("invalid_hash"),
            QStringLiteral("Tela Release 缺少有效 SHA-256。"));
    if (asset.size <= 0 || asset.size > MaxReleaseArchiveBytes)
        return failure(QStringLiteral("invalid_size"),
            QStringLiteral("Tela Release 文件大小无效。"));
    return {};
}

TelaError TelaUpdateService::readRemoteSize(const QUrl& url, TelaCancelled cancelled,
    qint64* size) const
{
    TelaHttpRequest request;
    request.method = QByteArrayLiteral("HEAD");
    request.url = url;
    request.timeoutMs = 20'000;
    request.maxResponseBytes = 64 * 1024;
    request.headers.insert(QStringLiteral("User-Agent"),
        QStringLiteral("ChuangJie-Launcher-Tela/1.0"));
    const TelaHttpResult response = http_.request(request, std::move(cancelled));
    if (auto error = ensureHttpSuccess(response, QStringLiteral("读取 Tela Release 文件大小"));
        !error.ok)
        return error;
    const QString length = response.headers.value(QStringLiteral("content-length"));
    bool ok = false;
    const qint64 parsed = length.toLongLong(&ok);
    if (!ok || parsed <= 0)
        return failure(QStringLiteral("size_unknown"),
            QStringLiteral("Tela Release 未提供文件大小。"));
    *size = parsed;
    return {};
}

TelaError TelaUpdateService::readChecksums(const QUrl& url, TelaCancelled cancelled,
    QMap<QString, QString>* checksums) const
{
    TelaHttpRequest request;
    request.url = url;
    request.timeoutMs = 20'000;
    request.maxResponseBytes = 2 * 1024 * 1024;
    request.headers.insert(QStringLiteral("User-Agent"),
        QStringLiteral("ChuangJie-Launcher-Tela/1.0"));
    const TelaHttpResult response = http_.request(request, std::move(cancelled));
    if (auto error = ensureHttpSuccess(response, QStringLiteral("读取 Tela SHA256SUMS"))
        ; !error.ok)
        return error;
    QMap<QString, QString> parsed;
    static const QRegularExpression pattern(
        QStringLiteral("^([0-9a-fA-F]{64})\\s+[* ]?(.+)$"));
    const QList<QByteArray> lines = response.body.split('\n');
    for (const QByteArray& rawLine : lines) {
        const QString line = QString::fromUtf8(rawLine).trimmed();
        if (line.isEmpty())
            continue;
        const QRegularExpressionMatch match = pattern.match(line);
        if (!match.hasMatch())
            continue;
        const QString name = QFileInfo(match.captured(2).trimmed()).fileName();
        parsed.insert(name, match.captured(1).toLower());
    }
    *checksums = parsed;
    return {};
}

TelaError TelaUpdateService::parseRelease(const QJsonObject& release,
    TelaCancelled cancelled, QVector<TelaReleaseAsset>* assets) const
{
    const QString version = release.value(QStringLiteral("tag_name")).toString();
    if (auto error = validateToken(version, QStringLiteral("Tela Release 版本")); !error.ok)
        return error;
    const QJsonArray values = release.value(QStringLiteral("assets")).toArray();
    if (values.isEmpty())
        return {};

    QMap<QString, QString> checksums;
    for (const QJsonValue& value : values) {
        if (!value.isObject())
            continue;
        const QJsonObject item = value.toObject();
        if (item.value(QStringLiteral("name")).toString().compare(
                QStringLiteral("SHA256SUMS.txt"), Qt::CaseInsensitive)
            != 0)
            continue;
        const QUrl checksumUrl(item.value(QStringLiteral("browser_download_url")).toString());
        if (!releaseAssetUrlAllowed(checksumUrl, version, QStringLiteral("SHA256SUMS.txt")))
            break;
        if (readChecksums(checksumUrl, cancelled, &checksums).ok)
            continue;
        break;
    }

    static const QRegularExpression zipPattern(
        QStringLiteral("^tela-windows-x86_64-(cu128|cu134)\\.zip$"),
        QRegularExpression::CaseInsensitiveOption);
    const std::optional<QString> releasePage = release.value(QStringLiteral("html_url")).isString()
        ? std::optional<QString>(release.value(QStringLiteral("html_url")).toString())
        : std::nullopt;
    for (const QJsonValue& value : values) {
        if (!value.isObject())
            continue;
        const QJsonObject item = value.toObject();
        const QString name = item.value(QStringLiteral("name")).toString();
        const QRegularExpressionMatch match = zipPattern.match(name);
        if (!match.hasMatch())
            continue;
        const QString variant = match.captured(1).toLower();
        const QUrl download(item.value(QStringLiteral("browser_download_url")).toString());
        if (!releaseAssetUrlAllowed(download, version, name))
            continue;
        QString digest = item.value(QStringLiteral("digest")).toString();
        if (digest.startsWith(QStringLiteral("sha256:"), Qt::CaseInsensitive))
            digest = digest.mid(7);
        if (!isHexSha256(digest)) {
            digest = checksums.value(name);
            if (!isHexSha256(digest))
                continue;
        }
        const qint64 size = static_cast<qint64>(
            item.value(QStringLiteral("size")).toDouble(0));
        if (size <= 0)
            continue;
        TelaReleaseAsset asset;
        asset.version = version;
        asset.variant = variant;
        asset.downloadUrl = download;
        asset.sha256 = digest.toLower();
        asset.size = size;
        asset.releasePage = releasePage;
        if (auto error = validateReleaseAsset(asset, options_.allowLocalTestEndpoints);
            !error.ok)
            continue;
        assets->append(asset);
    }
    return {};
}

TelaError TelaUpdateService::listApiReleases(const QUrl& endpoint, int maxReleases,
    TelaCancelled cancelled, QVector<TelaReleaseAsset>* assets) const
{
    TelaHttpRequest request;
    request.url = endpoint;
    request.timeoutMs = 20'000;
    request.maxResponseBytes = 8 * 1024 * 1024;
    request.headers.insert(QStringLiteral("Accept"),
        QStringLiteral("application/vnd.github+json"));
    request.headers.insert(QStringLiteral("User-Agent"),
        QStringLiteral("ChuangJie-Launcher-Tela/1.0"));
    const TelaHttpResult response = http_.request(request, cancelled);
    if (auto error = ensureHttpSuccess(response, QStringLiteral("读取 Tela Release 元数据"));
        !error.ok)
        return error;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(response.body, &parseError);
    if (parseError.error != QJsonParseError::NoError)
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela Release 元数据不是有效 JSON。"));
    QJsonArray releases;
    if (document.isArray())
        releases = document.array();
    else if (document.isObject())
        releases.append(document.object());
    else
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela Release 元数据结构无效。"));

    int accepted = 0;
    for (const QJsonValue& value : releases) {
        if (!value.isObject())
            continue;
        const QJsonObject release = value.toObject();
        if (release.value(QStringLiteral("draft")).toBool()
            || release.value(QStringLiteral("prerelease")).toBool())
            continue;
        if (accepted >= maxReleases)
            break;
        if (auto error = parseRelease(release, cancelled, assets); !error.ok)
            return error;
        ++accepted;
    }
    return {};
}

TelaError TelaUpdateService::listFallbackReleases(int maxReleases,
    TelaCancelled cancelled, QVector<TelaReleaseAsset>* assets) const
{
    if (!metadataUrlAllowed(options_.latestEndpoint, false)
        || !metadataUrlAllowed(options_.atomEndpoint, false))
        return failure(QStringLiteral("invalid_endpoint"),
            QStringLiteral("Tela 官方 Release 回退地址无效。"));
    TelaHttpRequest latestRequest;
    latestRequest.url = options_.latestEndpoint;
    latestRequest.timeoutMs = 20'000;
    latestRequest.maxResponseBytes = 1024 * 1024;
    latestRequest.headers.insert(QStringLiteral("User-Agent"),
        QStringLiteral("ChuangJie-Launcher-Tela/1.0"));
    const TelaHttpResult latest = http_.request(latestRequest, cancelled);
    if (auto error = ensureHttpSuccess(latest, QStringLiteral("读取 Tela latest Release"))
        ; !error.ok)
        return error;
    const QUrl latestUrl = latest.effectiveUrl.isValid() ? latest.effectiveUrl
                                                         : options_.latestEndpoint;
    if (!localEndpointAllowed(latestUrl)
        && latestUrl.host().compare(QStringLiteral("github.com"), Qt::CaseInsensitive) != 0)
        return failure(QStringLiteral("invalid_redirect"),
            QStringLiteral("Tela latest 地址没有重定向到官方 Release。"));

    QStringList tags;
    const QString latestPath = latestUrl.path(QUrl::FullyEncoded);
    const qsizetype tagMarker = latestPath.lastIndexOf(QStringLiteral("/releases/tag/"),
        -1, Qt::CaseInsensitive);
    if (tagMarker < 0)
        return failure(QStringLiteral("invalid_redirect"),
            QStringLiteral("Tela latest 地址没有重定向到稳定 Release 标签。"));
    const QString latestTag = QUrl::fromPercentEncoding(
        latestPath.mid(tagMarker + 14).toUtf8());
    if (stableTagText(latestTag))
        tags.append(latestTag);
    if (tags.isEmpty())
        return failure(QStringLiteral("invalid_redirect"),
            QStringLiteral("Tela latest 地址没有稳定 Release 标签。"));

    TelaHttpRequest atomRequest;
    atomRequest.url = options_.atomEndpoint;
    atomRequest.timeoutMs = 20'000;
    atomRequest.maxResponseBytes = 4 * 1024 * 1024;
    atomRequest.headers.insert(QStringLiteral("User-Agent"),
        QStringLiteral("ChuangJie-Launcher-Tela/1.0"));
    const TelaHttpResult atom = http_.request(atomRequest, cancelled);
    if (auto error = ensureHttpSuccess(atom, QStringLiteral("读取 Tela Release 历史"))
        ; !error.ok)
        return error;
    QXmlStreamReader xml(atom.body);
    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement() || xml.name() != QStringLiteral("link"))
            continue;
        const QString href = xml.attributes().value(QStringLiteral("href")).toString();
        const QUrl link(href);
        if (!link.isValid()
            || (!localEndpointAllowed(link)
                && link.host().compare(QStringLiteral("github.com"), Qt::CaseInsensitive) != 0))
            continue;
        const QString path = link.path(QUrl::FullyEncoded);
        const qsizetype marker = path.lastIndexOf(QStringLiteral("/releases/tag/"), -1,
            Qt::CaseInsensitive);
        if (marker < 0)
            continue;
        const QString tag = QUrl::fromPercentEncoding(path.mid(marker + 14).toUtf8());
        if (!stableTagText(tag))
            continue;
        if (tags.contains(tag, Qt::CaseInsensitive))
            continue;
        tags.append(tag);
        if (tags.size() >= maxReleases)
            break;
    }
    if (xml.hasError() && !tags.isEmpty())
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela Release 历史 Atom 格式无效。"));

    const QUrl originBase = options_.atomEndpoint;
    for (const QString& tag : tags.mid(0, maxReleases)) {
        if (cancelled && cancelled())
            return failure(QStringLiteral("cancelled"), QStringLiteral("读取 Tela Release 已取消。"));
        auto releaseUrl = [&](const QString& fileName) {
            QUrl url;
            url.setScheme(originBase.scheme());
            url.setHost(originBase.host());
            if (originBase.port() > 0)
                url.setPort(originBase.port());
            url.setPath(QStringLiteral("/sfumato-ai/tela/releases/download/%1/%2")
                            .arg(tag, fileName));
            return url;
        };
        QMap<QString, QString> checksums;
        if (!readChecksums(releaseUrl(QStringLiteral("SHA256SUMS.txt")), cancelled,
                &checksums)
                 .ok)
            continue;
        for (const QString& variant :
            {QStringLiteral("cu128"), QStringLiteral("cu134")}) {
            const QString name = QStringLiteral("tela-windows-x86_64-%1.zip").arg(variant);
            const QString digest = checksums.value(name);
            if (!isHexSha256(digest))
                continue;
            const QUrl download = releaseUrl(name);
            qint64 size = 0;
            if (!readRemoteSize(download, cancelled, &size).ok)
                continue;
            TelaReleaseAsset asset;
            asset.version = tag;
            asset.variant = variant;
            asset.downloadUrl = download;
            asset.sha256 = digest.toLower();
            asset.size = size;
            asset.releasePage = QStringLiteral("https://github.com/%1/releases/tag/%2")
                                    .arg(repository(), tag);
            if (validateReleaseAsset(asset, options_.allowLocalTestEndpoints).ok)
                assets->append(asset);
        }
    }
    return {};
}

TelaError TelaUpdateService::listReleases(const QUrl& apiEndpoint, int maxReleases,
    TelaCancelled cancelled, QVector<TelaReleaseAsset>* assets) const
{
    if (assets == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela Release 输出为空。"));
    assets->clear();
    if (maxReleases < 1 || maxReleases > 3)
        return failure(QStringLiteral("invalid_argument"),
            QStringLiteral("Tela Release 查询数量必须为 1 到 3。"));
    if (!metadataUrlAllowed(apiEndpoint, true))
        return failure(QStringLiteral("invalid_endpoint"),
            QStringLiteral("Release 地址必须是 Tela 官方 GitHub API 地址。"));
    TelaError apiError = listApiReleases(apiEndpoint, maxReleases, cancelled, assets);
    if (apiError.ok && !assets->isEmpty())
        return {};
    if (!apiError.ok && apiError.code != QStringLiteral("rate_limited")
        && apiError.code != QStringLiteral("network_error")
        && apiError.code != QStringLiteral("timeout"))
        return apiError;
    assets->clear();
    return listFallbackReleases(maxReleases, std::move(cancelled), assets);
}

TelaError TelaUpdateService::verifyReceipt(const QString& directory,
    Receipt* receipt) const
{
    if (receipt == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 收据输出为空。"));
    const QString fullDirectory = QDir::cleanPath(QFileInfo(directory).absoluteFilePath());
    if (auto error = TelaPathPolicy::ensureNoReparse(fullDirectory); !error.ok)
        return error;
    const QString path = receiptPath(fullDirectory);
    const QFileInfo info(path);
    if (!info.isFile() || info.size() <= 0 || info.size() > 64 * 1024)
        return failure(QStringLiteral("invalid_receipt"),
            QStringLiteral("Tela 版本收据缺失或无效。"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法读取 Tela 版本收据。"));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return failure(QStringLiteral("invalid_receipt"),
            QStringLiteral("Tela 版本收据格式无效。"));
    const QJsonObject object = document.object();
    TelaManagedVersion version;
    version.version = object.value(QStringLiteral("version")).toString();
    version.variant = object.value(QStringLiteral("variant")).toString();
    version.sha256 = object.value(QStringLiteral("sha256")).toString();
    version.directory = fullDirectory;
    const QString executableRelative = object.value(QStringLiteral("executable")).toString();
    const qint64 archiveSize = static_cast<qint64>(
        object.value(QStringLiteral("archive_size")).toDouble(0));
    const QDateTime installedAt = QDateTime::fromString(
        object.value(QStringLiteral("installed_at")).toString(), Qt::ISODateWithMs);
    if (auto error = validateToken(version.version, QStringLiteral("Tela 收据版本")); !error.ok)
        return error;
    if (version.variant != QStringLiteral("cu128")
        && version.variant != QStringLiteral("cu134"))
        return failure(QStringLiteral("invalid_receipt"),
            QStringLiteral("Tela 收据 CUDA 变体无效。"));
    if (!isHexSha256(version.sha256))
        return failure(QStringLiteral("invalid_receipt"),
            QStringLiteral("Tela 收据 SHA-256 无效。"));
    if (executableRelative.trimmed().isEmpty() || QDir::isAbsolutePath(executableRelative)
        || archiveSize <= 0 || !installedAt.isValid())
        return failure(QStringLiteral("invalid_receipt"),
            QStringLiteral("Tela 收据字段不完整。"));
    const QString fullExecutable = QDir::cleanPath(
        QDir(fullDirectory).filePath(executableRelative));
    if (!TelaPathPolicy::isWithin(fullDirectory, fullExecutable).ok)
        return failure(QStringLiteral("invalid_receipt"),
            QStringLiteral("Tela 收据可执行文件超出安装目录。"));
    if (auto error = TelaPathPolicy::ensureNoReparse(fullExecutable); !error.ok)
        return error;
    if (!QFileInfo(fullExecutable).isFile())
        return failure(QStringLiteral("invalid_receipt"),
            QStringLiteral("Tela 收据可执行文件不存在。"));
    version.executable = fullExecutable;
    version.installedAt = installedAt;
    *receipt = Receipt{version, archiveSize};
    return {};
}

TelaError TelaUpdateService::readCurrent(TelaManagedVersion* version, bool* exists) const
{
    if (version == nullptr || exists == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 当前版本输出为空。"));
    *exists = QFileInfo::exists(currentMetadataPath());
    if (!*exists)
        return {};
    const QFileInfo info(currentMetadataPath());
    if (info.size() <= 0 || info.size() > 64 * 1024)
        return failure(QStringLiteral("invalid_current"),
            QStringLiteral("Tela current.json 无效。"));
    QFile file(currentMetadataPath());
    if (!file.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法读取 Tela current.json。"));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return failure(QStringLiteral("invalid_current"),
            QStringLiteral("Tela current.json 格式无效。"));
    const QJsonObject object = document.object();
    const QString versionText = object.value(QStringLiteral("version")).toString();
    const QString variant = object.value(QStringLiteral("variant")).toString();
    const QString directory = QDir::cleanPath(
        object.value(QStringLiteral("directory")).toString());
    const QString executable = QDir::cleanPath(
        object.value(QStringLiteral("executable")).toString());
    const QString sha = object.value(QStringLiteral("sha256")).toString();
    if (auto error = validateToken(versionText, QStringLiteral("Tela 当前版本")); !error.ok)
        return error;
    if (auto error = validateToken(variant, QStringLiteral("Tela 当前变体")); !error.ok)
        return error;
    const QString expected = QDir::cleanPath(versionDirectory(versionText, variant));
    if (expected.isEmpty() || directory.compare(expected, Qt::CaseInsensitive) != 0
        || !TelaPathPolicy::isWithin(versionsRoot(), directory).ok
        || !TelaPathPolicy::isWithin(directory, executable).ok
        || !QFileInfo(executable).isFile())
        return failure(QStringLiteral("invalid_current"),
            QStringLiteral("Tela current.json 指向的版本无效。"));
    if (auto error = TelaPathPolicy::ensureNoReparse(directory); !error.ok)
        return error;
    if (auto error = TelaPathPolicy::ensureNoReparse(executable); !error.ok)
        return error;
    Receipt receipt;
    if (auto error = verifyReceipt(directory, &receipt); !error.ok)
        return error;
    if (receipt.version.version != versionText || receipt.version.variant != variant
        || receipt.version.sha256.compare(sha, Qt::CaseInsensitive) != 0
        || receipt.version.executable.compare(executable, Qt::CaseInsensitive) != 0)
        return failure(QStringLiteral("invalid_current"),
            QStringLiteral("Tela current.json 与版本收据不一致。"));
    *version = receipt.version;
    return {};
}

TelaError TelaUpdateService::listInstalled(QVector<TelaManagedVersion>* versions) const
{
    if (versions == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 版本输出为空。"));
    versions->clear();
    const QString root = versionsRoot();
    if (!QFileInfo::exists(root))
        return {};
    if (auto error = TelaPathPolicy::ensureNoReparse(root); !error.ok)
        return error;
    if (!QFileInfo(root).isDir())
        return failure(QStringLiteral("invalid_versions"),
            QStringLiteral("Tela 版本目录无效。"));
    const QFileInfoList directories = QDir(root).entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo& directory : directories) {
        if (TelaPathPolicy::ensureNoReparse(directory.absoluteFilePath()).ok == false)
            continue;
        Receipt receipt;
        if (!verifyReceipt(directory.absoluteFilePath(), &receipt).ok)
            continue;
        const QString expected = QDir::cleanPath(versionDirectory(
            receipt.version.version, receipt.version.variant));
        if (expected.compare(QDir::cleanPath(directory.absoluteFilePath()),
                Qt::CaseInsensitive)
            != 0)
            continue;
        versions->append(receipt.version);
    }
    std::sort(versions->begin(), versions->end(), [](const TelaManagedVersion& left,
                                                       const TelaManagedVersion& right) {
        if (left.installedAt != right.installedAt)
            return left.installedAt > right.installedAt;
        return left.version.compare(right.version, Qt::CaseInsensitive) < 0;
    });
    return {};
}

TelaError TelaUpdateService::writeReceipt(const TelaManagedVersion& version,
    qint64 archiveSize, TelaCancelled cancelled) const
{
    if (cancelled && cancelled())
        return failure(QStringLiteral("cancelled"), QStringLiteral("Tela 安装已取消。"));
    if (auto error = TelaPathPolicy::ensureDirectory(version.directory); !error.ok)
        return error;
    QJsonObject object;
    object.insert(QStringLiteral("version"), version.version);
    object.insert(QStringLiteral("variant"), version.variant);
    object.insert(QStringLiteral("sha256"), version.sha256.toLower());
    object.insert(QStringLiteral("archive_size"), archiveSize);
    object.insert(QStringLiteral("executable"),
        nativeRelative(version.directory, version.executable));
    object.insert(QStringLiteral("installed_at"),
        version.installedAt.toUTC().toString(Qt::ISODateWithMs));
    QSaveFile file(receiptPath(version.directory));
    if (!file.open(QIODevice::WriteOnly))
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法写入 Tela 版本收据。"));
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size() || !file.commit())
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法提交 Tela 版本收据。"));
    return {};
}

TelaError TelaUpdateService::writeCurrent(const TelaManagedVersion& version,
    TelaCancelled cancelled) const
{
    if (cancelled && cancelled())
        return failure(QStringLiteral("cancelled"), QStringLiteral("Tela 版本切换已取消。"));
    if (auto error = TelaPathPolicy::ensureDirectory(managedRootPath()); !error.ok)
        return error;
    QJsonObject object;
    object.insert(QStringLiteral("version"), version.version);
    object.insert(QStringLiteral("variant"), version.variant);
    object.insert(QStringLiteral("directory"), QDir::cleanPath(version.directory));
    object.insert(QStringLiteral("executable"), QDir::cleanPath(version.executable));
    object.insert(QStringLiteral("sha256"), version.sha256.toLower());
    object.insert(QStringLiteral("installed_at"),
        version.installedAt.toUTC().toString(Qt::ISODateWithMs));
    QSaveFile file(currentMetadataPath());
    if (!file.open(QIODevice::WriteOnly))
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法写入 Tela current.json。"));
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size() || !file.commit())
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法提交 Tela current.json。"));
    return {};
}

TelaError TelaUpdateService::verifyExecutable(const TelaManagedVersion& version,
    bool runDoctor, const std::function<void(const TelaUpdateProgress&)>& progress,
    TelaCancelled cancelled) const
{
    const QProcessEnvironment environment = managedProcessEnvironment(installationRoot_);
    auto command = [&](const QStringList& arguments, const QString& stage,
                       const QString& message, int timeoutSeconds) -> TelaError {
        if (progress)
            progress(TelaUpdateProgress{stage, message, std::nullopt});
        TelaProcessLaunch launch;
        launch.executable = version.executable;
        launch.workingDirectory = version.directory;
        launch.arguments = arguments;
        launch.environment = environment;
        TelaProcessResult result;
        const TelaError error = process_.run(launch,
            std::chrono::seconds(timeoutSeconds), cancelled, &result);
        if (!error.ok)
            return error;
        if (!result.ok) {
            QString detail = QString::fromUtf8(result.standardError).trimmed();
            if (detail.isEmpty())
                detail = QString::fromUtf8(result.standardOutput).trimmed();
            if (detail.size() > 1000)
                detail = detail.left(1000) + QStringLiteral("…");
            return failure(QStringLiteral("verify_failed"),
                detail.isEmpty() ? QStringLiteral("%1失败。").arg(message)
                                 : QStringLiteral("%1失败：%2").arg(message, detail));
        }
        return {};
    };
    if (auto error = command({QStringLiteral("--help")}, QStringLiteral("verify"),
            QStringLiteral("正在验证 Tela 可执行文件。"), 60);
        !error.ok)
        return error;
    if (runDoctor) {
        if (auto error = command({QStringLiteral("doctor")}, QStringLiteral("doctor"),
                QStringLiteral("正在运行 Tela doctor。"), 300);
            !error.ok)
            return error;
    }
    return {};
}

TelaError TelaUpdateService::extractArchive(const QString& archive, const QString& target,
    TelaCancelled cancelled) const
{
    return detail::extractZipArchive(archive, target, std::move(cancelled));
}

TelaError TelaUpdateService::validateManagedPath(const QString& path) const
{
    if (!TelaPathPolicy::isWithin(managedRootPath(), path).ok)
        return failure(QStringLiteral("invalid_path"),
            QStringLiteral("Tela 管理路径超出启动器工具目录。"));
    return TelaPathPolicy::ensureNoReparse(path);
}

TelaError TelaUpdateService::install(const TelaReleaseAsset& asset, bool runDoctor,
    const std::function<void(const TelaUpdateProgress&)>& progress,
    TelaCancelled cancelled, TelaManagedVersion* installed)
{
    if (installed == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 安装输出为空。"));
    if (auto error = validateReleaseAsset(asset, options_.allowLocalTestEndpoints); !error.ok)
        return error;
    const QString target = versionDirectory(asset.version, asset.variant);
    if (auto error = TelaPathPolicy::ensureDirectory(managedRootPath()); !error.ok)
        return error;
    if (auto error = TelaPathPolicy::ensureDirectory(versionsRoot()); !error.ok)
        return error;
    if (QFileInfo::exists(target)) {
        Receipt receipt;
        if (auto error = verifyReceipt(target, &receipt); !error.ok)
            return failure(QStringLiteral("version_exists"),
                QStringLiteral("Tela 版本目录已存在但收据无法匹配。"));
        if (receipt.version.sha256.compare(asset.sha256, Qt::CaseInsensitive) != 0
            || receipt.archiveSize != asset.size)
            return failure(QStringLiteral("version_exists"),
                QStringLiteral("Tela 版本目录已存在且与 Release 元数据不一致。"));
        if (auto error = verifyExecutable(receipt.version, runDoctor, progress, cancelled);
            !error.ok)
            return error;
        if (progress)
            progress(TelaUpdateProgress{QStringLiteral("ready"),
                QStringLiteral("Tela 组件已准备完成。"), 100.0});
        *installed = receipt.version;
        return {};
    }
    const QString downloads = QDir(managedRootPath()).filePath(QStringLiteral("downloads"));
    if (auto error = TelaPathPolicy::ensureDirectory(downloads); !error.ok)
        return error;
    const QString archive = QDir(downloads).filePath(
        QStringLiteral("%1-%2.zip.part").arg(asset.version, asset.variant));
    const QString staging = target + QStringLiteral(".part");
    if (auto error = validateManagedPath(staging); !error.ok)
        return error;
    if (QFileInfo::exists(staging)) {
        if (auto error = TelaPathPolicy::ensureNoReparse(staging); !error.ok)
            return error;
        if (!QDir(staging).removeRecursively())
            return failure(QStringLiteral("io_error"),
                QStringLiteral("无法清理 Tela 旧安装暂存目录。"));
    }
    const int attempts = std::max(1, attemptsPerSource_);
    struct InstallCleanup {
        QString staging;
        QString archive;
        ~InstallCleanup()
        {
            if (QFileInfo::exists(staging))
                QDir(staging).removeRecursively();
            QFile::remove(archive);
        }
    } cleanup{staging, archive};
    QFile::remove(archive);
        TelaDownloadResult downloaded;
        for (int attempt = 1; attempt <= attempts; ++attempt) {
            if (cancelled && cancelled())
                return failure(QStringLiteral("cancelled"), QStringLiteral("Tela 下载已取消。"));
            if (progress)
                progress(TelaUpdateProgress{QStringLiteral("download"),
                    attempt == 1 ? QStringLiteral("正在下载 Tela 组件。")
                                 : QStringLiteral("正在重试下载 Tela 组件（%1/%2）。")
                                       .arg(attempt)
                                       .arg(attempts),
                    std::nullopt});
            downloaded = downloads_.download(asset.downloadUrl, archive,
                asset.sha256.toLatin1(), asset.size,
                [&](qint64 bytes, std::optional<qint64> total) {
                    if (!progress)
                        return;
                    double percent = 0.0;
                    if (total.has_value() && *total > 0)
                        percent = std::clamp(100.0 * static_cast<double>(bytes)
                                / static_cast<double>(*total),
                            0.0, 100.0);
                    progress(TelaUpdateProgress{QStringLiteral("download"),
                        QStringLiteral("正在下载 Tela 组件。"), percent});
                },
                cancelled);
            if (downloaded.ok)
                break;
            QFile::remove(archive);
            if (cancelled && cancelled())
                return failure(QStringLiteral("cancelled"), QStringLiteral("Tela 下载已取消。"));
            if (attempt < attempts && !sleepInterruptible(retryDelay_, cancelled))
                return failure(QStringLiteral("cancelled"), QStringLiteral("Tela 下载已取消。"));
        }
        if (!downloaded.ok)
            return failure(QStringLiteral("download_failed"),
                QStringLiteral("Tela 组件下载失败：") + downloaded.error);

        QString digest;
        qint64 archiveSize = 0;
        if (auto error = sha256File(archive, cancelled, &digest, &archiveSize); !error.ok)
            return error;
        if (digest.compare(asset.sha256, Qt::CaseInsensitive) != 0)
            return failure(QStringLiteral("integrity_failed"),
                QStringLiteral("Tela 下载包 SHA-256 校验失败。"));
        if (archiveSize != asset.size)
            return failure(QStringLiteral("integrity_failed"),
                QStringLiteral("Tela 下载包大小与 Release 元数据不一致。"));

        if (progress)
            progress(TelaUpdateProgress{QStringLiteral("extract"),
                QStringLiteral("正在安全解压 Tela 组件。"), std::nullopt});
        if (auto error = TelaPathPolicy::ensureDirectory(staging); !error.ok)
            return error;
        if (auto error = extractArchive(archive, staging, cancelled); !error.ok)
            return error;
        QString executable;
        if (auto error = findExecutable(staging, &executable); !error.ok)
            return error;
        TelaManagedVersion version;
        version.version = asset.version;
        version.variant = asset.variant;
        version.directory = QDir::cleanPath(staging);
        version.executable = executable;
        version.sha256 = digest.toLower();
        version.installedAt = QDateTime::currentDateTimeUtc();
        if (auto error = verifyExecutable(version, runDoctor, progress, cancelled); !error.ok)
            return error;
        if (auto error = writeReceipt(version, archiveSize, cancelled); !error.ok)
            return error;
        if (cancelled && cancelled())
            return failure(QStringLiteral("cancelled"), QStringLiteral("Tela 安装已取消。"));
        const QString relative = nativeRelative(version.directory, version.executable);
        if (!QDir().rename(staging, target))
            return failure(QStringLiteral("io_error"),
                QStringLiteral("无法把 Tela 版本移入管理目录。"));
        version.directory = QDir::cleanPath(target);
        version.executable = QDir::cleanPath(QDir(target).filePath(relative));
        if (progress)
            progress(TelaUpdateProgress{QStringLiteral("ready"),
                QStringLiteral("Tela 组件已准备完成。"), 100.0});
        *installed = version;
        return {};
    return {};
}

TelaError TelaUpdateService::activate(const TelaManagedVersion& version,
    TelaCancelled cancelled)
{
    if (auto error = validateToken(version.version, QStringLiteral("Tela 版本")); !error.ok)
        return error;
    if (auto error = validateToken(version.variant, QStringLiteral("Tela 变体")); !error.ok)
        return error;
    const QString expected = QDir::cleanPath(versionDirectory(version.version, version.variant));
    const QString directory = QDir::cleanPath(
        QFileInfo(version.directory).absoluteFilePath());
    const QString executable = QDir::cleanPath(
        QFileInfo(version.executable).absoluteFilePath());
    if ((version.variant != QStringLiteral("cu128")
            && version.variant != QStringLiteral("cu134"))
        || expected.isEmpty() || directory.compare(expected, Qt::CaseInsensitive) != 0
        || !TelaPathPolicy::isWithin(directory, executable).ok
        || !QFileInfo(executable).isFile()
        || !isHexSha256(version.sha256))
        return failure(QStringLiteral("invalid_version"),
            QStringLiteral("Tela 版本必须位于启动器管理目录中且校验信息完整。"));
    if (auto error = TelaPathPolicy::ensureNoReparse(directory); !error.ok)
        return error;
    if (auto error = TelaPathPolicy::ensureNoReparse(executable); !error.ok)
        return error;
    TelaManagedVersion normalized = version;
    normalized.directory = directory;
    normalized.executable = executable;
    normalized.sha256 = version.sha256.toLower();
    if (!normalized.installedAt.isValid())
        normalized.installedAt = QDateTime::currentDateTimeUtc();
    Receipt receipt;
    if (!verifyReceipt(directory, &receipt).ok) {
        if (auto error = verifyExecutable(normalized, false, {}, cancelled); !error.ok)
            return error;
        const qint64 archiveSize = std::max<qint64>(1, QFileInfo(executable).size());
        if (auto error = writeReceipt(normalized, archiveSize, cancelled); !error.ok)
            return error;
    } else {
        normalized = receipt.version;
    }
    return writeCurrent(normalized, std::move(cancelled));
}

void TelaUpdateService::setDownloadPolicy(std::chrono::milliseconds retryDelay,
    int attemptsPerSource)
{
    retryDelay_ = std::max(std::chrono::milliseconds{0}, retryDelay);
    attemptsPerSource_ = std::clamp(attemptsPerSource, 1, 10);
}

} // namespace cj::tela
