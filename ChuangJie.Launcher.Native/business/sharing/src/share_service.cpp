#include "cj/business/sharing/share_service.hpp"

#include "cj/business/sharing/share_http_server.hpp"
#include "cj/business/sharing/share_tunnel.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

#include "../../common/library_lock.hpp"

namespace cj::sharing {
namespace {

QMutex& libraryMutex()
{
    static QMutex mutex;
    return mutex;
}

QString normalizedPath(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

QString jsonString(const QJsonObject& object, const QString& name, const QString& fallback = {})
{
    if (object.contains(name)) {
        return object.value(name).isString() ? object.value(name).toString() : fallback;
    }
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
            return it.value().isString() ? it.value().toString() : fallback;
        }
    }
    return fallback;
}

QJsonValue jsonValue(const QJsonObject& object, const QString& name)
{
    if (object.contains(name)) {
        return object.value(name);
    }
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
            return it.value();
        }
    }
    return {};
}

QStringList jsonStringList(const QJsonObject& object, const QString& name)
{
    const QJsonValue value = jsonValue(object, name);
    QStringList result;
    if (value.isArray()) {
        for (const QJsonValue& item : value.toArray()) {
            if (item.isString()) {
                result.append(item.toString());
            }
        }
    }
    return result;
}

bool checkAncestors(const QString& path)
{
    QString current = normalizedPath(path);
    while (!current.isEmpty()) {
        const QFileInfo info(current);
        if (info.exists() || info.isSymLink()) {
            if (info.isSymLink()) {
                return false;
            }
#if defined(Q_OS_WIN)
            const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(current.utf16()));
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                return false;
            }
#endif
        }
        const QString parent = QFileInfo(current).absolutePath();
        if (parent == current || parent.isEmpty()) {
            break;
        }
        current = parent;
    }
    return true;
}

QString categoryPath(const ShareLibrary& library, const QString& id)
{
    QStringList parts;
    QSet<QString> visited;
    QString current = id;
    while (!current.isEmpty()) {
        if (visited.contains(current)) {
            return {};
        }
        visited.insert(current);
        const auto found = std::find_if(library.categories.cbegin(), library.categories.cend(),
            [&](const ShareCategory& category) { return category.id == current; });
        if (found == library.categories.cend()) {
            return {};
        }
        parts.prepend(found->name);
        current = found->parent;
    }
    return parts.join(QLatin1Char('/'));
}

