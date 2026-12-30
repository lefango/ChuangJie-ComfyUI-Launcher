#include "cj/business/media/media_library.hpp"

#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLockFile>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <QUrl>
#include <QUuid>
#include <QCryptographicHash>

#include <algorithm>
#include <cmath>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cj::media {
namespace {

constexpr qint64 MaxNoteLength = 100'000;
constexpr qint64 MaxTotalLocalImportBytes = 2LL * 1024 * 1024 * 1024;
constexpr qint64 MaxLocalFileBytes = 1024LL * 1024 * 1024;
constexpr int MaxCategoryNameLength = 80;
constexpr int MaxMaterialNameLength = 120;

#ifdef Q_OS_WIN
class LibraryLock final {
public:
    explicit LibraryLock(const QString& path) : path_(QDir::toNativeSeparators(path)) {}
    LibraryLock(const LibraryLock&) = delete;
    LibraryLock& operator=(const LibraryLock&) = delete;

    ~LibraryLock()
    {
        if (handle_ != INVALID_HANDLE_VALUE)
            CloseHandle(handle_);
    }

    bool tryLock(int timeout)
    {
        // Match the WPF host's FileStream(OpenOrCreate, ReadWrite, FileShare.None).
        const QDeadlineTimer deadline(timeout);
        do {
            handle_ = CreateFileW(reinterpret_cast<LPCWSTR>(path_.utf16()),
                GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (handle_ != INVALID_HANDLE_VALUE) {
                BY_HANDLE_FILE_INFORMATION info{};
                return GetFileInformationByHandle(handle_, &info)
                    && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
            }
            if (GetLastError() != ERROR_SHARING_VIOLATION)
                return false;
            QThread::msleep(25);
        } while (!deadline.hasExpired());
        return false;
    }

private:
    QString path_;
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};
#else
using LibraryLock = QLockFile;
#endif

QMutex& processMutex()
{
    static QMutex mutex;
    return mutex;
}

QMutex& outputMutex()
{
    static QMutex mutex;
    return mutex;
}

QString normalizedPath(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool pathEquals(const QString& left, const QString& right)
{
    const QString a = normalizedPath(left);
    const QString b = normalizedPath(right);
#ifdef Q_OS_WIN
    return a.compare(b, Qt::CaseInsensitive) == 0;
#else
    return a == b;
#endif
}

bool isWithin(const QString& root, const QString& candidate)
{
    const QString cleanRoot = normalizedPath(root);
    const QString cleanCandidate = normalizedPath(candidate);
    const QString rootPrefix = cleanRoot.endsWith(QLatin1Char('/'))
        ? cleanRoot : cleanRoot + QLatin1Char('/');
    const QString windowsRootPrefix = cleanRoot.endsWith(QLatin1Char('/'))
        ? cleanRoot : cleanRoot + QLatin1Char('\\');
#ifdef Q_OS_WIN
    if (cleanCandidate.compare(cleanRoot, Qt::CaseInsensitive) == 0)
        return true;
    return cleanCandidate.startsWith(rootPrefix, Qt::CaseInsensitive)
        || cleanCandidate.startsWith(windowsRootPrefix, Qt::CaseInsensitive);
#else
    if (cleanCandidate == cleanRoot)
        return true;
    return cleanCandidate.startsWith(rootPrefix);
#endif
}

bool isReparsePoint(const QString& path)
{
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink())
        return false;
    if (info.isSymLink())
        return true;
#ifdef Q_OS_WIN
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return false;
#endif
}

MediaError checkAncestors(const QString& path)
{
    QString current = normalizedPath(path);
    while (!current.isEmpty()) {
        if ((QFileInfo::exists(current) || QFileInfo(current).isSymLink()) && isReparsePoint(current))
            return failure(QStringLiteral("io_error"),
                QStringLiteral("素材路径包含链接或重解析点，请使用普通文件夹。"));
        const QString parent = QFileInfo(current).absolutePath();
        if (parent == current || parent.isEmpty())
            break;
        current = parent;
    }
    return {};
}

MediaError checkTree(const QString& path)
{
    if (auto error = checkAncestors(path); !error.ok)
        return error;
    const QFileInfo info(path);
    if (!info.exists())
        return {};
    if (info.isFile()) {
        if (isReparsePoint(path))
            return failure(QStringLiteral("io_error"), QStringLiteral("素材路径包含链接或重解析点。"));
        return {};
    }
    const QDir directory(path);
    const auto entries = directory.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    for (const QFileInfo& entry : entries) {
        if (auto error = checkTree(entry.absoluteFilePath()); !error.ok)
            return error;
    }
    return {};
}

MediaError copyTree(const QString& source, const QString& destination)
{
    if (auto error = checkAncestors(source); !error.ok)
        return error;
    const QFileInfo sourceInfo(source);
    if (!sourceInfo.exists())
        return failure(QStringLiteral("io_error"), QStringLiteral("素材目录不存在。"));
    if (!QDir().mkpath(destination))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法创建素材临时目录。"));
    const QDir directory(source);
    const auto entries = directory.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    for (const QFileInfo& entry : entries) {
        const QString target = QDir(destination).filePath(entry.fileName());
        if (entry.isDir()) {
            if (auto error = copyTree(entry.absoluteFilePath(), target); !error.ok)
                return error;
        } else {
            if (!QFile::copy(entry.absoluteFilePath(), target))
                return failure(QStringLiteral("io_error"), QStringLiteral("无法复制素材文件。"));
        }
    }
    return {};
}

QString jsonString(const QJsonObject& object, const QString& name, const QString& fallback = {})
{
    if (object.contains(name))
        return object.value(name).isString() ? object.value(name).toString() : fallback;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0)
            return it.value().isString() ? it.value().toString() : fallback;
    }
    return fallback;
}

QJsonValue jsonValue(const QJsonObject& object, const QString& name)
{
    if (object.contains(name))
        return object.value(name);
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0)
            return it.value();
    }
    return {};
}

QStringList jsonStringList(const QJsonObject& object, const QString& name)
{
    const QJsonValue value = jsonValue(object, name);
    QStringList result;
    if (value.isArray()) {
        for (const QJsonValue& item : value.toArray()) {
            if (item.isString())
                result.append(item.toString());
        }
    }
    return result;
}

QByteArray readAll(const QString& path, MediaError* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = failure(QStringLiteral("io_error"), QStringLiteral("无法读取素材文件：%1").arg(path));
        return {};
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        *error = failure(QStringLiteral("io_error"), QStringLiteral("读取素材文件失败：%1").arg(path));
        return {};
    }
    return bytes;
}

bool writeBytes(const QString& path, const QByteArray& bytes, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *error = QStringLiteral("无法写入素材文件：%1").arg(path);
        return false;
    }
    if (file.write(bytes) != bytes.size()) {
        *error = QStringLiteral("写入素材文件不完整：%1").arg(path);
        return false;
    }
    file.close();
    if (file.error() != QFileDevice::NoError) {
        *error = QStringLiteral("关闭素材文件失败：%1").arg(path);
        return false;
    }
    return true;
}

bool writeJsonAtomic(const QString& path, const QJsonObject& object, QString* error)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        *error = QStringLiteral("无法创建索引目录。");
        return false;
    }
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = QStringLiteral("无法创建素材索引临时文件。");
        return false;
    }
    const QByteArray payload = QJsonDocument(object).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        *error = QStringLiteral("写入素材索引失败。");
        return false;
    }
    if (!file.commit()) {
        *error = QStringLiteral("提交素材索引失败。");
        return false;
    }
    return true;
}

QString encodeUrlPath(const QString& relative)
{
    QStringList parts = relative.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (QString& part : parts)
        part = QString::fromUtf8(QUrl::toPercentEncoding(part));
    return parts.join(QLatin1Char('/'));
}

bool isReservedWindowsName(const QString& name)
{
    const QString stem = name.section(QLatin1Char('.'), 0, 0).toUpper();
    if (stem == QStringLiteral("CON") || stem == QStringLiteral("PRN")
        || stem == QStringLiteral("AUX") || stem == QStringLiteral("NUL"))
        return true;
    if (stem.size() == 4 && (stem.startsWith(QStringLiteral("COM")) || stem.startsWith(QStringLiteral("LPT"))))
        return QStringLiteral("123456789").contains(stem.at(3));
    return false;
}

QString extensionForMime(const QString& mime)
{
    const QString lower = mime.toLower();
    if (lower == QStringLiteral("image/png"))
        return QStringLiteral(".png");
    if (lower == QStringLiteral("image/jpeg"))
        return QStringLiteral(".jpg");
    if (lower == QStringLiteral("image/webp"))
        return QStringLiteral(".webp");
    if (lower == QStringLiteral("image/gif"))
        return QStringLiteral(".gif");
    if (lower == QStringLiteral("image/bmp"))
        return QStringLiteral(".bmp");
    if (lower == QStringLiteral("image/avif"))
        return QStringLiteral(".avif");
    return {};
}

QString mimeForExtension(const QString& extension)
{
    const QString lower = extension.toLower();
    if (lower == QStringLiteral(".png"))
        return QStringLiteral("image/png");
    if (lower == QStringLiteral(".jpg") || lower == QStringLiteral(".jpeg"))
        return QStringLiteral("image/jpeg");
    if (lower == QStringLiteral(".webp"))
        return QStringLiteral("image/webp");
    if (lower == QStringLiteral(".gif"))
        return QStringLiteral("image/gif");
    if (lower == QStringLiteral(".bmp"))
        return QStringLiteral("image/bmp");
    if (lower == QStringLiteral(".avif"))
        return QStringLiteral("image/avif");
    if (lower == QStringLiteral(".mp4"))
        return QStringLiteral("video/mp4");
    if (lower == QStringLiteral(".webm"))
        return QStringLiteral("video/webm");
    if (lower == QStringLiteral(".mov"))
        return QStringLiteral("video/quicktime");
    if (lower == QStringLiteral(".mkv"))
        return QStringLiteral("video/x-matroska");
    return QStringLiteral("application/octet-stream");
}

bool isMediaExtension(const QString& extension)
{
    const QString lower = extension.toLower();
    return lower == QStringLiteral(".png") || lower == QStringLiteral(".jpg")
        || lower == QStringLiteral(".jpeg") || lower == QStringLiteral(".webp")
        || lower == QStringLiteral(".gif") || lower == QStringLiteral(".bmp")
        || lower == QStringLiteral(".avif") || lower == QStringLiteral(".mp4")
        || lower == QStringLiteral(".webm") || lower == QStringLiteral(".mov")
        || lower == QStringLiteral(".mkv");
}

QString nowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

} // namespace

