#include "LauncherMediaBridge.hpp"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

namespace {

bool hasUnsupportedReparsePoint(const QString& path)
{
    QString candidate = QFileInfo(path).absoluteFilePath();
    while (!candidate.isEmpty()) {
        const QFileInfo info(candidate);
        if (info.exists() || info.isSymLink()) {
            if (info.isSymLink() || info.isJunction()) return true;
        }
        const QString parent = info.absolutePath();
        if (parent == candidate) break;
        candidate = parent;
    }
    return false;
}

QStringList safePathParts(const QString& encodedPath, bool* ok)
{
    *ok = true;
    const QStringList encodedParts = encodedPath.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    QStringList parts;
    parts.reserve(encodedParts.size());
    for (const QString& encoded : encodedParts) {
        if (encoded.isEmpty() || encoded == QStringLiteral(".") || encoded == QStringLiteral("..")
            || encoded.contains(QLatin1Char('\\')) || encoded.contains(QLatin1Char(':'))) {
            *ok = false;
            return {};
        }
        const QString part = QUrl::fromPercentEncoding(encoded.toUtf8());
        if (part.isEmpty() || part == QStringLiteral(".") || part == QStringLiteral("..")
            || part.contains(QLatin1Char('/')) || part.contains(QLatin1Char('\\'))
            || part.contains(QLatin1Char(':')) || part.contains(QChar::Null)) {
            *ok = false;
            return {};
        }
        parts.append(part);
    }
    return parts;
}

bool supportedExtension(const QString& path)
{
    static const QSet<QString> images = {
        QStringLiteral(".png"), QStringLiteral(".jpg"), QStringLiteral(".jpeg"),
        QStringLiteral(".webp"), QStringLiteral(".gif"), QStringLiteral(".bmp"),
        QStringLiteral(".avif"),
    };
    static const QSet<QString> videos = {
        QStringLiteral(".mp4"), QStringLiteral(".webm"), QStringLiteral(".mov"),
        QStringLiteral(".mkv"),
    };
    const QString extension = QFileInfo(path).suffix().prepend(QLatin1Char('.')).toLower();
    return images.contains(extension) || videos.contains(extension);
}

} // namespace

LauncherMediaBridge::LauncherMediaBridge(QString dataRoot, QObject* parent)
    : QObject(parent),
      m_dataRoot(QDir::cleanPath(QFileInfo(std::move(dataRoot)).absoluteFilePath()))
{
}

QString LauncherMediaBridge::installationRoot() const
{
    // Matches LauncherPaths.InstallationRootFromData(dataRoot): the launcher
    // data directory is normally <installation>/data.
    return QFileInfo(m_dataRoot).absolutePath();
}

QString LauncherMediaBridge::resolve(const QString& virtualUrl) const
{
    const QUrl url(virtualUrl, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QStringLiteral("https")
        || !url.userInfo().isEmpty() || !url.fragment().isEmpty()) {
        return {};
    }
    if (url.port() != -1 && url.port() != 443) return {};
    const QString host = url.host().toLower();
    const bool materials = host == QStringLiteral("materials.launcher.local");
    const bool outputs = host == QStringLiteral("outputs.launcher.local");
    if (!materials && !outputs) return {};

    const QString query = url.query(QUrl::FullyEncoded);
    if (!query.isEmpty()) {
        static const QRegularExpression versionQuery(
            QStringLiteral("^v=[A-Za-z0-9._%+~-]{1,128}$"));
        if (!versionQuery.match(query).hasMatch()) return {};
    }

    QString relative = url.path(QUrl::FullyEncoded);
    if (relative.startsWith(QLatin1Char('/'))) relative.remove(0, 1);
    bool safe = false;
    const QStringList parts = safePathParts(relative, &safe);
    if (!safe) return {};
    if (parts.isEmpty()) return {};

    QString root;
    QStringList localParts = parts;
    if (materials) {
        root = QDir(installationRoot()).filePath(QStringLiteral("materials/image_library"));
    } else if (parts.size() > 1 && parts.constFirst().compare(QStringLiteral("output_media"), Qt::CaseInsensitive) == 0) {
        root = QDir(installationRoot()).filePath(QStringLiteral("materials/output_media"));
        localParts.removeFirst();
    } else {
        root = QDir(installationRoot()).filePath(QStringLiteral("materials/output_images"));
    }
    if (localParts.isEmpty()) return {};
    const QString target = QDir(root).filePath(localParts.join(QLatin1Char('/')));
    if (hasUnsupportedReparsePoint(root) || hasUnsupportedReparsePoint(target)) return {};
    const QFileInfo info(target);
    if (!info.exists() || !info.isFile() || !supportedExtension(target))
        return {};
    const QString canonicalRoot = QFileInfo(root).canonicalFilePath();
    const QString canonicalTarget = info.canonicalFilePath();
    if (canonicalRoot.isEmpty() || canonicalTarget.isEmpty()) return {};
    const QString prefix = canonicalRoot.endsWith(QLatin1Char('/')) ? canonicalRoot : canonicalRoot + QLatin1Char('/');
    if (!canonicalTarget.startsWith(prefix, Qt::CaseInsensitive)) return {};
    return canonicalTarget;
}