ShareError readLibrary(const QString& rootPath, ShareLibrary* library)
{
    if (library == nullptr) {
        return ShareError::failure(QStringLiteral("invalid_request"), QStringLiteral("缺少素材库输出。"));
    }
    if (rootPath.trimmed().isEmpty()) {
        return ShareError::failure(QStringLiteral("invalid_path"), QStringLiteral("素材库路径为空。"));
    }
    QMutexLocker locker(&libraryMutex());
    const QString root = normalizedPath(rootPath);
    if (!checkAncestors(root)) {
        return ShareError::failure(QStringLiteral("io_error"),
            QStringLiteral("素材路径包含链接或重解析点，请使用普通文件夹。"));
    }
    cj::media::LibraryLock lock(QDir(root).filePath(QStringLiteral(".library.lock")));
    if (!lock.tryLock(10000)) {
        return ShareError::failure(QStringLiteral("busy"), QStringLiteral("素材库正在被另一项操作占用，请稍后重试。"));
    }
    const QString indexPath = QDir(root).filePath(QStringLiteral(".library.json"));
    const QFileInfo index(indexPath);
    if (!index.exists()) {
        if (index.isSymLink()) {
            return ShareError::failure(QStringLiteral("io_error"), QStringLiteral("素材索引不能是链接。"));
        }
        *library = {};
        return {};
    }
    QFile file(indexPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return ShareError::failure(QStringLiteral("io_error"), QStringLiteral("无法读取素材库索引。"));
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        return ShareError::failure(QStringLiteral("io_error"), QStringLiteral("读取素材库索引失败。"));
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return ShareError::failure(QStringLiteral("invalid_index"),
            QStringLiteral("素材库索引读取失败，原文件已保留，请恢复索引后重试。"));
    }
    const QJsonObject object = document.object();
    const QJsonValue version = jsonValue(object, QStringLiteral("version"));
    const QJsonValue categories = jsonValue(object, QStringLiteral("categories"));
    const QJsonValue materials = jsonValue(object, QStringLiteral("materials"));
    if (!version.isDouble() || version.toInt(-1) != 1 || !categories.isArray() || !materials.isArray()) {
        return ShareError::failure(QStringLiteral("invalid_index"), QStringLiteral("素材库索引格式无效。"));
    }
    ShareLibrary parsed;
    parsed.revision = static_cast<qint64>(jsonValue(object, QStringLiteral("revision")).toDouble(0));
    if (parsed.revision < 0) {
        return ShareError::failure(QStringLiteral("invalid_index"), QStringLiteral("素材库索引版本无效。"));
    }
    for (const QJsonValue& value : categories.toArray()) {
        if (!value.isObject()) {
            return ShareError::failure(QStringLiteral("invalid_index"), QStringLiteral("素材库索引格式无效。"));
        }
        const QJsonObject item = value.toObject();
        ShareCategory category;
        category.id = jsonString(item, QStringLiteral("id"));
        category.name = jsonString(item, QStringLiteral("name"));
        category.parent = jsonString(item, QStringLiteral("parent"));
        if (category.id.trimmed().isEmpty() || category.id.size() > 160 || category.name.trimmed().isEmpty()) {
            return ShareError::failure(QStringLiteral("invalid_index"), QStringLiteral("素材分类标识无效。"));
        }
        const QJsonValue cover = jsonValue(item, QStringLiteral("cover"));
        if (!cover.isNull() && !cover.isUndefined()) {
            if (!cover.isString()) {
                return ShareError::failure(QStringLiteral("invalid_index"), QStringLiteral("分类封面路径无效。"));
            }
            category.cover = cover.toString();
        }
        parsed.categories.append(category);
    }
    for (const QJsonValue& value : materials.toArray()) {
        if (!value.isObject()) {
            return ShareError::failure(QStringLiteral("invalid_index"), QStringLiteral("素材库索引格式无效。"));
        }
        const QJsonObject item = value.toObject();
        ShareMaterial material;
        material.id = jsonString(item, QStringLiteral("id"));
        material.name = jsonString(item, QStringLiteral("name"));
        material.categoryId = jsonString(item, QStringLiteral("categoryId"));
        material.note = jsonString(item, QStringLiteral("note"));
        material.updatedAt = jsonString(item, QStringLiteral("updatedAt"));
        if (material.id.trimmed().isEmpty() || material.id.size() > 160 || material.name.trimmed().isEmpty()) {
            return ShareError::failure(QStringLiteral("invalid_index"), QStringLiteral("素材标识无效。"));
        }
        if (!material.categoryId.isEmpty() && categoryPath(parsed, material.categoryId).isEmpty()) {
            return ShareError::failure(QStringLiteral("invalid_index"), QStringLiteral("素材所属分类不存在。"));
        }
        const QJsonValue cover = jsonValue(item, QStringLiteral("cover"));
        if (!cover.isNull() && !cover.isUndefined()) {
            if (!cover.isString()) {
                return ShareError::failure(QStringLiteral("invalid_index"), QStringLiteral("素材图片路径无效。"));
            }
            material.cover = cover.toString();
        }
        parsed.materials.append(material);
    }
    *library = std::move(parsed);
    return {};
}

QString resolveLibraryFile(const QString& rootPath, const QString& relative)
{
    if (relative.trimmed().isEmpty() || QFileInfo(relative).isAbsolute() || relative.contains(QChar(0))) {
        return {};
    }
    const QStringList parts = relative.split(QRegularExpression(QStringLiteral("[/\\\\]")), Qt::SkipEmptyParts);
    if (parts.isEmpty()) {
        return {};
    }
    for (const QString& part : parts) {
        if (part == QStringLiteral(".") || part == QStringLiteral("..") || part.isEmpty()) {
            return {};
        }
    }
    const QString root = normalizedPath(rootPath);
    const QString candidate = normalizedPath(QDir(root).filePath(relative));
#if defined(Q_OS_WIN)
    if (candidate.compare(root, Qt::CaseInsensitive) != 0
        && !candidate.startsWith(root + QLatin1Char('/'), Qt::CaseInsensitive)) {
        return {};
    }
#else
    if (candidate != root && !candidate.startsWith(root + QLatin1Char('/'))) {
        return {};
    }
#endif
    return candidate == root ? QString() : candidate;
}