MediaError failure(const QString& code, const QString& message)
{
    return MediaError{code, message, false};
}

MediaError MediaLibrary::validateName(const QString& name, int limit)
{
    if (name.trimmed().isEmpty() || name != name.trimmed() || name.endsWith(QLatin1Char('.'))
        || name.size() > limit || name.startsWith(QLatin1Char('.')) || isReservedWindowsName(name)) {
        return failure(QStringLiteral("invalid_content"),
            QStringLiteral("名称不能包含 Windows 非法字符、保留名称、首尾空格或结尾句点，请修改后保存。"));
    }
    static const QString invalid = QStringLiteral("<>:\"/\\|?*");
    for (const QChar character : name) {
        if (character.unicode() < 32 || invalid.contains(character))
            return failure(QStringLiteral("invalid_content"),
                QStringLiteral("名称不能包含 Windows 非法字符、保留名称、首尾空格或结尾句点，请修改后保存。"));
    }
    return {};
}

MediaError MediaLibrary::decodeImage(const QString& dataUrl, QByteArray* bytes, QString* extension)
{
    const int comma = dataUrl.indexOf(QLatin1Char(','));
    if (comma < 0 || !dataUrl.left(comma).endsWith(QStringLiteral(";base64"), Qt::CaseInsensitive))
        return failure(QStringLiteral("invalid_content"), QStringLiteral("图片内容格式无效。"));
    if (static_cast<qint64>(dataUrl.size() - comma - 1) > ((MaxImageBytes + 2) / 3) * 4)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("单张图片不能超过 64 MB。"));
    const QByteArray encoded = dataUrl.mid(comma + 1).toLatin1();
    auto result = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
    if (result.decodingStatus != QByteArray::Base64DecodingStatus::Ok)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("图片内容读取失败，请重新导入。"));
    const QByteArray image = result.decoded;
    if (image.size() < 12 || image.size() > MaxImageBytes)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("图片为空、损坏或超过 64 MB。"));

    const QString mime = dataUrl.left(comma).toLower();
    const bool png = image.startsWith(QByteArray::fromHex("89504E470D0A1A0A"));
    const bool jpeg = static_cast<unsigned char>(image.at(0)) == 0xFF
        && static_cast<unsigned char>(image.at(1)) == 0xD8
        && static_cast<unsigned char>(image.at(2)) == 0xFF;
    const bool webp = image.left(4) == QByteArrayLiteral("RIFF") && image.mid(8, 4) == QByteArrayLiteral("WEBP");
    const bool gif = image.left(3) == QByteArrayLiteral("GIF");
    const bool bmp = static_cast<unsigned char>(image.at(0)) == 0x42
        && static_cast<unsigned char>(image.at(1)) == 0x4D;
    const bool avif = image.mid(4, 4) == QByteArrayLiteral("ftyp")
        && (image.mid(8, 4) == QByteArrayLiteral("avif") || image.mid(8, 4) == QByteArrayLiteral("avis"));

    if (mime == QStringLiteral("data:image/png;base64") && png)
        *extension = QStringLiteral(".png");
    else if (mime == QStringLiteral("data:image/jpeg;base64") && jpeg)
        *extension = QStringLiteral(".jpg");
    else if (mime == QStringLiteral("data:image/webp;base64") && webp)
        *extension = QStringLiteral(".webp");
    else if (mime == QStringLiteral("data:image/gif;base64") && gif)
        *extension = QStringLiteral(".gif");
    else if (mime == QStringLiteral("data:image/bmp;base64") && bmp)
        *extension = QStringLiteral(".bmp");
    else if (mime == QStringLiteral("data:image/avif;base64") && avif)
        *extension = QStringLiteral(".avif");
    else
        return failure(QStringLiteral("invalid_content"),
            QStringLiteral("图片格式不支持或内容损坏，请导入 PNG、JPEG、WebP、GIF、BMP 或 AVIF 图片。"));
    *bytes = image;
    return {};
}

MediaLibrary::MediaLibrary(const QString& installationRoot)
{
    QString root = normalizedPath(installationRoot);
    if (QFileInfo(root).fileName().compare(QStringLiteral("materials"), Qt::CaseInsensitive) == 0
        && QDir(root).exists(QStringLiteral("image_library"))) {
        root = QFileInfo(root).absolutePath();
    }
    installationRoot_ = root;
    rootPath_ = normalizedPath(QDir(root).filePath(QStringLiteral("materials/image_library")));
    QDir().mkpath(rootPath_);
}

QString MediaLibrary::indexFilePath() const
{
    return QDir(rootPath_).filePath(QStringLiteral(".library.json"));
}

