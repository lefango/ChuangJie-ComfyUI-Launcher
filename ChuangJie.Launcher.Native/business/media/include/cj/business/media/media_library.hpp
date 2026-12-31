#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <mutex>
#include <optional>

namespace cj::media {

struct MediaError {
    QString code;
    QString message;
    bool ok = true;
};

struct MediaCategory {
    QString id;
    QString name;
    QString parent;
    std::optional<QString> cover;
};

struct MediaItem {
    QString id;
    QString name;
    QString categoryId;
    QString note;
    std::optional<QString> cover;
    QString updatedAt;
    bool favorite = false;
    QStringList tags;
};

struct MediaLibraryState {
    int version = 1;
    qint64 revision = 0;
    bool legacyImported = false;
    QStringList legacyHandledIds;
    QString transactionId;
    QVector<MediaCategory> categories;
    QVector<MediaItem> materials;
    QJsonObject legacyLocalAi;
};

struct MediaSearchQuery {
    QString text;
    QString categoryId;
    bool favoritesOnly = false;
    int offset = 0;
    int limit = 200;
};

struct OutputMediaItem {
    QString relativePath;
    QString name;
    qint64 size = 0;
    QString updatedAt;
    QString url;
    QString kind;
    QString mimeType;
    bool favorite = false;
};

class MediaLibrary final {
public:
    static constexpr qint64 MaxImageBytes = 64LL * 1024 * 1024;
    static constexpr int MaxPreviewBytes = 8 * 1024 * 1024;
    static constexpr const char* ImageHost = "materials.launcher.local";

    explicit MediaLibrary(const QString& installationRoot);
    // Explicit root for installations whose active image library is the
    // legacy 素材库 directory instead of materials/image_library.
    MediaLibrary(const QString& installationRoot, const QString& libraryRoot);

    QString rootPath() const { return rootPath_; }
    QString indexFilePath() const;
    QString resolveLibraryPath(const QString& relativePath) const;

    MediaError load(MediaLibraryState* state);
    MediaError readRaw(MediaLibraryState* state);
    MediaError request(const QString& operation, const QJsonObject& body,
        std::optional<qint64> expectedRevision, QJsonObject* result);
    MediaError importFromLocalFiles(const QStringList& sourcePaths, const QString& categoryId,
        QJsonObject* result);
    MediaError search(const MediaSearchQuery& query, QJsonObject* result);
    MediaError setFavorite(const QString& materialId, bool favorite, QJsonObject* result);
    MediaError preview(const QString& materialId, QByteArray* bytes, QString* mimeType);
    MediaError exportLocal(const QString& materialId, const QString& destinationDirectory,
        QString* exportedPath);

    static MediaError validateName(const QString& name, int limit);
    static MediaError decodeImage(const QString& dataUrl, QByteArray* bytes, QString* extension);

private:
    struct Transaction;
    struct IndexMutation;

    MediaError readState(MediaLibraryState* state);
    MediaError recover();
    MediaError transact(const MediaLibraryState& current, MediaLibraryState next,
        const std::function<MediaError(const QString& transactionDirectory, const QString& stageDirectory,
            const QString& originalDirectory, const std::function<MediaError(const QString&, const QString&)>& moveDirectory)>& apply,
        MediaLibraryState* committed);
    MediaError mutate(const QJsonObject& body, const QString& operation,
        std::optional<qint64> expectedRevision, MediaLibraryState* state, bool* changed);
    MediaError saveCategory(const QJsonObject& body, MediaLibraryState* state);
    MediaError saveCategoryImpl(const QJsonObject& body, const QString& legacyKey, MediaLibraryState* state);
    MediaError saveMaterial(const QJsonObject& body, MediaLibraryState* state);
    MediaError saveMaterialImpl(const QJsonObject& body, const QString& legacyKey, MediaLibraryState* state);
    MediaError deleteCategory(const QString& id, MediaLibraryState* state);
    MediaError deleteMaterial(const QString& id, MediaLibraryState* state);
    MediaError importLegacy(const QJsonObject& body, MediaLibraryState* state);
    MediaError markLegacy(const QString& key, MediaLibraryState* state);
    QString categoryPath(const MediaLibraryState& state, const QString& id) const;
    QString materialPath(const MediaLibraryState& state, const MediaItem& item) const;
    MediaError ensureVacant(const QString& target, const QString& original) const;
    QJsonObject stateToJson(const MediaLibraryState& state, bool publicView) const;
    MediaError stateFromJson(const QJsonObject& object, MediaLibraryState* state) const;
    QString resolveSafe(const QString& relative) const;
    QStringList legacyIds(const MediaLibraryState& state, const QString& key) const;

    QString installationRoot_;
    QString rootPath_;
};

class OutputMedia final {
public:
    static constexpr const char* ImageHost = "outputs.launcher.local";

    explicit OutputMedia(const QString& installationRoot);

    QString rootPath() const { return rootPath_; }
    QString mediaRootPath() const { return mediaRootPath_; }

    MediaError list(QVector<OutputMediaItem>* items, QJsonObject* result);
    MediaError search(const MediaSearchQuery& query, QVector<OutputMediaItem>* items, QJsonObject* result);
    MediaError resolvePath(const QString& relativePath, QString* fullPath) const;
    MediaError readRange(const QString& relativePath, qint64 offset, qint64 length,
        QByteArray* bytes, qint64* totalSize) const;
    MediaError setFavorite(const QString& relativePath, bool favorite, QJsonObject* result);
    MediaError favoriteToLibrary(const QString& relativePath, MediaLibrary& library,
        QJsonObject* result);
    static QString buildUrl(const QString& relativePath, qint64 version = 0);
    static QString mimeType(const QString& extension);
    static bool isVideoExtension(const QString& extension);

private:
    MediaError enumerateRoot(const QString& root, const QString& prefix,
        QVector<OutputMediaItem>* items) const;
    QString resolveSafe(const QString& relative) const;

    QString installationRoot_;
    QString rootPath_;
    QString mediaRootPath_;
    QString favoriteIndexPath_;
};

QJsonObject toJson(const MediaCategory& category, bool publicCoverUrl = false,
    const MediaLibrary* library = nullptr);
QJsonObject toJson(const MediaItem& item, bool publicCoverUrl = false,
    const MediaLibrary* library = nullptr);
QJsonObject toJson(const OutputMediaItem& item);
MediaError failure(const QString& code, const QString& message);

} // namespace cj::media