QJsonObject shareToJson(const MaterialShare& share, const QUrl& origin)
{
    return QJsonObject{
        {QStringLiteral("token"), share.token},
        {QStringLiteral("expiresAt"), isoTime(share.expiresAt)},
        {QStringLiteral("note"), share.note},
        {QStringLiteral("selection"), share.selection.toJson()},
        {QStringLiteral("cancelled"), share.cancelled},
        {QStringLiteral("hasPassword"), share.hasPassword()},
        {QStringLiteral("url"), origin.isValid() && !share.cancelled
                ? QJsonValue(origin.resolved(QUrl(QStringLiteral("/s/%1/").arg(share.token))).toString(QUrl::FullyEncoded))
                : QJsonValue(QJsonValue::Null)},
    };
}

} // namespace

ShareLibraryPort ShareLibraryPort::filesystem(const QString& installationRoot)
{
    QString root = normalizedPath(installationRoot);
    if (QFileInfo(root).fileName().compare(QStringLiteral("materials"), Qt::CaseInsensitive) == 0
        && QDir(root).exists(QStringLiteral("image_library"))) {
        root = QFileInfo(root).absolutePath();
    }
    const QString standard = normalizedPath(QDir(root).filePath(QStringLiteral("materials/image_library")));
    const QString legacy = normalizedPath(QDir(root).filePath(QString::fromUtf8("素材库")));
    const QString libraryRoot = QFileInfo::exists(standard) || !QFileInfo::exists(legacy)
        ? standard : legacy;
    return fromLibraryRoot(libraryRoot);
}

ShareLibraryPort ShareLibraryPort::fromLibraryRoot(const QString& libraryRoot)
{
    const QString root = normalizedPath(libraryRoot);
    QDir().mkpath(root);
    return ShareLibraryPort{
        [root](ShareLibrary* library) { return readLibrary(root, library); },
        [root](const QString& relative) { return resolveLibraryFile(root, relative); },
    };
}

ShareService::ShareService(ShareServiceOptions options, QObject* parent)
    : QObject(parent)
    , options_(std::move(options))
{
    if (options_.dataDirectory.isEmpty()) {
        options_.dataDirectory = QDir::current().filePath(QStringLiteral("shares"));
    }
    if (options_.logDirectory.isEmpty()) {
        options_.logDirectory = QDir(options_.dataDirectory).filePath(QStringLiteral("../logs/shares"));
    }
    if (options_.libraryRoot.isEmpty() && !options_.library.load) {
        options_.libraryRoot = QDir::current().filePath(QStringLiteral("materials/image_library"));
    }
    library_ = options_.library.load ? options_.library : ShareLibraryPort::filesystem(options_.libraryRoot);
    if (options_.library.load) {
        library_ = options_.library;
    }
    if (options_.fixedTime.isValid()) {
        const QDateTime captured = options_.fixedTime;
        options_.clock = [captured] { return captured; };
    }
    if (!options_.protector.protect && !options_.protector.unprotect) {
        QString helper = options_.passwordHelperPath;
        if (helper.isEmpty()) {
            helper = QDir(QCoreApplication::applicationDirPath()).filePath(
                QStringLiteral("share-protector/ChuangJie.Launcher.ShareProtector.exe"));
        }
        options_.protector = ShareSecretProtector::compatibleWithLegacy(helper,
            QDir(normalizedPath(options_.dataDirectory)).filePath(QStringLiteral("keys")));
    }
    store_ = std::make_unique<ShareStore>(options_.dataDirectory, options_.protector, options_.clock);
    maintenance_.setInterval(60'000);
    connect(&maintenance_, &QTimer::timeout, this, [this] {
        QVector<MaterialShare> shares;
        if (ShareError error = store_->list(&shares, nullptr); !error.ok()) {
            reportError(QStringLiteral("读取分享记录失败：%1").arg(error.message));
        }
    });
}

ShareService::~ShareService()
{
    stop();
}

QString ShareService::defaultStaticDirectory() const
{
    const QStringList candidates{
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("share")),
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../../../ChuangJie.Launcher.App/share")),
    };
    for (const QString& candidate : candidates) {
        if (QFileInfo(QDir(candidate).filePath(QStringLiteral("index.html"))).isFile()) {
            return normalizedPath(candidate);
        }
    }
    return {};
}

