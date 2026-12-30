#include "LauncherMediaBridge.hpp"

#include <QBuffer>
#include <QByteArrayView>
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

QString localImagePath(const QUrl& selectedFile)
{
    if (!selectedFile.isValid() || !selectedFile.isLocalFile() || !selectedFile.host().isEmpty()
        || selectedFile.hasQuery() || selectedFile.hasFragment()) {
        return {};
    }
    const QString path = QDir::fromNativeSeparators(selectedFile.toLocalFile());
    const QFileInfo info(path);
    if (!info.isAbsolute() || path.startsWith(QStringLiteral("//"))
        || !info.isFile() || hasUnsupportedReparsePoint(path)) {
        return {};
    }
    return path;
}

QVariantMap imageError(const QString& message)
{
    return {{QStringLiteral("error"), message}};
}

QByteArray materialImageFormat(QByteArrayView bytes)
{
    // Match the image signatures accepted by the original material service.
    if (bytes.startsWith("\x89PNG\r\n\x1a\n")) return "png";
    if (bytes.startsWith("\xff\xd8\xff")) return "jpeg";
    if (bytes.startsWith("RIFF") && bytes.sliced(8, 4) == "WEBP") return "webp";
    if (bytes.startsWith("GIF")) return "gif";
    if (bytes.startsWith("BM")) return "bmp";
    if (bytes.sliced(4, 4) == "ftyp" && (bytes.sliced(8, 4) == "avif" || bytes.sliced(8, 4) == "avis"))
        return "avif";
    return {};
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
    const QString path = localImagePath(selectedFile);
    if (path.isEmpty()) return imageError(QStringLiteral("请选择本地图片文件。"));

    constexpr qint64 maxInputBytes = 20 * 1024 * 1024;
    constexpr qsizetype maxPngBytes = 2 * 1024 * 1024;
    constexpr qint64 maxPixels = 64 * 1024 * 1024;
    constexpr int maxEdge = 512;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return imageError(QStringLiteral("无法打开封面图片。"));
    if (file.size() <= 0 || file.size() > maxInputBytes)
        return imageError(QStringLiteral("请选择不超过 20 MiB 的非空图片。"));

    const QByteArray source = file.read(maxInputBytes + 1);
    if (source.isEmpty() || source.size() > maxInputBytes || file.error() != QFileDevice::NoError)
        return imageError(QStringLiteral("无法读取封面图片。"));

    QBuffer input;
    input.setData(source);
    input.open(QIODevice::ReadOnly);
    QImageReader reader(&input);
    reader.setDecideFormatFromContent(true);
    static const QSet<QByteArray> allowedFormats = {"png", "jpeg", "webp", "gif", "bmp", "avif"};
    const QSize dimensions = reader.size();
    if (!allowedFormats.contains(reader.format()) || dimensions.isEmpty()
        || qint64(dimensions.width()) * dimensions.height() > maxPixels) {
        return imageError(QStringLiteral("图片格式或尺寸不受支持，请选择较小的 PNG、JPEG、WebP、GIF、BMP 或 AVIF 图片。"));
    }

    reader.setAutoTransform(true);
    if (dimensions.width() > maxEdge || dimensions.height() > maxEdge)
        reader.setScaledSize(dimensions.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
    QImage image = reader.read();
    if (image.isNull()) return imageError(QStringLiteral("图片无法解码，请更换图片。"));
    if (image.width() > maxEdge || image.height() > maxEdge)
        image = image.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    image = image.convertToFormat(QImage::Format_RGBA8888);

    QBuffer png;
    png.open(QIODevice::WriteOnly);
    if (!image.save(&png, "PNG") || png.data().size() > maxPngBytes)
        return imageError(QStringLiteral("无法将封面编码为不超过 2 MiB 的 PNG。"));

    return {{QStringLiteral("data"), QString::fromLatin1(png.data().toBase64())},
            {QStringLiteral("name"), QFileInfo(path).fileName()}};
}

QVariantMap LauncherMediaBridge::prepareMaterialImage(const QUrl& selectedFile) const
{
    const QString path = localImagePath(selectedFile);
    if (path.isEmpty()) return imageError(QStringLiteral("请选择本地图片文件。"));

    constexpr qint64 maxImageBytes = 64 * 1024 * 1024;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return imageError(QStringLiteral("无法打开图片。"));
    const qint64 size = file.size();
    if (size > maxImageBytes) return imageError(QStringLiteral("单张图片不能超过 64 MiB。"));
    const QByteArray header = file.peek(12);
    const QByteArray format = header.size() == 12 ? materialImageFormat(header) : QByteArray{};
    if (format.isEmpty()) {
        return imageError(QStringLiteral("图片为空、损坏或格式不支持，请选择 PNG、JPEG、WebP、GIF、BMP 或 AVIF。"));
    }
    const QByteArray bytes = file.read(maxImageBytes + 1);
    if (bytes.size() != size || !bytes.startsWith(header) || file.error() != QFileDevice::NoError)
        return imageError(QStringLiteral("读取图片失败，请重新选择。"));

    QByteArray dataUrl = bytes.toBase64();
    dataUrl.prepend("data:image/" + format + ";base64,");
    return {{QStringLiteral("dataUrl"), QString::fromLatin1(dataUrl)},
            {QStringLiteral("name"), QFileInfo(path).fileName()}};
}