QString MediaLibrary::resolveSafe(const QString& relative) const
{
    if (relative.trimmed().isEmpty() || QFileInfo(relative).isAbsolute())
        return {};
    const QStringList parts = relative.split(QRegularExpression(QStringLiteral("[/\\\\]")), Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return {};
    for (const QString& part : parts) {
        if (part == QStringLiteral(".") || part == QStringLiteral("..") || part.isEmpty())
            return {};
    }
    const QString candidate = normalizedPath(QDir(rootPath_).filePath(relative));
    const QString root = normalizedPath(rootPath_);
    if (!isWithin(root, candidate) || pathEquals(root, candidate))
        return {};
    return candidate;
}

QString MediaLibrary::resolveLibraryPath(const QString& relativePath) const
{
    return resolveSafe(relativePath);
}

QStringList MediaLibrary::legacyIds(const MediaLibraryState& state, const QString& key) const
{
    if (key.isEmpty() || state.legacyHandledIds.contains(key))
        return state.legacyHandledIds;
    QStringList result = state.legacyHandledIds;
    result.append(key);
    return result;
}

QString MediaLibrary::categoryPath(const MediaLibraryState& state, const QString& id) const
{
    QStringList parts;
    QString current = id;
    QSet<QString> visited;
    while (!current.isEmpty()) {
        if (visited.contains(current))
            return {};
        visited.insert(current);
        const auto found = std::find_if(state.categories.cbegin(), state.categories.cend(),
            [&](const MediaCategory& item) { return item.id == current; });
        if (found == state.categories.cend())
            return {};
        parts.prepend(found->name);
        current = found->parent;
    }
    return parts.join(QLatin1Char('/'));
}

QString MediaLibrary::materialPath(const MediaLibraryState& state, const MediaItem& item) const
{
    const QString parent = categoryPath(state, item.categoryId);
    return parent.isEmpty() ? item.name : parent + QLatin1Char('/') + item.name;
}

MediaError MediaLibrary::ensureVacant(const QString& target, const QString& original) const
{
    const QString targetFull = resolveSafe(target);
    if (targetFull.isEmpty())
        return failure(QStringLiteral("invalid_path"), QStringLiteral("素材路径无效。"));
    const QFileInfo targetInfo(targetFull);
    if ((targetInfo.exists() || targetInfo.isSymLink()) && (original.isEmpty() || !pathEquals(targetFull, resolveSafe(original))))
        return failure(QStringLiteral("conflict"),
            QStringLiteral("素材库中已存在同名文件或文件夹，原内容已保留，请更换名称。"));
    return {};
}

QJsonObject toJson(const MediaCategory& category, bool publicCoverUrl, const MediaLibrary* library)
{
    QJsonObject result{
        {QStringLiteral("id"), category.id},
        {QStringLiteral("name"), category.name},
        {QStringLiteral("parent"), category.parent},
    };
    if (!category.cover.has_value()) {
        result.insert(QStringLiteral("cover"), QJsonValue::Null);
    } else if (!publicCoverUrl || library == nullptr) {
        result.insert(QStringLiteral("cover"), *category.cover);
    } else {
        const QString full = library->resolveLibraryPath(*category.cover);
        const qint64 version = QFileInfo(full).exists() ? QFileInfo(full).lastModified().toUTC().toMSecsSinceEpoch() : 0;
        result.insert(QStringLiteral("cover"),
            QStringLiteral("https://%1/%2?v=%3").arg(QString::fromLatin1(MediaLibrary::ImageHost),
                encodeUrlPath(*category.cover)).arg(version));
    }
    return result;
}

QJsonObject toJson(const MediaItem& item, bool publicCoverUrl, const MediaLibrary* library)
{
    QJsonObject result{
        {QStringLiteral("id"), item.id},
        {QStringLiteral("name"), item.name},
        {QStringLiteral("categoryId"), item.categoryId},
        {QStringLiteral("note"), item.note},
        {QStringLiteral("updatedAt"), item.updatedAt},
        {QStringLiteral("favorite"), item.favorite},
    };
    QJsonArray tags;
    for (const QString& tag : item.tags)
        tags.append(tag);
    result.insert(QStringLiteral("tags"), tags);
    if (!item.cover.has_value()) {
        result.insert(QStringLiteral("cover"), QJsonValue::Null);
    } else if (!publicCoverUrl || library == nullptr) {
        result.insert(QStringLiteral("cover"), *item.cover);
    } else {
        result.insert(QStringLiteral("cover"),
            QStringLiteral("https://%1/%2?v=%3").arg(QString::fromLatin1(MediaLibrary::ImageHost),
                encodeUrlPath(*item.cover), QString::fromUtf8(QUrl::toPercentEncoding(item.updatedAt))));
    }
    return result;
}

QJsonObject MediaLibrary::stateToJson(const MediaLibraryState& state, bool publicView) const
{
    QJsonObject result{
        {QStringLiteral("version"), state.version},
        {QStringLiteral("revision"), state.revision},
        {QStringLiteral("legacyImported"), state.legacyImported},
        {QStringLiteral("transactionId"), state.transactionId},
    };
    QJsonArray categories;
    for (const MediaCategory& category : state.categories)
        categories.append(toJson(category, publicView, this));
    result.insert(QStringLiteral("categories"), categories);
    QJsonArray materials;
    for (const MediaItem& material : state.materials)
        materials.append(toJson(material, publicView, this));
    result.insert(QStringLiteral("materials"), materials);
    QJsonArray handled;
    for (const QString& id : state.legacyHandledIds)
        handled.append(id);
    result.insert(QStringLiteral("legacyHandledIds"), handled);
    return result;
}

MediaError MediaLibrary::stateFromJson(const QJsonObject& object, MediaLibraryState* state) const
{
    const QJsonValue versionValue = jsonValue(object, QStringLiteral("version"));
    if (!versionValue.isDouble() || versionValue.toInt(-1) != 1)
        return failure(QStringLiteral("invalid_index"), QStringLiteral("素材库索引格式无效。"));
    const QJsonValue categoriesValue = jsonValue(object, QStringLiteral("categories"));
    const QJsonValue materialsValue = jsonValue(object, QStringLiteral("materials"));
    const QJsonValue handledValue = jsonValue(object, QStringLiteral("legacyHandledIds"));
    if (!categoriesValue.isArray() || !materialsValue.isArray() || (!handledValue.isUndefined() && !handledValue.isArray()))
        return failure(QStringLiteral("invalid_index"), QStringLiteral("素材库索引格式无效。"));

    MediaLibraryState parsed;
    parsed.version = 1;
    parsed.revision = static_cast<qint64>(jsonValue(object, QStringLiteral("revision")).toDouble(0));
    parsed.legacyImported = jsonValue(object, QStringLiteral("legacyImported")).toBool(false);
    parsed.transactionId = jsonString(object, QStringLiteral("transactionId"));
    parsed.legacyHandledIds = jsonStringList(object, QStringLiteral("legacyHandledIds"));
    if (parsed.revision < 0)
        return failure(QStringLiteral("invalid_index"), QStringLiteral("素材库索引版本无效。"));

    QSet<QString> identifiers;
    for (const QJsonValue& value : categoriesValue.toArray()) {
        if (!value.isObject())
            return failure(QStringLiteral("invalid_index"), QStringLiteral("素材库索引格式无效。"));
        const QJsonObject item = value.toObject();
        MediaCategory category;
        category.id = jsonString(item, QStringLiteral("id"));
        category.name = jsonString(item, QStringLiteral("name"));
        category.parent = jsonString(item, QStringLiteral("parent"));
        if (category.id.trimmed().isEmpty() || category.id.size() > 160)
            return failure(QStringLiteral("invalid_index"), QStringLiteral("素材分类标识无效。"));
        if (identifiers.contains(category.id))
            return failure(QStringLiteral("invalid_index"), QStringLiteral("素材分类标识无效。"));
        identifiers.insert(category.id);
        if (auto error = validateName(category.name, MaxCategoryNameLength); !error.ok)
            return failure(QStringLiteral("invalid_index"), error.message);
        const QJsonValue cover = jsonValue(item, QStringLiteral("cover"));
        if (!cover.isNull() && !cover.isUndefined()) {
            if (!cover.isString())
                return failure(QStringLiteral("invalid_index"), QStringLiteral("分类封面路径无效。"));
            category.cover = cover.toString();
        }
        parsed.categories.append(category);
    }

    QSet<QString> directories;
    for (MediaCategory& category : parsed.categories) {
        const QString directory = categoryPath(parsed, category.id);
        if (directory.isEmpty() || directories.contains(directory.toCaseFolded()))
            return failure(QStringLiteral("invalid_index"), QStringLiteral("素材分类目录重复或层级无效。"));
        directories.insert(directory.toCaseFolded());
        if (category.cover.has_value()) {
            const QString cover = *category.cover;
            const QString coverDir = QFileInfo(cover).path();
            const QString coverName = QFileInfo(cover).fileName();
            if (!pathEquals(coverDir, directory) || !coverName.startsWith(QStringLiteral(".category-cover."), Qt::CaseInsensitive))
                return failure(QStringLiteral("invalid_index"), QStringLiteral("分类封面路径与分类目录不一致。"));
            if (resolveSafe(cover).isEmpty())
                return failure(QStringLiteral("invalid_index"), QStringLiteral("分类封面路径无效。"));
        }
    }

    identifiers.clear();
    for (const QJsonValue& value : materialsValue.toArray()) {
        if (!value.isObject())
            return failure(QStringLiteral("invalid_index"), QStringLiteral("素材库索引格式无效。"));
        const QJsonObject item = value.toObject();
        MediaItem material;
        material.id = jsonString(item, QStringLiteral("id"));
        material.name = jsonString(item, QStringLiteral("name"));
        material.categoryId = jsonString(item, QStringLiteral("categoryId"));
        material.note = jsonString(item, QStringLiteral("note"));
        material.updatedAt = jsonString(item, QStringLiteral("updatedAt"));
        material.favorite = jsonValue(item, QStringLiteral("favorite")).toBool(false);
        material.tags = jsonStringList(item, QStringLiteral("tags"));
        if (material.id.trimmed().isEmpty() || material.id.size() > 160)
            return failure(QStringLiteral("invalid_index"), QStringLiteral("素材标识无效。"));
        if (identifiers.contains(material.id))
            return failure(QStringLiteral("invalid_index"), QStringLiteral("素材标识无效。"));
        identifiers.insert(material.id);
        if (auto error = validateName(material.name, MaxMaterialNameLength); !error.ok)
            return failure(QStringLiteral("invalid_index"), error.message);
        if (!material.categoryId.isEmpty() && categoryPath(parsed, material.categoryId).isEmpty())
            return failure(QStringLiteral("invalid_index"), QStringLiteral("素材所属分类不存在。"));
        const QString directory = materialPath(parsed, material);
        if (directory.isEmpty() || directories.contains(directory.toCaseFolded()))
            return failure(QStringLiteral("invalid_index"), QStringLiteral("素材目录重复或层级无效。"));
        directories.insert(directory.toCaseFolded());
        const QJsonValue cover = jsonValue(item, QStringLiteral("cover"));
        if (!cover.isNull() && !cover.isUndefined()) {
            if (!cover.isString())
                return failure(QStringLiteral("invalid_index"), QStringLiteral("素材图片路径无效。"));
            material.cover = cover.toString();
            const QString coverDir = QFileInfo(*material.cover).path();
            const QString coverStem = QFileInfo(*material.cover).completeBaseName();
            if (!pathEquals(coverDir, directory) || coverStem != material.name)
                return failure(QStringLiteral("invalid_index"), QStringLiteral("素材图片路径与名称不一致。"));
            if (resolveSafe(*material.cover).isEmpty())
                return failure(QStringLiteral("invalid_index"), QStringLiteral("素材图片路径无效。"));
        }
        parsed.materials.append(material);
    }
    *state = std::move(parsed);
    return {};
}

MediaError MediaLibrary::readState(MediaLibraryState* state)
{
    *state = {};
    if (auto error = checkAncestors(rootPath_); !error.ok)
        return error;
    const QFileInfo index(indexFilePath());
    if (!index.exists()) {
        if (index.isSymLink())
            return failure(QStringLiteral("io_error"), QStringLiteral("素材索引不能是链接。"));
        return {};
    }
    MediaError readError;
    const QByteArray bytes = readAll(indexFilePath(), &readError);
    if (!readError.ok)
        return readError;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return failure(QStringLiteral("invalid_index"),
            QStringLiteral("素材库索引读取失败，原文件已保留，请恢复索引后重试。"));
    return stateFromJson(document.object(), state);
}

MediaError MediaLibrary::load(MediaLibraryState* state)
{
    QMutexLocker locker(&processMutex());
    if (auto error = checkAncestors(rootPath_); !error.ok)
        return error;
    LibraryLock lock(QDir(rootPath_).filePath(QStringLiteral(".library.lock")));
    if (!lock.tryLock(10000))
        return failure(QStringLiteral("busy"), QStringLiteral("素材库正在被另一项操作占用，请稍后重试。"));
    if (auto error = recover(); !error.ok)
        return error;
    return readState(state);
}

MediaError MediaLibrary::readRaw(MediaLibraryState* state)
{
    return load(state);
}

MediaError MediaLibrary::request(const QString& operation, const QJsonObject& body,
    std::optional<qint64> expectedRevision, QJsonObject* result)
{
    QMutexLocker locker(&processMutex());
    if (auto error = checkAncestors(rootPath_); !error.ok)
        return error;
    LibraryLock lock(QDir(rootPath_).filePath(QStringLiteral(".library.lock")));
    if (!lock.tryLock(10000))
        return failure(QStringLiteral("busy"), QStringLiteral("素材库正在被另一项操作占用，请稍后重试。"));
    if (auto error = recover(); !error.ok)
        return error;

    MediaLibraryState state;
    if (auto error = readState(&state); !error.ok)
        return error;
    const bool checkRevision = operation != QStringLiteral("library") && operation != QStringLiteral("search")
        && operation != QStringLiteral("import");
    if (checkRevision && expectedRevision.has_value() && state.revision != *expectedRevision)
        return failure(QStringLiteral("conflict"),
            QStringLiteral("素材库已更新，请刷新后重试；本次草稿已保留。"));

    if (operation == QStringLiteral("library")) {
        *result = stateToJson(state, true);
        return {};
    }
    if (operation == QStringLiteral("search")) {
        const QString needle = jsonString(body, QStringLiteral("q"), jsonString(body, QStringLiteral("text"))).trimmed();
        const QString categoryId = jsonString(body, QStringLiteral("categoryId"));
        const bool favoritesOnly = jsonValue(body, QStringLiteral("favoritesOnly")).toBool(false);
        const int offset = std::max(0, jsonValue(body, QStringLiteral("offset")).toInt(0));
        const int limit = std::clamp(jsonValue(body, QStringLiteral("limit")).toInt(200), 1, 500);
        QVector<MediaItem> filtered;
        for (MediaItem item : state.materials) {
            if (!categoryId.isEmpty() && item.categoryId != categoryId)
                continue;
            if (favoritesOnly && !item.favorite)
                continue;
            if (!needle.isEmpty()) {
                bool matches = item.name.contains(needle, Qt::CaseInsensitive)
                    || item.note.contains(needle, Qt::CaseInsensitive)
                    || item.id.contains(needle, Qt::CaseInsensitive);
                for (const QString& tag : item.tags)
                    matches = matches || tag.contains(needle, Qt::CaseInsensitive);
                if (!matches)
                    continue;
            }
            filtered.append(std::move(item));
        }
        std::sort(filtered.begin(), filtered.end(), [](const MediaItem& left, const MediaItem& right) {
            if (left.updatedAt != right.updatedAt)
                return left.updatedAt > right.updatedAt;
            return left.name.compare(right.name, Qt::CaseInsensitive) < 0;
        });
        const int total = filtered.size();
        const int start = std::clamp(offset, 0, total);
        const int end = std::min(total, start + limit);
        QJsonArray materials;
        for (int index = start; index < end; ++index)
            materials.append(toJson(filtered.at(index), true, this));
        *result = QJsonObject{
            {QStringLiteral("materials"), materials},
            {QStringLiteral("total"), total},
            {QStringLiteral("offset"), start},
            {QStringLiteral("limit"), limit},
            {QStringLiteral("revision"), state.revision},
        };
        return {};
    }
    if (operation == QStringLiteral("favorite")) {
        const QString id = jsonString(body, QStringLiteral("id"));
        const bool favorite = jsonValue(body, QStringLiteral("favorite")).toBool(true);
        const auto found = std::find_if(state.materials.begin(), state.materials.end(),
            [&](const MediaItem& item) { return item.id == id; });
        if (found == state.materials.end())
            return failure(QStringLiteral("not_found"), QStringLiteral("素材不存在，请刷新后重试。"));
        if (found->favorite != favorite) {
            MediaLibraryState next = state;
            auto mutableFound = std::find_if(next.materials.begin(), next.materials.end(),
                [&](const MediaItem& item) { return item.id == id; });
            mutableFound->favorite = favorite;
            MediaLibraryState committed;
            if (auto error = transact(state, next, {}, &committed); !error.ok)
                return error;
            state = std::move(committed);
        }
        *result = stateToJson(state, true);
        return {};
    }
    if (operation == QStringLiteral("category.save")) {
        if (auto error = saveCategory(body, &state); !error.ok)
            return error;
    } else if (operation == QStringLiteral("category.delete")) {
        if (auto error = deleteCategory(jsonString(body, QStringLiteral("id")), &state); !error.ok)
            return error;
    } else if (operation == QStringLiteral("material.save")) {
        if (auto error = saveMaterial(body, &state); !error.ok)
            return error;
    } else if (operation == QStringLiteral("material.delete")) {
        if (auto error = deleteMaterial(jsonString(body, QStringLiteral("id")), &state); !error.ok)
            return error;
    } else if (operation == QStringLiteral("import")) {
        if (auto error = importLegacy(body, &state); !error.ok)
            return error;
    } else {
        return failure(QStringLiteral("invalid_operation"), QStringLiteral("未知的素材库操作。"));
    }
    *result = stateToJson(state, true);
    return {};
}

MediaError MediaLibrary::search(const MediaSearchQuery& query, QJsonObject* result)
{
    QJsonObject body{
        {QStringLiteral("q"), query.text},
        {QStringLiteral("categoryId"), query.categoryId},
        {QStringLiteral("favoritesOnly"), query.favoritesOnly},
        {QStringLiteral("offset"), query.offset},
        {QStringLiteral("limit"), query.limit},
    };
    return request(QStringLiteral("search"), body, std::nullopt, result);
}

MediaError MediaLibrary::setFavorite(const QString& materialId, bool favorite, QJsonObject* result)
{
    return request(QStringLiteral("favorite"),
        QJsonObject{{QStringLiteral("id"), materialId}, {QStringLiteral("favorite"), favorite}},
        std::nullopt, result);
}

MediaError MediaLibrary::preview(const QString& materialId, QByteArray* bytes, QString* mimeType)
{
    MediaLibraryState state;
    if (auto error = load(&state); !error.ok)
        return error;
    const auto found = std::find_if(state.materials.cbegin(), state.materials.cend(),
        [&](const MediaItem& item) { return item.id == materialId; });
    if (found == state.materials.cend())
        return failure(QStringLiteral("not_found"), QStringLiteral("素材不存在。"));
    if (!found->cover.has_value())
        return failure(QStringLiteral("not_found"), QStringLiteral("素材缺少预览图片。"));
    const QString full = resolveSafe(*found->cover);
    if (full.isEmpty() || !QFileInfo::exists(full))
        return failure(QStringLiteral("not_found"), QStringLiteral("素材图片不存在。"));
    if (auto error = checkAncestors(full); !error.ok)
        return error;
    MediaError readError;
    *bytes = readAll(full, &readError);
    if (!readError.ok)
        return readError;
    *mimeType = mimeForExtension(QFileInfo(full).suffix().prepend(QLatin1Char('.')));
    return {};
}

MediaError MediaLibrary::exportLocal(const QString& materialId, const QString& destinationDirectory,
    QString* exportedPath)
{
    MediaLibraryState state;
    if (auto error = load(&state); !error.ok)
        return error;
    const auto found = std::find_if(state.materials.cbegin(), state.materials.cend(),
        [&](const MediaItem& item) { return item.id == materialId; });
    if (found == state.materials.cend() || !found->cover.has_value())
        return failure(QStringLiteral("not_found"), QStringLiteral("素材不存在或缺少图片。"));
    const QString destinationRoot = normalizedPath(destinationDirectory);
    if (destinationDirectory.trimmed().isEmpty() || !QFileInfo(destinationDirectory).isAbsolute())
        return failure(QStringLiteral("invalid_path"), QStringLiteral("导出目录必须是绝对路径。"));
    if (auto error = checkAncestors(destinationRoot); !error.ok)
        return error;
    if (!QDir().mkpath(destinationRoot))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法创建导出目录。"));
    const QString source = resolveSafe(*found->cover);
    if (source.isEmpty() || !QFileInfo::exists(source))
        return failure(QStringLiteral("not_found"), QStringLiteral("素材图片不存在。"));
    const QString destination = normalizedPath(QDir(destinationRoot).filePath(
        found->name + QFileInfo(source).suffix().prepend(QLatin1Char('.'))));
    if (!isWithin(destinationRoot, destination))
        return failure(QStringLiteral("invalid_path"), QStringLiteral("导出路径超出目标目录。"));
    if (QFileInfo::exists(destination))
        return failure(QStringLiteral("conflict"), QStringLiteral("导出目录已存在同名文件，原文件已保留。"));
    if (!QFile::copy(source, destination))
        return failure(QStringLiteral("io_error"), QStringLiteral("导出素材图片失败。"));
    *exportedPath = destination;
    return {};
}

MediaError MediaLibrary::importFromLocalFiles(const QStringList& sourcePaths, const QString& categoryId,
    QJsonObject* result)
{
    if (sourcePaths.isEmpty() || sourcePaths.size() > 64)
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("每次可导入 1 到 64 张图片。"));
    QVector<QPair<QFileInfo, QByteArray>> pending;
    qint64 total = 0;
    QSet<QString> seen;
    for (const QString& sourcePath : sourcePaths) {
        if (sourcePath.trimmed().isEmpty() || !QFileInfo(sourcePath).isAbsolute())
            return failure(QStringLiteral("invalid_path"), QStringLiteral("本地素材路径必须是绝对路径。"));
        const QString full = normalizedPath(sourcePath);
        if (seen.contains(full.toCaseFolded()))
            return failure(QStringLiteral("invalid_arguments"), QStringLiteral("本地素材列表包含重复文件。"));
        seen.insert(full.toCaseFolded());
        if (auto error = checkAncestors(full); !error.ok)
            return error;
        const QFileInfo info(full);
        if (!info.exists() || !info.isFile())
            return failure(QStringLiteral("not_found"), QStringLiteral("本地素材文件不存在：%1").arg(sourcePath));
        if (info.size() <= 0 || info.size() > MaxImageBytes)
            return failure(QStringLiteral("invalid_content"), QStringLiteral("单张图片必须非空且不超过 64 MB。"));
        total += info.size();
        if (total > MaxTotalLocalImportBytes)
            return failure(QStringLiteral("invalid_content"), QStringLiteral("一次导入的图片总大小过大。"));
        MediaError readError;
        const QByteArray bytes = readAll(full, &readError);
        if (!readError.ok)
            return readError;
        pending.append({info, bytes});
    }

    MediaLibraryState state;
    if (auto error = load(&state); !error.ok)
        return error;
    if (!categoryId.isEmpty() && categoryPath(state, categoryId).isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("所属分类不存在。"));

    QJsonArray imported;
    for (const auto& [info, bytes] : pending) {
        const QByteArray prefix = bytes.startsWith(QByteArray::fromHex("89504E470D0A1A0A"))
            ? QByteArrayLiteral("data:image/png;base64,")
            : (static_cast<unsigned char>(bytes.at(0)) == 0xFF && static_cast<unsigned char>(bytes.at(1)) == 0xD8
                    ? QByteArrayLiteral("data:image/jpeg;base64,")
                    : QByteArrayLiteral(""));
        if (prefix.isEmpty())
            return failure(QStringLiteral("invalid_content"),
                QStringLiteral("本地素材格式不受支持，请导入 PNG 或 JPEG 图片。"));
        QJsonObject body{
            {QStringLiteral("id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {QStringLiteral("name"), info.completeBaseName()},
            {QStringLiteral("categoryId"), categoryId},
            {QStringLiteral("note"), QString()},
            {QStringLiteral("cover"), QString::fromLatin1(prefix + bytes.toBase64())},
        };
        if (auto error = saveMaterial(body, &state); !error.ok)
            return error;
        const MediaItem& saved = state.materials.constLast();
        imported.append(toJson(saved, true, this));
    }
    *result = QJsonObject{
        {QStringLiteral("imported"), imported},
        {QStringLiteral("library"), stateToJson(state, true)},
    };
    return {};
}

MediaError MediaLibrary::transact(const MediaLibraryState& current, MediaLibraryState next,
    const std::function<MediaError(const QString&, const QString&, const QString&,
        const std::function<MediaError(const QString&, const QString&)>&)>& apply,
    MediaLibraryState* committed)
{
    const QString identifier = QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-'));
    const QString directory = resolveSafe(QStringLiteral(".transactions/") + identifier);
    if (directory.isEmpty())
        return failure(QStringLiteral("io_error"), QStringLiteral("无法创建素材事务目录。"));
    if (!QDir().mkpath(directory))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法创建素材事务目录。"));
    const QString journalPath = QDir(directory).filePath(QStringLiteral("journal.json"));
    const QString stage = QDir(directory).filePath(QStringLiteral("stage"));
    const QString original = QDir(directory).filePath(QStringLiteral("original"));

    next.revision = current.revision + 1;
    next.transactionId = identifier;
    QJsonArray moves;
    QString phase = QStringLiteral("applying");
    auto writeJournal = [&]() -> MediaError {
        QJsonArray serialized;
        for (const QJsonValue& value : moves) {
            const QJsonObject move = value.toObject();
            serialized.append(QJsonObject{
                {QStringLiteral("source"), move.value(QStringLiteral("source"))},
                {QStringLiteral("destination"), move.value(QStringLiteral("destination"))},
                {QStringLiteral("undone"), move.value(QStringLiteral("undone")).toBool(false)},
            });
        }
        QJsonObject journal{
            {QStringLiteral("revision"), next.revision},
            {QStringLiteral("phase"), phase},
            {QStringLiteral("moves"), serialized},
        };
        QString error;
        if (!writeJsonAtomic(journalPath, journal, &error))
            return failure(QStringLiteral("io_error"), error);
        return {};
    };
    auto relativeToRoot = [&](const QString& path) {
        return QDir(rootPath_).relativeFilePath(path).replace(QLatin1Char('\\'), QLatin1Char('/'));
    };
    auto moveDirectory = [&](const QString& source, const QString& destination) -> MediaError {
        QJsonObject move{
            {QStringLiteral("source"), relativeToRoot(source)},
            {QStringLiteral("destination"), relativeToRoot(destination)},
            {QStringLiteral("undone"), false},
        };
        moves.append(move);
        if (auto error = writeJournal(); !error.ok)
            return error;
        if (!QDir().rename(source, destination)) {
            moves.removeLast();
            writeJournal();
            return failure(QStringLiteral("io_error"), QStringLiteral("素材目录移动失败，原内容已保留。"));
        }
        return {};
    };
    auto rollback = [&]() -> MediaError {
        phase = QStringLiteral("rollingBack");
        if (auto error = writeJournal(); !error.ok)
            return error;
        for (int index = moves.size() - 1; index >= 0; --index) {
            QJsonObject move = moves.at(index).toObject();
            if (move.value(QStringLiteral("undone")).toBool(false))
                continue;
            const QString source = resolveSafe(move.value(QStringLiteral("source")).toString());
            const QString destination = resolveSafe(move.value(QStringLiteral("destination")).toString());
            if (source.isEmpty() || destination.isEmpty())
                return failure(QStringLiteral("recovery_required"),
                    QStringLiteral("素材库恢复记录包含无效路径，恢复副本已保留。"));
            const bool sourceExists = QFileInfo::exists(source);
            const bool destinationExists = QFileInfo::exists(destination);
            if (sourceExists && destinationExists)
                return failure(QStringLiteral("conflict"),
                    QStringLiteral("素材库恢复遇到同名目录冲突，原资料及恢复副本均已保留：%1").arg(directory));
            if (!sourceExists && !destinationExists)
                return failure(QStringLiteral("recovery_required"),
                    QStringLiteral("素材库恢复所需目录缺失，恢复记录已保留：%1").arg(directory));
            if (!sourceExists && !QDir().rename(destination, source))
                return failure(QStringLiteral("io_error"),
                    QStringLiteral("素材库恢复移动失败，恢复记录已保留：%1").arg(directory));
            move.insert(QStringLiteral("undone"), true);
            moves[index] = move;
            if (auto error = writeJournal(); !error.ok)
                return error;
        }
        phase = QStringLiteral("rolledBack");
        if (auto error = writeJournal(); !error.ok)
            return error;
        QDir(directory).removeRecursively();
        return {};
    };

    if (auto error = writeJournal(); !error.ok) {
        QDir(directory).removeRecursively();
        return error;
    }

    if (apply) {
        if (auto error = apply(directory, stage, original, moveDirectory); !error.ok) {
            auto rolledBack = rollback();
            return rolledBack.ok ? error : rolledBack;
        }
    }

    QString writeError;
    if (!writeJsonAtomic(indexFilePath(), stateToJson(next, false), &writeError)) {
        auto rolledBack = rollback();
        if (!rolledBack.ok)
            return rolledBack;
        return failure(QStringLiteral("io_error"), writeError);
    }
    QDir(directory).removeRecursively();
    *committed = std::move(next);
    return {};
}

MediaError MediaLibrary::recover()
{
    const QString transactions = resolveSafe(QStringLiteral(".transactions"));
    if (transactions.isEmpty() || !QDir(transactions).exists())
        return {};
    if (auto error = checkAncestors(transactions); !error.ok)
        return error;
    MediaLibraryState committed;
    if (auto error = readState(&committed); !error.ok)
        return error;

    const QFileInfoList entries = QDir(transactions).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const QFileInfo& entry : entries) {
        if (isReparsePoint(entry.absoluteFilePath()))
            return failure(QStringLiteral("recovery_required"), QStringLiteral("素材恢复目录包含重解析点，原资料已保留。"));
        const QString journalPath = QDir(entry.absoluteFilePath()).filePath(QStringLiteral("journal.json"));
        if (!QFileInfo::exists(journalPath))
            continue;
        MediaError readError;
        const QByteArray bytes = readAll(journalPath, &readError);
        if (!readError.ok)
            return failure(QStringLiteral("recovery_required"), readError.message);
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject())
            return failure(QStringLiteral("recovery_required"),
                QStringLiteral("素材同步恢复记录损坏，原文件已保留。"));
        const QJsonObject journal = document.object();
        const qint64 revision = static_cast<qint64>(jsonValue(journal, QStringLiteral("revision")).toDouble(-1));
        const QString phase = jsonString(journal, QStringLiteral("phase"), QStringLiteral("applying"));
        const QJsonValue movesValue = jsonValue(journal, QStringLiteral("moves"));
        if (revision < 0 || !movesValue.isArray())
            return failure(QStringLiteral("recovery_required"),
                QStringLiteral("素材同步恢复记录损坏，原文件已保留。"));

        if (phase == QStringLiteral("rolledBack")) {
            QDir(entry.absoluteFilePath()).removeRecursively();
            continue;
        }
        if (revision <= committed.revision) {
            QDir(entry.absoluteFilePath()).removeRecursively();
            continue;
        }

        QJsonArray moves = movesValue.toArray();
        const bool resume = phase == QStringLiteral("rollingBack");
        if (!resume) {
            QJsonObject updated = journal;
            updated.insert(QStringLiteral("phase"), QStringLiteral("rollingBack"));
            QString writeError;
            if (!writeJsonAtomic(journalPath, updated, &writeError))
                return failure(QStringLiteral("recovery_required"), writeError);
        }
        for (int index = moves.size() - 1; index >= 0; --index) {
            QJsonObject move = moves.at(index).toObject();
            if (move.value(QStringLiteral("undone")).toBool(false))
                continue;
            const QString source = resolveSafe(jsonString(move, QStringLiteral("source")));
            const QString destination = resolveSafe(jsonString(move, QStringLiteral("destination")));
            if (source.isEmpty() || destination.isEmpty())
                return failure(QStringLiteral("recovery_required"), QStringLiteral("素材同步恢复记录损坏，原文件已保留。"));
            const bool sourceExists = QFileInfo::exists(source);
            const bool destinationExists = QFileInfo::exists(destination);
            if (sourceExists && destinationExists)
                return failure(QStringLiteral("conflict"),
                    QStringLiteral("素材库恢复遇到同名目录冲突，原资料及恢复副本均已保留：%1").arg(entry.absoluteFilePath()));
            if (!sourceExists && !destinationExists)
                return failure(QStringLiteral("recovery_required"),
                    QStringLiteral("素材库恢复所需目录缺失，恢复记录已保留：%1").arg(entry.absoluteFilePath()));
            if (!sourceExists && !QDir().rename(destination, source))
                return failure(QStringLiteral("io_error"),
                    QStringLiteral("素材库恢复移动失败，恢复记录已保留：%1").arg(entry.absoluteFilePath()));
            move.insert(QStringLiteral("undone"), true);
            moves[index] = move;
            QJsonObject updated = journal;
            updated.insert(QStringLiteral("moves"), moves);
            QString writeError;
            if (!writeJsonAtomic(journalPath, updated, &writeError))
                return failure(QStringLiteral("recovery_required"), writeError);
        }
        QDir(entry.absoluteFilePath()).removeRecursively();
    }
    return {};
}