ShareError ShareService::start()
{
    if (running())
        return {};
    if (!options_.staticDirectory.isEmpty()) {
        options_.staticDirectory = normalizedPath(options_.staticDirectory);
    }
    if (options_.staticDirectory.isEmpty()) {
        options_.staticDirectory = defaultStaticDirectory();
    }
    if (!options_.staticDirectory.isEmpty()
        && !QFileInfo(QDir(options_.staticDirectory).filePath(QStringLiteral("index.html"))).isFile()) {
        options_.staticDirectory.clear();
    }
    if (options_.startHttp) {
        ShareHttpServerOptions serverOptions;
        serverOptions.staticDirectory = options_.staticDirectory;
        serverOptions.logDirectory = options_.logDirectory;
        serverOptions.libraryRoot = options_.libraryRoot;
        serverOptions.primaryOrigin = options_.primaryOrigin;
        serverOptions.relays = options_.publicRelays;
        serverOptions.routes = [this] { return routes(); };
        serverOptions.library = &library_;
        serverOptions.preview = options_.preview;
        serverOptions.clock = options_.clock;
        serverOptions.reportError = [this](const QString& message) { reportError(message); };
        server_ = std::make_unique<ShareHttpServer>(*store_, std::move(serverOptions));
        ShareError error = server_->start();
        if (!error.ok()) {
            lastError_ = error.message;
            server_.reset();
            return error;
        }
    }
    maintenance_.start();
    lastError_.clear();
    return {};
}

void ShareService::stop()
{
    maintenance_.stop();
    if (server_) {
        server_->stop();
        server_.reset();
    }
}

bool ShareService::running() const
{
    return server_ && server_->running();
}

QUrl ShareService::localOrigin() const
{
    return server_ ? server_->origin() : QUrl();
}

QUrl ShareService::publicOrigin() const
{
    if (server_ && server_->running())
        return routes().primary;
    return {};
}

ShareRoutes ShareService::routes() const
{
    if (server_ && server_->running()) {
        return options_.routes ? options_.routes() : ShareRoutes{options_.primaryOrigin, options_.publicRelays};
    }
    return {};
}

ShareStore& ShareService::store()
{
    return *store_;
}

QString ShareService::lastError() const
{
    return lastError_;
}

void ShareService::reportError(const QString& message)
{
    lastError_ = message;
    emit errorReported(message);
}

QJsonObject ShareService::makeState(bool ok, const QString& requestId, const QString& error) const
{
    QJsonObject state;
    state.insert(QStringLiteral("type"), QStringLiteral("shares.result"));
    state.insert(QStringLiteral("requestId"), requestId);
    state.insert(QStringLiteral("ok"), ok);
    if (!ok) {
        state.insert(QStringLiteral("error"), error);
        return state;
    }
    QVector<MaterialShare> shares;
    ShareDefaults defaults;
    if (ShareError loadError = store_->list(&shares, &defaults); !loadError.ok()) {
        state.insert(QStringLiteral("ok"), false);
        state.insert(QStringLiteral("error"), loadError.message);
        return state;
    }
    const QUrl origin = publicOrigin();
    const QUrl linkOrigin = options_.allowLocalUrls && !origin.isValid() ? localOrigin() : origin;
    QJsonArray shareArray;
    for (const MaterialShare& share : shares) {
        shareArray.append(shareToJson(share, linkOrigin));
    }
    state.insert(QStringLiteral("shares"), shareArray);
    state.insert(QStringLiteral("defaults"), QJsonObject{
        {QStringLiteral("selection"), defaults.selection.toJson()},
        {QStringLiteral("duration"), defaults.duration},
        {QStringLiteral("unit"), defaults.unit},
        {QStringLiteral("note"), defaults.note},
        {QStringLiteral("hasPassword"), defaults.protectedPassword.has_value()},
    });
    const bool hasActiveShare = std::any_of(shares.cbegin(), shares.cend(),
        [](const MaterialShare& share) { return !share.cancelled; });
    state.insert(QStringLiteral("localOrigin"), server_ && server_->running()
        ? QJsonValue(localOrigin().toString(QUrl::FullyEncoded)) : QJsonValue(QJsonValue::Null));
    state.insert(QStringLiteral("networkError"),
        origin.isValid() || !hasActiveShare
            ? QJsonValue(QJsonValue::Null)
            : QJsonValue(QStringLiteral("分享公网隧道未连接，当前仅可通过本机地址访问。")));
    return state;
}