QUrl LauncherMediaBridge::resolveUrl(const QString& virtualUrl) const
{
    const QString path = resolve(virtualUrl);
    return path.isEmpty() ? QUrl{} : QUrl::fromLocalFile(path);
}

QString LauncherMediaBridge::resolveLocalPath(const QString& virtualUrl) const
{
    return resolve(virtualUrl);
}

bool LauncherMediaBridge::isSupportedUrl(const QString& virtualUrl) const
{
    return !resolve(virtualUrl).isEmpty();
}

QVariantMap LauncherMediaBridge::prepareCover(const QUrl& selectedFile) const
{
    const auto failure = [](const QString& message) {
        return QVariantMap{{QStringLiteral("error"), message}};
    };
    const QString path = QDir::fromNativeSeparators(selectedFile.toLocalFile());
    const QFileInfo info(path);
    if (!selectedFile.isLocalFile() || !selectedFile.host().isEmpty()
        || selectedFile.hasQuery() || selectedFile.hasFragment()
        || !info.isAbsolute() || path.startsWith(QStringLiteral("//"))
        || !info.isFile() || hasUnsupportedReparsePoint(path)) {
        return failure(QStringLiteral("请选择本地图片文件。"));
    }

    constexpr qint64 maxInputBytes = 20 * 1024 * 1024;
    constexpr qsizetype maxPngBytes = 2 * 1024 * 1024;
    constexpr qint64 maxPixels = 64 * 1024 * 1024;
    constexpr int maxEdge = 512;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("无法打开封面图片。"));
    if (file.size() <= 0 || file.size() > maxInputBytes)
        return failure(QStringLiteral("请选择不超过 20 MiB 的非空图片。"));

    const QByteArray source = file.read(maxInputBytes + 1);
    if (source.isEmpty() || source.size() > maxInputBytes || file.error() != QFileDevice::NoError)
        return failure(QStringLiteral("无法读取封面图片。"));

    QBuffer input;
    input.setData(source);
    input.open(QIODevice::ReadOnly);
    QImageReader reader(&input);
    reader.setDecideFormatFromContent(true);
    static const QSet<QByteArray> allowedFormats = {"png", "jpeg", "webp", "gif", "bmp", "avif"};
    const QSize dimensions = reader.size();
    if (!allowedFormats.contains(reader.format()) || dimensions.isEmpty()
        || qint64(dimensions.width()) * dimensions.height() > maxPixels) {
        return failure(QStringLiteral("图片格式或尺寸不受支持，请选择较小的 PNG、JPEG、WebP、GIF、BMP 或 AVIF 图片。"));
    }

    reader.setAutoTransform(true);
    if (dimensions.width() > maxEdge || dimensions.height() > maxEdge)
        reader.setScaledSize(dimensions.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
    QImage image = reader.read();
    if (image.isNull()) return failure(QStringLiteral("图片无法解码，请更换图片。"));
    if (image.width() > maxEdge || image.height() > maxEdge)
        image = image.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    image = image.convertToFormat(QImage::Format_RGBA8888);

    QBuffer png;
    png.open(QIODevice::WriteOnly);
    if (!image.save(&png, "PNG") || png.data().size() > maxPngBytes)
        return failure(QStringLiteral("无法将封面编码为不超过 2 MiB 的 PNG。"));

    return {{QStringLiteral("data"), QString::fromLatin1(png.data().toBase64())},
            {QStringLiteral("name"), info.fileName()}};
}