MediaError MediaLibrary::saveCategory(const QJsonObject& body, MediaLibraryState* state)
{
    return saveCategoryImpl(body, {}, state);
}

MediaError MediaLibrary::saveCategoryImpl(const QJsonObject& body, const QString& legacyKey, MediaLibraryState* state)
{
    const QString identifier = jsonString(body, QStringLiteral("id"));
    if (identifier.trimmed().isEmpty() || identifier.size() > 160)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("素材分类标识无效。"));
    QString name = jsonString(body, QStringLiteral("name"));
    if (auto error = validateName(name, MaxCategoryNameLength); !error.ok)
        return error;

    const auto previous = std::find_if(state->categories.cbegin(), state->categories.cend(),
        [&](const MediaCategory& item) { return item.id == identifier; });
    const bool exists = previous != state->categories.cend();
    const QString parent = exists ? previous->parent : jsonString(body, QStringLiteral("parent"));
    if (!parent.isEmpty() && categoryPath(*state, parent).isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("所属分类不存在。"));
    for (const MediaCategory& category : state->categories) {
        if (category.id != identifier && category.parent == parent
            && category.name.compare(name, Qt::CaseInsensitive) == 0)
            return failure(QStringLiteral("invalid_content"), QStringLiteral("当前目录已存在同名分类。"));
    }

    const QJsonValue coverValue = jsonValue(body, QStringLiteral("cover"));
    const QString cover = coverValue.isString() ? coverValue.toString() : QString();
    QByteArray imageBytes;
    QString extension;
    const bool hasCoverField = !coverValue.isUndefined();
    const bool removeCover = hasCoverField && cover.isEmpty() && exists && previous->cover.has_value();
    if (cover.startsWith(QStringLiteral("data:"), Qt::CaseInsensitive)) {
        if (auto error = decodeImage(cover, &imageBytes, &extension); !error.ok)
            return error;
    } else if (!cover.isEmpty() && exists && previous->cover.has_value()) {
        extension = QFileInfo(*previous->cover).suffix().prepend(QLatin1Char('.'));
        const QString previousFull = resolveSafe(*previous->cover);
        if (previousFull.isEmpty() || !QFileInfo::exists(previousFull))
            return failure(QStringLiteral("io_error"), QStringLiteral("分类封面已缺失，请重新选择图片后保存。"));
    } else if (!cover.isEmpty() && !cover.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
        return failure(QStringLiteral("invalid_content"), QStringLiteral("分类封面内容格式无效。"));
    }

    MediaLibraryState next = *state;
    const QString targetBefore = categoryPath(next, identifier);
    const QString original = exists ? targetBefore : QString();
    MediaCategory updated{identifier, name, parent, exists ? previous->cover : std::nullopt};
    auto categoryIt = std::find_if(next.categories.begin(), next.categories.end(),
        [&](const MediaCategory& item) { return item.id == identifier; });
    if (categoryIt == next.categories.end())
        next.categories.append(updated);
    else
        *categoryIt = updated;
    next.legacyHandledIds = legacyIds(*state, legacyKey);

    const QString target = categoryPath(next, identifier);
    if (target.isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("分类层级存在循环。"));
    if (!pathEquals(original, target)) {
        for (MediaCategory& category : next.categories) {
            if (category.cover.has_value())
                category.cover = categoryPath(next, category.id) + QLatin1Char('/') + QFileInfo(*category.cover).fileName();
        }
        for (MediaItem& material : next.materials) {
            if (material.cover.has_value())
                material.cover = materialPath(next, material) + QLatin1Char('/') + QFileInfo(*material.cover).fileName();
        }
    }
    const std::optional<QString> coverPath = !imageBytes.isEmpty()
        ? std::optional<QString>(target + QStringLiteral("/.category-cover") + extension)
        : (removeCover ? std::nullopt
                       : std::optional<QString>(next.categories.at(
                             std::distance(next.categories.cbegin(),
                                 std::find_if(next.categories.cbegin(), next.categories.cend(),
                                     [&](const MediaCategory& item) { return item.id == identifier; })))
                             .cover));
    for (MediaCategory& category : next.categories) {
        if (category.id == identifier)
            category.cover = coverPath;
    }

    if (pathEquals(original, target) && imageBytes.isEmpty() && !removeCover) {
        if (legacyKey.isEmpty())
            return {};
        MediaLibraryState committed;
        if (auto error = transact(*state, next, {}, &committed); !error.ok)
            return error;
        *state = std::move(committed);
        return {};
    }
    if (auto error = ensureVacant(target, original); !error.ok)
        return error;

    MediaLibraryState committed;
    if (auto error = transact(*state, next, [&](const QString&, const QString& stage,
                                         const QString& transactionOriginal,
                                         const std::function<MediaError(const QString&, const QString&)>& moveDirectory) -> MediaError {
            const QString targetFull = resolveSafe(target);
            const QString originalFull = original.isEmpty() ? QString() : resolveSafe(original);
            if (targetFull.isEmpty())
                return failure(QStringLiteral("invalid_path"), QStringLiteral("分类路径无效。"));
            if (!exists) {
                if (!QDir().mkpath(stage))
                    return failure(QStringLiteral("io_error"), QStringLiteral("无法创建分类临时目录。"));
                if (!imageBytes.isEmpty()) {
                    QString error;
                    if (!writeBytes(QDir(stage).filePath(QStringLiteral(".category-cover") + extension), imageBytes, &error))
                        return failure(QStringLiteral("io_error"), error);
                }
                return moveDirectory(stage, targetFull);
            }
            if (imageBytes.isEmpty() && !removeCover) {
                if (auto error = moveDirectory(originalFull, stage); !error.ok)
                    return error;
                return moveDirectory(stage, targetFull);
            }
            if (auto error = copyTree(originalFull, stage); !error.ok)
                return error;
            const QString previousCoverName = previous->cover.has_value()
                ? QFileInfo(*previous->cover).fileName() : QString();
            if (!imageBytes.isEmpty()) {
                QString writeError;
                if (!writeBytes(QDir(stage).filePath(QStringLiteral(".category-cover") + extension), imageBytes, &writeError))
                    return failure(QStringLiteral("io_error"), writeError);
                if (!previousCoverName.isEmpty()
                    && previousCoverName.compare(QStringLiteral(".category-cover") + extension, Qt::CaseInsensitive) != 0)
                    QFile::remove(QDir(stage).filePath(previousCoverName));
            } else if (removeCover && !previousCoverName.isEmpty()) {
                QFile::remove(QDir(stage).filePath(previousCoverName));
            }
            if (auto error = moveDirectory(originalFull, transactionOriginal); !error.ok)
                return error;
            return moveDirectory(stage, targetFull);
        }, &committed); !error.ok)
        return error;
    *state = std::move(committed);
    return {};
}