ShareResultEvent ShareService::dispatch(const QString& requestId, const QString& action, const QJsonObject& body)
{
    ShareResultEvent event;
    event.requestId = requestId;
    if (requestId.isEmpty() || requestId.size() > 160) {
        event.errorCode = QStringLiteral("invalid_request");
        event.error = QStringLiteral("分享请求标识无效。");
        event.payload = makeState(false, requestId, event.error);
        emit resultReady(event);
        return event;
    }
    ShareError failure;
    if (action == QStringLiteral("list") || action == QStringLiteral("retry")) {
        // list and retry only refresh the current state; the host owns tunnel retries.
    } else if (action == QStringLiteral("create")) {
        const QJsonValue selectionValue = jsonValue(body, QStringLiteral("selection"));
        ShareSelection selection;
        if (!selectionValue.isObject()) {
            failure = ShareError::failure(QStringLiteral("invalid_selection"), QStringLiteral("分享选择无效。"));
        } else if (ShareError parseError = selection.fromJson(selectionValue.toObject(), &selection); !parseError.ok()) {
            failure = parseError;
        } else if (ShareError validationError = selection.validateForRequest(); !validationError.ok()) {
            failure = validationError;
        } else {
            ShareLibrary library;
            ShareSelectionSnapshot selected;
            if (ShareError loadError = library_.load(&library); !loadError.ok()) {
                failure = loadError;
            } else if (ShareError selectionError = selection.apply(library, &selected); !selectionError.ok()) {
                failure = selectionError;
            } else if (!selection.all && selected.materials.isEmpty() && selected.categories.isEmpty()) {
                failure = ShareError::failure(QStringLiteral("empty_selection"),
                    QStringLiteral("请选择要分享的素材或分类。"));
            }
        }
        if (failure.ok()) {
            const QJsonValue durationValue = jsonValue(body, QStringLiteral("duration"));
            const QJsonValue unitValue = jsonValue(body, QStringLiteral("unit"));
            const QString note = jsonString(body, QStringLiteral("note"));
            const QString password = jsonString(body, QStringLiteral("password"));
            const bool reusePassword = jsonValue(body, QStringLiteral("reusePassword")).toBool(false);
            const int duration = durationValue.isDouble() ? durationValue.toInt(0) : 0;
            const QString unit = unitValue.isString() ? unitValue.toString() : QString();
            MaterialShare created;
            failure = store_->create(selection, duration, unit, note, password, reusePassword, &created);
        }
    } else if (action == QStringLiteral("edit")) {
        const QString token = jsonString(body, QStringLiteral("token"));
        const QJsonValue selectionValue = jsonValue(body, QStringLiteral("selection"));
        ShareSelection selection;
        if (!ShareStore::isValidToken(token) || !selectionValue.isObject()) {
            failure = ShareError::failure(QStringLiteral("invalid_request"), QStringLiteral("该分享无法执行此操作。"));
        } else if (ShareError parseError = selection.fromJson(selectionValue.toObject(), &selection); !parseError.ok()) {
            failure = parseError;
        } else if (ShareError validationError = selection.validateForRequest(); !validationError.ok()) {
            failure = validationError;
        } else {
            failure = store_->change(token, action, selection);
        }
    } else if (action == QStringLiteral("cancel") || action == QStringLiteral("delete")
        || action == QStringLiteral("restore")) {
        const QString token = jsonString(body, QStringLiteral("token"));
        if (!ShareStore::isValidToken(token)) {
            failure = ShareError::failure(QStringLiteral("invalid_request"), QStringLiteral("该分享无法执行此操作。"));
        } else {
            failure = store_->change(token, action);
        }
    } else {
        failure = ShareError::failure(QStringLiteral("invalid_operation"), QStringLiteral("未知的分享操作。"));
    }
    if (!failure.ok()) {
        event.ok = false;
        event.errorCode = failure.code;
        event.error = failure.message;
        event.payload = makeState(false, requestId, failure.message);
    } else {
        event.payload = makeState(true, requestId);
        event.ok = event.payload.value(QStringLiteral("ok")).toBool();
        if (!event.ok) {
            event.errorCode = QStringLiteral("store_error");
            event.error = event.payload.value(QStringLiteral("error")).toString();
        }
    }
    emit resultReady(event);
    return event;
}

QJsonObject ShareService::listState() const
{
    return makeState(true, QString());
}

} // namespace cj::sharing