MediaError MediaLibrary::saveMaterial(const QJsonObject& body, MediaLibraryState* state)
{
    return saveMaterialImpl(body, {}, state);
}

MediaError MediaLibrary::saveMaterialImpl(const QJsonObject& body, const QString& legacyKey, MediaLibraryState* state)
{
    const QString identifier = jsonString(body, QStringLiteral("id"));
    if (identifier.trimmed().isEmpty() || identifier.size() > 160)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("素材标识无效。"));
    const QString name = jsonString(body, QStringLiteral("name"));
    if (auto error = validateName(name, MaxMaterialNameLength); !error.ok)
        return error;
    const QString categoryId = jsonString(body, QStringLiteral("categoryId"));
    if (!categoryId.isEmpty() && categoryPath(*state, categoryId).isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("所属分类不存在。"));
    const QString note = jsonString(body, QStringLiteral("note"));
    if (note.size() > MaxNoteLength)
        return failure(QStringLiteral("invalid_content"), QStringLiteral("提示词超过 100,000 字符，请缩短后重试。"));

    const auto previous = std::find_if(state->materials.cbegin(), state->materials.cend(),
        [&](const MediaItem& item) { return item.id == identifier; });
    const bool exists = previous != state->materials.cend();
    const QJsonValue coverValue = jsonValue(body, QStringLiteral("cover"));
    const QString cover = coverValue.isString() ? coverValue.toString() : QString();
    QByteArray imageBytes;
    QString extension;
    if (cover.startsWith(QStringLiteral("data:"), Qt::CaseInsensitive)) {
        if (auto error = decodeImage(cover, &imageBytes, &extension); !error.ok)
            return error;
    } else if (exists && previous->cover.has_value()) {
        extension = QFileInfo(*previous->cover).suffix().prepend(QLatin1Char('.'));
        const QString previousFull = resolveSafe(*previous->cover);
        if (previousFull.isEmpty() || !QFileInfo::exists(previousFull))
            return failure(QStringLiteral("io_error"), QStringLiteral("素材原图已缺失，请重新选择图片后保存。"));
    } else if (!cover.isEmpty()) {
        return failure(QStringLiteral("invalid_content"), QStringLiteral("请重新选择要保存的图片。"));
    }

    for (const MediaItem& item : state->materials) {
        if (item.id != identifier && item.categoryId == categoryId
            && item.name.compare(name, Qt::CaseInsensitive) == 0)
            return failure(QStringLiteral("invalid_content"), QStringLiteral("当前分类已存在同名图片，请更换名称。"));
    }

    MediaItem material;
    material.id = identifier;
    material.name = name;
    material.categoryId = categoryId;
    material.note = note;
    material.updatedAt = nowIso();
    material.favorite = exists ? previous->favorite : jsonValue(body, QStringLiteral("favorite")).toBool(false);
    material.tags = jsonValue(body, QStringLiteral("tags")).isArray()
        ? jsonStringList(body, QStringLiteral("tags"))
        : (exists ? previous->tags : QStringList{});
    const QString target = materialPath(*state, material);
    const QString original = exists ? materialPath(*state, *previous) : QString();
    if (auto error = ensureVacant(target, original); !error.ok)
        return error;
    if (!extension.isEmpty())
        material.cover = target + QLatin1Char('/') + name + extension;

    MediaLibraryState next = *state;
    const auto previousMutable = std::find_if(next.materials.begin(), next.materials.end(),
        [&](const MediaItem& item) { return item.id == identifier; });
    if (previousMutable == next.materials.end())
        next.materials.append(material);
    else
        *previousMutable = material;
    next.legacyHandledIds = legacyIds(*state, legacyKey);

    MediaLibraryState committed;
    if (auto error = transact(*state, next, [&](const QString&, const QString& stage,
                                         const QString& transactionOriginal,
                                         const std::function<MediaError(const QString&, const QString&)>& moveDirectory) -> MediaError {
            const QString targetFull = resolveSafe(target);
            const QString originalFull = original.isEmpty() ? QString() : resolveSafe(original);
            if (targetFull.isEmpty())
                return failure(QStringLiteral("invalid_path"), QStringLiteral("素材路径无效。"));
            if (exists) {
                if (auto error = copyTree(originalFull, stage); !error.ok)
                    return error;
            } else if (!QDir().mkpath(stage)) {
                return failure(QStringLiteral("io_error"), QStringLiteral("无法创建素材临时目录。"));
            }

            const QString imageTarget = extension.isEmpty()
                ? QString() : QDir(stage).filePath(name + extension);
            if (!imageTarget.isEmpty()) {
                const QString oldName = exists && previous->cover.has_value()
                    ? QFileInfo(*previous->cover).fileName() : QString();
                if (QFileInfo::exists(imageTarget)
                    && oldName.compare(QFileInfo(imageTarget).fileName(), Qt::CaseInsensitive) != 0)
                    return failure(QStringLiteral("conflict"),
                        QStringLiteral("素材目录内已有同名文件，已保留原文件，请更换名称。"));
                if (!oldName.isEmpty() && oldName.compare(name + extension, Qt::CaseSensitive) != 0) {
                    const QString oldPath = QDir(stage).filePath(oldName);
                    if (QFileInfo::exists(oldPath)) {
                        const QString temporary = QDir(stage).filePath(
                            QStringLiteral(".rename-") + QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-')));
                        if (!QDir().rename(oldPath, temporary) || !QDir().rename(temporary, imageTarget))
                            return failure(QStringLiteral("io_error"), QStringLiteral("素材图片改名失败，原文件已保留。"));
                    }
                }
                if (!imageBytes.isEmpty()) {
                    QString writeError;
                    if (!writeBytes(imageTarget, imageBytes, &writeError))
                        return failure(QStringLiteral("io_error"), writeError);
                }
            }
            QString writeError;
            if (!writeBytes(QDir(stage).filePath(QStringLiteral("名称.txt")), name.toUtf8(), &writeError))
                return failure(QStringLiteral("io_error"), writeError);
            if (!writeBytes(QDir(stage).filePath(QStringLiteral("提示词.txt")), note.toUtf8(), &writeError))
                return failure(QStringLiteral("io_error"), writeError);
            if (exists) {
                if (auto error = moveDirectory(originalFull, transactionOriginal); !error.ok)
                    return error;
            }
            return moveDirectory(stage, targetFull);
        }, &committed); !error.ok)
        return error;
    *state = std::move(committed);
    return {};
}

MediaError MediaLibrary::deleteCategory(const QString& identifier, MediaLibraryState* state)
{
    const auto category = std::find_if(state->categories.cbegin(), state->categories.cend(),
        [&](const MediaCategory& item) { return item.id == identifier; });
    if (category == state->categories.cend())
        return failure(QStringLiteral("not_found"), QStringLiteral("分类不存在，请刷新后重试。"));
    QSet<QString> scope{identifier};
    while (true) {
        QStringList children;
        for (const MediaCategory& item : state->categories) {
            if (scope.contains(item.parent) && !scope.contains(item.id))
                children.append(item.id);
        }
        if (children.isEmpty())
            break;
        for (const QString& child : children)
            scope.insert(child);
    }
    const QString path = categoryPath(*state, identifier);
    if (path.isEmpty())
        return failure(QStringLiteral("invalid_content"), QStringLiteral("分类层级无效。"));
    const QString full = resolveSafe(path);
    if (full.isEmpty())
        return failure(QStringLiteral("invalid_path"), QStringLiteral("分类路径无效。"));
    if (auto error = checkTree(full); !error.ok)
        return error;

    MediaLibraryState next = *state;
    QStringList handled = next.legacyHandledIds;
    if (!next.legacyImported) {
        for (const QString& id : scope) {
            const QString key = QStringLiteral("category:") + id;
            if (!handled.contains(key))
                handled.append(key);
        }
        for (const MediaItem& item : state->materials) {
            if (scope.contains(item.categoryId)) {
                const QString key = QStringLiteral("material:") + item.id;
                if (!handled.contains(key))
                    handled.append(key);
            }
        }
    }
    next.legacyHandledIds = handled;
    next.categories.erase(std::remove_if(next.categories.begin(), next.categories.end(),
                              [&](const MediaCategory& item) { return scope.contains(item.id); }),
        next.categories.end());
    next.materials.erase(std::remove_if(next.materials.begin(), next.materials.end(),
                             [&](const MediaItem& item) { return scope.contains(item.categoryId); }),
        next.materials.end());

    MediaLibraryState committed;
    if (auto error = transact(*state, next, [&](const QString&, const QString&,
                                         const QString& transactionOriginal,
                                         const std::function<MediaError(const QString&, const QString&)>&) -> MediaError {
            if (!QDir().rename(full, transactionOriginal))
                return failure(QStringLiteral("io_error"), QStringLiteral("删除分类目录失败，原内容已保留。"));
            return {};
        }, &committed); !error.ok)
        return error;
    *state = std::move(committed);
    return {};
}

MediaError MediaLibrary::deleteMaterial(const QString& identifier, MediaLibraryState* state)
{
    const auto material = std::find_if(state->materials.cbegin(), state->materials.cend(),
        [&](const MediaItem& item) { return item.id == identifier; });
    if (material == state->materials.cend())
        return failure(QStringLiteral("not_found"), QStringLiteral("素材不存在，请刷新后重试。"));
    const QString path = materialPath(*state, *material);
    const QString full = resolveSafe(path);
    if (full.isEmpty())
        return failure(QStringLiteral("invalid_path"), QStringLiteral("素材路径无效。"));
    if (auto error = checkTree(full); !error.ok)
        return error;

    MediaLibraryState next = *state;
    if (!next.legacyImported) {
        const QString key = QStringLiteral("material:") + identifier;
        if (!next.legacyHandledIds.contains(key))
            next.legacyHandledIds.append(key);
    }
    next.materials.erase(std::remove_if(next.materials.begin(), next.materials.end(),
                             [&](const MediaItem& item) { return item.id == identifier; }),
        next.materials.end());

    MediaLibraryState committed;
    if (auto error = transact(*state, next, [&](const QString&, const QString&,
                                         const QString& transactionOriginal,
                                         const std::function<MediaError(const QString&, const QString&)>&) -> MediaError {
            if (!QDir().rename(full, transactionOriginal))
                return failure(QStringLiteral("io_error"), QStringLiteral("删除素材目录失败，原内容已保留。"));
            return {};
        }, &committed); !error.ok)
        return error;
    *state = std::move(committed);
    return {};
}

MediaError MediaLibrary::markLegacy(const QString& key, MediaLibraryState* state)
{
    if (state->legacyHandledIds.contains(key))
        return {};
    MediaLibraryState next = *state;
    next.legacyHandledIds.append(key);
    MediaLibraryState committed;
    if (auto error = transact(*state, next, {}, &committed); !error.ok)
        return error;
    *state = std::move(committed);
    return {};
}

MediaError MediaLibrary::importLegacy(const QJsonObject& body, MediaLibraryState* state)
{
    if (state->legacyImported)
        return {};
    const QJsonValue version = jsonValue(body, QStringLiteral("version"));
    const QJsonValue categoriesValue = jsonValue(body, QStringLiteral("categories"));
    const QJsonValue materialsValue = jsonValue(body, QStringLiteral("materials"));
    if (!version.isDouble() || version.toInt(-1) != 1 || !categoriesValue.isArray() || !materialsValue.isArray())
        return failure(QStringLiteral("invalid_content"),
            QStringLiteral("旧版素材库格式无效，浏览器中的资料已保留。"));

    QVector<QJsonObject> pending;
    for (const QJsonValue& value : categoriesValue.toArray()) {
        if (!value.isObject())
            return failure(QStringLiteral("invalid_content"), QStringLiteral("旧版分类格式无效。"));
        pending.append(value.toObject());
    }
    while (!pending.isEmpty()) {
        QVector<QJsonObject> ready;
        for (const QJsonObject& category : pending) {
            const QString parent = jsonString(category, QStringLiteral("parent"));
            if (parent.isEmpty() || !categoryPath(*state, parent).isEmpty()
                || state->legacyHandledIds.contains(QStringLiteral("category:") + parent))
                ready.append(category);
        }
        if (ready.isEmpty())
            return failure(QStringLiteral("invalid_content"),
                QStringLiteral("旧版分类层级无效，原资料已保留。"));
        for (const QJsonObject& category : ready) {
            const QString id = jsonString(category, QStringLiteral("id"));
            const QString key = QStringLiteral("category:") + id;
            const QString parent = jsonString(category, QStringLiteral("parent"));
            const bool exists = std::any_of(state->categories.cbegin(), state->categories.cend(),
                [&](const MediaCategory& item) { return item.id == id; });
            if (!state->legacyHandledIds.contains(key) && !exists
                && (parent.isEmpty() || !categoryPath(*state, parent).isEmpty())) {
                if (auto error = saveCategoryImpl(category, key, state); !error.ok)
                    return error;
            } else {
                if (auto error = markLegacy(key, state); !error.ok)
                    return error;
            }
            pending.erase(std::remove_if(pending.begin(), pending.end(),
                              [&](const QJsonObject& item) { return jsonString(item, QStringLiteral("id")) == id; }),
                pending.end());
        }
    }
    for (const QJsonValue& value : materialsValue.toArray()) {
        if (!value.isObject())
            return failure(QStringLiteral("invalid_content"), QStringLiteral("旧版素材格式无效。"));
        const QJsonObject material = value.toObject();
        const QString id = jsonString(material, QStringLiteral("id"));
        const QString key = QStringLiteral("material:") + id;
        const QString categoryId = jsonString(material, QStringLiteral("categoryId"));
        const bool exists = std::any_of(state->materials.cbegin(), state->materials.cend(),
            [&](const MediaItem& item) { return item.id == id; });
        const bool deletedCategory = !categoryId.isEmpty() && categoryPath(*state, categoryId).isEmpty()
            && state->legacyHandledIds.contains(QStringLiteral("category:") + categoryId);
        if (!state->legacyHandledIds.contains(key) && !exists && !deletedCategory) {
            if (auto error = saveMaterialImpl(material, key, state); !error.ok)
                return error;
        } else {
            if (auto error = markLegacy(key, state); !error.ok)
                return error;
        }
    }

    MediaLibraryState next = *state;
    next.legacyImported = true;
    MediaLibraryState committed;
    if (auto error = transact(*state, next, {}, &committed); !error.ok)
        return error;
    *state = std::move(committed);
    return {};
}

QJsonObject toJson(const OutputMediaItem& item)
{
    return QJsonObject{
        {QStringLiteral("relativePath"), item.relativePath},
        {QStringLiteral("name"), item.name},
        {QStringLiteral("size"), item.size},
        {QStringLiteral("updatedAt"), item.updatedAt},
        {QStringLiteral("url"), item.url},
        {QStringLiteral("kind"), item.kind},
        {QStringLiteral("mimeType"), item.mimeType},
        {QStringLiteral("favorite"), item.favorite},
    };
}

QString OutputMedia::buildUrl(const QString& relativePath, qint64 version)
{
    return QStringLiteral("https://%1/%2?v=%3").arg(QString::fromLatin1(ImageHost),
        encodeUrlPath(relativePath)).arg(version);
}

QString OutputMedia::mimeType(const QString& extension)
{
    return mimeForExtension(extension.startsWith(QLatin1Char('.')) ? extension : QLatin1Char('.') + extension);
}

bool OutputMedia::isVideoExtension(const QString& extension)
{
    const QString lower = extension.toLower();
    return lower == QStringLiteral(".mp4") || lower == QStringLiteral(".webm")
        || lower == QStringLiteral(".mov") || lower == QStringLiteral(".mkv");
}

OutputMedia::OutputMedia(const QString& installationRoot)
{
    installationRoot_ = normalizedPath(installationRoot);
    rootPath_ = normalizedPath(QDir(installationRoot_).filePath(QStringLiteral("materials/output_images")));
    mediaRootPath_ = normalizedPath(QDir(installationRoot_).filePath(QStringLiteral("materials/output_media")));
    favoriteIndexPath_ = QDir(rootPath_).filePath(QStringLiteral(".favorites.json"));
    QDir().mkpath(rootPath_);
    QDir().mkpath(mediaRootPath_);
}

QString OutputMedia::resolveSafe(const QString& relative) const
{
    if (relative.trimmed().isEmpty() || QFileInfo(relative).isAbsolute())
        return {};
    const QString normalized = relative;
    if (normalized.contains(QRegularExpression(QStringLiteral("(^|[/\\\\])\\.\\.?($|[/\\\\])")))
        || normalized.contains(QLatin1Char(':')) || normalized.contains(QLatin1Char('\0')))
        return {};
    const QStringList parts = normalized.split(QRegularExpression(QStringLiteral("[/\\\\]")), Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return {};
    static const QString invalid = QStringLiteral("<>:\"/\\|?*");
    for (const QString& part : parts) {
        if (part.trimmed().isEmpty() || part == QStringLiteral(".") || part == QStringLiteral(".."))
            return {};
        for (const QChar character : part) {
            if (character.unicode() < 32 || invalid.contains(character))
                return {};
        }
    }
    const bool telaVideo = parts.size() > 1 && parts.first().compare(QStringLiteral("output_media"), Qt::CaseInsensitive) == 0
        && isVideoExtension(QLatin1Char('.') + QFileInfo(parts.last()).suffix());
    const QString mediaRoot = telaVideo ? mediaRootPath_ : rootPath_;
    const QStringList localParts = telaVideo ? parts.mid(1) : parts;
    if (localParts.isEmpty())
        return {};
    const QString candidate = normalizedPath(QDir(mediaRoot).filePath(localParts.join(QLatin1Char('/'))));
    if (!isWithin(mediaRoot, candidate) || pathEquals(mediaRoot, candidate))
        return {};
    if (!isMediaExtension(QLatin1Char('.') + QFileInfo(candidate).suffix()))
        return {};
    return candidate;
}

MediaError OutputMedia::enumerateRoot(const QString& root, const QString& prefix,
    QVector<OutputMediaItem>* items) const
{
    if (auto error = checkAncestors(root); !error.ok)
        return error;
    if (!QDir(root).exists())
        return {};
    QVector<QString> pending{root};
    while (!pending.isEmpty()) {
        const QString directory = pending.takeLast();
        if (auto error = checkAncestors(directory); !error.ok)
            return error;
        const QFileInfoList entries = QDir(directory).entryInfoList(
            QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        for (const QFileInfo& entry : entries) {
            if (isReparsePoint(entry.absoluteFilePath()))
                continue;
            if (entry.isDir()) {
                pending.append(entry.absoluteFilePath());
                continue;
            }
            const QString extension = QLatin1Char('.') + entry.suffix().toLower();
            if (!isMediaExtension(extension))
                continue;
            if (!prefix.isEmpty() && !isVideoExtension(extension))
                continue;
            const QString relative = QDir(root).relativeFilePath(entry.absoluteFilePath()).replace(QLatin1Char('\\'), QLatin1Char('/'));
            const QString fullRelative = prefix.isEmpty() ? relative : prefix + QLatin1Char('/') + relative;
            OutputMediaItem item;
            item.relativePath = fullRelative;
            item.name = entry.fileName();
            item.size = entry.size();
            item.updatedAt = entry.lastModified().toUTC().toString(Qt::ISODateWithMs);
            item.url = buildUrl(fullRelative, entry.lastModified().toUTC().toMSecsSinceEpoch());
            item.kind = isVideoExtension(extension) ? QStringLiteral("video") : QStringLiteral("image");
            item.mimeType = mimeType(extension);
            items->append(item);
        }
    }
    return {};
}

MediaError OutputMedia::list(QVector<OutputMediaItem>* items, QJsonObject* result)
{
    QMutexLocker locker(&outputMutex());
    items->clear();
    if (auto error = enumerateRoot(rootPath_, {}, items); !error.ok)
        return error;
    if (auto error = enumerateRoot(mediaRootPath_, QStringLiteral("output_media"), items); !error.ok)
        return error;
    std::sort(items->begin(), items->end(), [](const OutputMediaItem& left, const OutputMediaItem& right) {
        if (left.updatedAt != right.updatedAt)
            return left.updatedAt > right.updatedAt;
        return left.relativePath.compare(right.relativePath, Qt::CaseInsensitive) < 0;
    });
    QJsonObject favorites;
    if (QFileInfo::exists(favoriteIndexPath_)) {
        MediaError readError;
        const QByteArray bytes = readAll(favoriteIndexPath_, &readError);
        if (readError.ok) {
            const QJsonDocument document = QJsonDocument::fromJson(bytes);
            if (document.isObject())
                favorites = document.object();
        }
    }
    QJsonArray array;
    for (OutputMediaItem& item : *items) {
        item.favorite = favorites.value(item.relativePath).toBool(false);
        array.append(toJson(item));
    }
    if (result) {
        *result = QJsonObject{
            {QStringLiteral("rootPath"), rootPath_},
            {QStringLiteral("mediaRootPath"), mediaRootPath_},
            {QStringLiteral("images"), array},
            {QStringLiteral("total"), array.size()},
        };
    }
    return {};
}

MediaError OutputMedia::search(const MediaSearchQuery& query, QVector<OutputMediaItem>* items, QJsonObject* result)
{
    QMutexLocker locker(&outputMutex());
    items->clear();
    if (auto error = enumerateRoot(rootPath_, {}, items); !error.ok)
        return error;
    if (auto error = enumerateRoot(mediaRootPath_, QStringLiteral("output_media"), items); !error.ok)
        return error;
    std::sort(items->begin(), items->end(), [](const OutputMediaItem& left, const OutputMediaItem& right) {
        if (left.updatedAt != right.updatedAt)
            return left.updatedAt > right.updatedAt;
        return left.relativePath.compare(right.relativePath, Qt::CaseInsensitive) < 0;
    });
    QJsonObject favorites;
    if (QFileInfo::exists(favoriteIndexPath_)) {
        MediaError readError;
        const QByteArray bytes = readAll(favoriteIndexPath_, &readError);
        if (!readError.ok)
            return readError;
        const QJsonDocument document = QJsonDocument::fromJson(bytes);
        if (!document.isObject())
            return failure(QStringLiteral("invalid_index"), QStringLiteral("索引文件损坏，原文件已保留。"));
        favorites = document.object();
    }
    for (OutputMediaItem& item : *items)
        item.favorite = favorites.value(item.relativePath).toBool(false);
    const QString needle = query.text.trimmed();
    QVector<OutputMediaItem> filtered;
    for (const OutputMediaItem& item : *items) {
        if (query.favoritesOnly && !item.favorite)
            continue;
        if (!needle.isEmpty() && !item.name.contains(needle, Qt::CaseInsensitive)
            && !item.relativePath.contains(needle, Qt::CaseInsensitive))
            continue;
        filtered.append(item);
    }
    const int total = filtered.size();
    const int start = std::clamp(query.offset, 0, total);
    const int end = std::min(total, start + std::clamp(query.limit, 1, 500));
    QJsonArray array;
    for (int index = start; index < end; ++index)
        array.append(toJson(filtered.at(index)));
    *result = QJsonObject{
        {QStringLiteral("images"), array},
        {QStringLiteral("total"), total},
        {QStringLiteral("offset"), start},
        {QStringLiteral("limit"), std::clamp(query.limit, 1, 500)},
    };
    return {};
}

MediaError OutputMedia::resolvePath(const QString& relativePath, QString* fullPath) const
{
    const QString full = resolveSafe(relativePath);
    if (full.isEmpty())
        return failure(QStringLiteral("invalid_path"), QStringLiteral("输出媒体路径无效。"));
    if (auto error = checkAncestors(full); !error.ok)
        return error;
    if (!QFileInfo::exists(full))
        return failure(QStringLiteral("not_found"), QStringLiteral("输出媒体不存在。"));
    *fullPath = full;
    return {};
}

MediaError OutputMedia::readRange(const QString& relativePath, qint64 offset, qint64 length,
    QByteArray* bytes, qint64* totalSize) const
{
    QString full;
    if (auto error = resolvePath(relativePath, &full); !error.ok)
        return error;
    QFile file(full);
    if (!file.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("io_error"), QStringLiteral("读取输出媒体失败。"));
    const qint64 size = file.size();
    if (totalSize)
        *totalSize = size;
    if (offset < 0 || offset > size)
        return failure(QStringLiteral("invalid_arguments"), QStringLiteral("输出媒体范围无效。"));
    if (!file.seek(offset))
        return failure(QStringLiteral("io_error"), QStringLiteral("定位输出媒体失败。"));
    const qint64 remaining = size - offset;
    const qint64 count = length < 0 ? remaining : std::min(length, remaining);
    *bytes = file.read(count);
    if (bytes->size() != count)
        return failure(QStringLiteral("io_error"), QStringLiteral("读取输出媒体不完整。"));
    return {};
}

MediaError OutputMedia::setFavorite(const QString& relativePath, bool favorite, QJsonObject* result)
{
    QMutexLocker locker(&outputMutex());
    QString full;
    if (auto error = resolvePath(relativePath, &full); !error.ok)
        return error;
    QJsonObject favorites;
    if (QFileInfo::exists(favoriteIndexPath_)) {
        MediaError readError;
        const QByteArray bytes = readAll(favoriteIndexPath_, &readError);
        if (!readError.ok)
            return readError;
        const QJsonDocument document = QJsonDocument::fromJson(bytes);
        if (!document.isObject())
            return failure(QStringLiteral("invalid_index"), QStringLiteral("输出收藏索引损坏，原文件已保留。"));
        favorites = document.object();
    }
    if (favorite)
        favorites.insert(relativePath, true);
    else
        favorites.remove(relativePath);
    QString writeError;
    if (!writeJsonAtomic(favoriteIndexPath_, favorites, &writeError))
        return failure(QStringLiteral("io_error"), writeError);
    *result = QJsonObject{
        {QStringLiteral("relativePath"), relativePath},
        {QStringLiteral("favorite"), favorite},
    };
    return {};
}

MediaError OutputMedia::favoriteToLibrary(const QString& relativePath, MediaLibrary& library,
    QJsonObject* result)
{
    QString full;
    if (auto error = resolvePath(relativePath, &full); !error.ok)
        return error;
    const QString extension = QFileInfo(full).suffix().toLower();
    if (isVideoExtension(extension))
        return failure(QStringLiteral("invalid_arguments"),
            QStringLiteral("视频输出请使用 Tela 输出收藏，素材图片库只接收图片。"));
    MediaError readError;
    const QByteArray bytes = readAll(full, &readError);
    if (!readError.ok)
        return readError;
    {
        QMutexLocker locker(&outputMutex());
        QJsonObject favorites;
        if (QFileInfo::exists(favoriteIndexPath_)) {
            MediaError favoriteReadError;
            const QByteArray favoriteBytes = readAll(favoriteIndexPath_, &favoriteReadError);
            if (!favoriteReadError.ok)
                return favoriteReadError;
            const QJsonDocument document = QJsonDocument::fromJson(favoriteBytes);
            if (!document.isObject())
                return failure(QStringLiteral("invalid_index"), QStringLiteral("索引文件损坏，原文件已保留。"));
            favorites = document.object();
        }
        favorites.insert(relativePath, true);
        QString writeError;
        if (!writeJsonAtomic(favoriteIndexPath_, favorites, &writeError))
            return failure(QStringLiteral("io_error"), writeError);
    }
    const QString mime = mimeType(extension);
    const QString dataUrl = QStringLiteral("data:%1;base64,%2").arg(mime, QString::fromLatin1(bytes.toBase64()));
    const QString id = QStringLiteral("output-") + QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().left(16));
    QJsonObject body{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), QFileInfo(full).completeBaseName()},
        {QStringLiteral("categoryId"), QString()},
        {QStringLiteral("note"), QStringLiteral("来自输出媒体收藏")},
        {QStringLiteral("cover"), dataUrl},
    };
    MediaLibraryState state;
    if (auto error = library.load(&state); !error.ok)
        return error;
    const bool exists = std::any_of(state.materials.cbegin(), state.materials.cend(),
        [&](const MediaItem& item) { return item.id == id; });
    QJsonObject libraryResult;
    if (!exists) {
        if (auto error = library.request(QStringLiteral("material.save"), body, std::nullopt, &libraryResult); !error.ok)
            return error;
    } else {
        if (auto error = library.request(QStringLiteral("library"), {}, std::nullopt, &libraryResult); !error.ok)
            return error;
    }
    *result = QJsonObject{
        {QStringLiteral("id"), id},
        {QStringLiteral("favorite"), true},
        {QStringLiteral("library"), libraryResult},
    };
    return {};
}

} // namespace cj::media
