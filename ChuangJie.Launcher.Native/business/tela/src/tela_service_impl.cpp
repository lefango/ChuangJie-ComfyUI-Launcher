#include "cj/business/tela/tela_service.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <QTemporaryDir>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace cj::tela {

namespace {

QString nowText()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QString guid8()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-')).left(8);
}

bool sleepInterruptible(std::chrono::milliseconds duration, const TelaCancelled& cancelled)
{
    const auto deadline = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < deadline) {
        if (cancelled && cancelled())
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(50);
    }
    return !(cancelled && cancelled());
}

QJsonObject readSmallObject(const QString& path)
{
    const QFileInfo info(path);
    if (!info.isFile() || info.size() <= 0 || info.size() >= 4096 || !TelaPathPolicy::ensureNoReparse(path).ok)
        return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    return parseError.error == QJsonParseError::NoError && document.isObject()
        ? document.object()
        : QJsonObject{};
}

bool assetFolderName(const QString& name)
{
    static const QRegularExpression guid(QStringLiteral("^[0-9a-fA-F]{32}$"));
    return guid.match(name).hasMatch();
}

QString favoriteName(const QJsonObject& metadata)
{
    return metadata.value(QStringLiteral("FavoriteOf")).toString(
        metadata.value(QStringLiteral("favorite_of")).toString());
}

QJsonObject assetView(const QString& id, const QFileInfo& file, TelaAssetKind kind, const QString& label)
{
    const QString path = file.absoluteFilePath();
    const QJsonObject metadata = readSmallObject(path + QStringLiteral(".tela.json"));
    const QString favorite = favoriteName(metadata);
    QStringList details{favorite.isEmpty() ? label : QStringLiteral("已收藏")};
    const double seconds = metadata.value(QStringLiteral("Seconds")).toDouble();
    const int width = metadata.value(QStringLiteral("Width")).toInt();
    const int height = metadata.value(QStringLiteral("Height")).toInt();
    if (seconds > 0)
        details.append(QString::number(seconds, 'f', 2) + QStringLiteral(" 秒"));
    if (width > 0 && height > 0)
        details.append(QStringLiteral("%1×%2").arg(width).arg(height));
    details.append(QString::number(file.size() / 1024) + QStringLiteral(" KB"));

    QJsonValue cover(QJsonValue::Null);
    QFile thumbnail(path + QStringLiteral(".tela-cover.jpg"));
    if (TelaPathPolicy::ensureNoReparse(thumbnail.fileName()).ok && thumbnail.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = thumbnail.read(32'769);
        if (!bytes.isEmpty() && bytes.size() <= 32'768)
            cover = QStringLiteral("data:image/jpeg;base64,") + QString::fromLatin1(bytes.toBase64());
    }
    return {{QStringLiteral("id"), id}, {QStringLiteral("name"), file.fileName()},
        {QStringLiteral("kind"), assetKindName(kind)}, {QStringLiteral("meta"), details.join(QStringLiteral(" · "))},
        {QStringLiteral("cover"), cover}, {QStringLiteral("source"), QStringLiteral("library")},
        {QStringLiteral("favoriteOf"), favorite.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(favorite)}};
}

void probeAsset(TelaProcessPort& tools, const QProcessEnvironment& environment,
    const QString& path, const TelaCancelled& cancelled)
{
    using namespace Qt::StringLiterals;
    TelaProcessLaunch launch;
    launch.environment = environment;
    launch.workingDirectory = QFileInfo(path).absolutePath();
    launch.executable = u"ffprobe"_s;
    launch.arguments = {u"-v"_s, u"error"_s, u"-protocol_whitelist"_s, u"file,pipe"_s,
        u"-show_entries"_s, u"stream=codec_type,width,height:format=duration"_s, u"-of"_s, u"json"_s, u"-i"_s, path};
    TelaProcessResult result;
    if (!tools.run(launch, std::chrono::seconds(8), cancelled, &result).ok || !result.ok)
        return;

    const QJsonObject probe = QJsonDocument::fromJson(result.standardOutput).object();
    QJsonObject metadata;
    bool validDuration = false;
    const double seconds = probe.value(u"format"_s).toObject().value(u"duration"_s).toString().toDouble(&validDuration);
    if (validDuration && std::isfinite(seconds) && seconds > 0)
        metadata.insert(u"Seconds"_s, seconds);
    for (const QJsonValue& value : probe.value(u"streams"_s).toArray()) {
        const QJsonObject stream = value.toObject();
        if (stream.value(u"codec_type"_s).toString() != u"video"_s)
            continue;
        metadata.insert(u"Width"_s, stream.value(u"width"_s));
        metadata.insert(u"Height"_s, stream.value(u"height"_s));
        break;
    }
    QSaveFile sidecar(path + u".tela.json"_s);
    if (sidecar.open(QIODevice::WriteOnly)) {
        const QByteArray bytes = QJsonDocument(metadata).toJson(QJsonDocument::Compact);
        if (sidecar.write(bytes) == bytes.size())
            sidecar.commit();
    }
    if (metadata.value(u"Width"_s).toInt() <= 0 || assetKindForPath(path) == TelaAssetKind::Audio)
        return;
    launch.executable = u"ffmpeg"_s;
    launch.arguments = {u"-nostdin"_s, u"-v"_s, u"error"_s, u"-protocol_whitelist"_s, u"file,pipe"_s,
        u"-i"_s, path, u"-map"_s, u"0:v:0"_s, u"-frames:v"_s, u"1"_s,
        u"-vf"_s, u"scale=192:192:force_original_aspect_ratio=decrease"_s, u"-n"_s, path + u".tela-cover.jpg"_s};
    tools.run(launch, std::chrono::seconds(8), cancelled, &result);
}

} // namespace

TelaService::TelaService(QString installationRoot, QString modelsRoot,
    TelaUpdateService& updates, TelaServerPort& server, TelaHttpPort& http,
    TelaServiceOptions options)
    : installationRoot_(QFileInfo(installationRoot).absoluteFilePath())
    , modelsRoot_(QFileInfo(modelsRoot).absoluteFilePath())
    , updates_(updates)
    , server_(server)
    , http_(http)
    , options_(options)
    , jobs_(QDir(updates.managedRoot()).filePath(QStringLiteral("jobs.json")))
{
}

TelaService::~TelaService()
{
    server_.stop();
}

TelaError TelaService::status(TelaCancelled cancelled, TelaServerStatus* statusValue) const
{
    if (statusValue == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 状态输出为空。"));
    if (const auto client = server_.client()) {
        TelaServerStatus detected;
        if (auto error = client->checkStatus(std::move(cancelled), &detected); !error.ok)
            return error;
        *statusValue = detected;
        return {};
    }
    *statusValue = server_.status();
    return {};
}

TelaError TelaService::listModels(TelaCancelled cancelled,
    QVector<TelaModelInfo>* models) const
{
    if (models == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 模型输出为空。"));
    if (const auto client = server_.client()) {
        QVector<TelaModelInfo> remote;
        if (auto error = client->listModels(std::move(cancelled), &remote); error.ok) {
            *models = remote;
            return {};
        }
    }
    return TelaModelLibrary::listModels(modelsRoot_, models);
}

TelaError TelaService::managedVersion(TelaManagedVersion* version) const
{
    if (version == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 版本输出为空。"));
    bool exists = false;
    if (auto error = updates_.readCurrent(version, &exists); !error.ok)
        return error;
    if (!exists)
        return failure(QStringLiteral("not_installed"),
            QStringLiteral("请先在 Tela 版本管理中安装 Windows x64 发布包。"));
    if (!QFileInfo(version->executable).isFile())
        return failure(QStringLiteral("not_installed"),
            QStringLiteral("当前 Tela 版本文件缺失，请重新安装。"));
    return {};
}

TelaError TelaService::serverRequest(const TelaManagedVersion& version,
    const QString& checkpointPath, TelaServerRequest* request) const
{
    if (request == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 服务参数输出为空。"));
    const QString tools = QDir(installationRoot_).filePath(QStringLiteral("tools"));
    TelaServerRequest parsed;
    parsed.executable = version.executable;
    parsed.executableDirectory = version.directory;
    parsed.checkpointPath = checkpointPath;
    parsed.modelsRoot = modelsRoot_;
    parsed.workDirectory = QDir(tools).filePath(QStringLiteral("temp/tela"));
    parsed.cacheDirectory = QDir(tools).filePath(QStringLiteral("cache/tela"));
    parsed.environment = managedProcessEnvironment(installationRoot_);
    if (auto error = TelaCodecLibrary::arguments(modelsRoot_,
            &parsed.codecArguments); !error.ok)
        return error;
    if (auto error = TelaPathPolicy::ensureDirectory(parsed.workDirectory); !error.ok)
        return error;
    if (auto error = TelaPathPolicy::ensureDirectory(parsed.cacheDirectory); !error.ok)
        return error;
    *request = parsed;
    return {};
}

TelaError TelaService::render(const TelaRenderRequest& request, TelaCancelled cancelled,
    const TelaRenderCallbacks& callbacks, TelaRenderResult* result)
{
    if (result == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 渲染输出为空。"));
    std::unique_lock renderLock(renderMutex_, std::try_to_lock);
    if (!renderLock.owns_lock())
        return failure(QStringLiteral("busy"), QStringLiteral("已有 Tela 视频任务正在运行。"));
    *result = {};
    if (auto error = TelaRequestPolicy::validate(request); !error.ok)
        return error;
    if (!request.model.has_value() || request.model->trimmed().isEmpty())
        return failure(QStringLiteral("invalid_model"),
            QStringLiteral("请选择创界模型库中的 Tela 视频模型。"));

    QString checkpoint;
    if (auto error = TelaModelLibrary::resolve(modelsRoot_, QString::fromLatin1(
            TelaModelLibrary::DiffusionModels), *request.model, &checkpoint); !error.ok)
        return error;
    TelaManagedVersion version;
    if (auto error = managedVersion(&version); !error.ok)
        return error;
    TelaServerRequest launch;
    if (auto error = serverRequest(version, checkpoint, &launch); !error.ok)
        return error;
    if (cancelled && cancelled())
        return failure(QStringLiteral("cancelled"), QStringLiteral("Tela 视频任务已取消。"));

    std::shared_ptr<TelaClient> client;
    if (auto error = server_.ensureReady(launch, cancelled, &client); !error.ok)
        return error;
    if (!client)
        return failure(QStringLiteral("server_unavailable"),
            QStringLiteral("Tela 服务客户端不可用。"));
    if (auto error = recoverInterruptedJobs(); !error.ok)
        return error;

    TelaJobState job;
    if (auto error = client->submitVideo(request, cancelled, &job); !error.ok)
        return error;
    result->job = job;
    TelaJobRecord record;
    record.job = job;
    record.requestPrompt = request.prompt;
    record.createdAt = QDateTime::currentMSecsSinceEpoch();
    record.updatedAt = record.createdAt;
    if (auto error = updateRecord(record); !error.ok) {
        TelaCancelled noCancel = [] { return false; };
        client->cancelJob(job.id, noCancel);
        return error;
    }
    if (callbacks.job)
        callbacks.job(job);

    auto cancellation = [&](const QString& message) -> TelaError {
        record.job.status = TelaJobStatus::Cancelled;
        record.job.error = message;
        TelaCancelled noCancel = [] { return false; };
        if (auto error = client->cancelJob(job.id, noCancel); !error.ok)
            server_.stop();
        updateRecord(record);
        result->job = record.job;
        if (callbacks.job)
            callbacks.job(record.job);
        return failure(QStringLiteral("cancelled"), message);
    };

    std::optional<int> previewSequence;
    while (job.status == TelaJobStatus::Queued || job.status == TelaJobStatus::InProgress) {
        if (cancelled && cancelled())
            return cancellation(QStringLiteral("Tela 任务已取消。"));
        if (job.previewAvailable && job.previewSequence.has_value()
            && previewSequence != job.previewSequence) {
            previewSequence = job.previewSequence;
            QByteArray preview;
            TelaCancelled noCancel = [] { return false; };
            if (client->downloadPreview(job.id, noCancel, &preview).ok && !preview.isEmpty()
                && preview.size() <= 2 * 1024 * 1024 && callbacks.preview)
                callbacks.preview(job.id, preview);
        }
        if (!sleepInterruptible(options_.pollInterval, cancelled))
            return cancellation(QStringLiteral("Tela 任务已取消。"));

        TelaJobState next;
        if (auto error = client->getJob(job.id, cancelled, &next); !error.ok) {
            record.job.status = TelaJobStatus::Failed;
            record.job.error = error.message;
            updateRecord(record);
            result->job = record.job;
            if (callbacks.job)
                callbacks.job(record.job);
            return error;
        }
        job = next;
        record.job = job;
        if (auto error = updateRecord(record); !error.ok)
            return error;
        result->job = job;
        if (callbacks.job)
            callbacks.job(job);
    }

    if (job.status == TelaJobStatus::Cancelled)
        return cancellation(QStringLiteral("Tela 任务已取消。"));
    if (job.status != TelaJobStatus::Completed) {
        record.job.status = TelaJobStatus::Failed;
        if (!record.job.error.has_value())
            record.job.error = QStringLiteral("Tela 视频生成失败。");
        updateRecord(record);
        result->job = record.job;
        if (callbacks.job)
            callbacks.job(record.job);
        return failure(QStringLiteral("job_failed"),
            record.job.error.value_or(QStringLiteral("Tela 视频生成失败。")));
    }

    if (auto error = saveOutput(client, job.id, request.prompt, result, cancelled); !error.ok) {
        record.job.status = TelaJobStatus::Failed;
        record.job.error = error.message;
        updateRecord(record);
        result->job = record.job;
        if (callbacks.job)
            callbacks.job(record.job);
        return error;
    }
    record.job = result->job;
    record.outputName = result->outputName;
    record.outputPath = result->outputPath;
    if (auto error = updateRecord(record); !error.ok)
        return error;
    if (auto error = writeOutputMetadata(result->outputPath, record); !error.ok)
        return error;
    if (callbacks.job)
        callbacks.job(result->job);
    return {};
}

TelaError TelaService::saveOutput(const std::shared_ptr<TelaClient>& client,
    const QString& jobId, const QString& prompt, TelaRenderResult* result,
    TelaCancelled cancelled)
{
    const QString root = outputRoot();
    if (auto error = TelaPathPolicy::ensureDirectory(root); !error.ok)
        return error;
    const QString name = QStringLiteral("tela_%1_%2.mp4")
                             .arg(QDateTime::currentDateTime().toString(
                                      QStringLiteral("yyyyMMdd_HHmmss")),
                                 guid8());
    const QString destination = QDir(root).filePath(name);
    const QString temporary = destination + QStringLiteral(".part");
    if (auto error = client->downloadVideo(jobId, temporary, options_.maxOutputBytes,
            cancelled); !error.ok) {
        QFile::remove(temporary);
        return error;
    }
    const QFileInfo part(temporary);
    if (!part.isFile() || part.size() <= 0 || part.size() > options_.maxOutputBytes) {
        QFile::remove(temporary);
        return failure(QStringLiteral("invalid_output"),
            QStringLiteral("Tela 输出视频为空或超出允许大小。"));
    }
    if (!QFile::rename(temporary, destination)) {
        QFile::remove(temporary);
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法把 Tela 输出视频写入输出媒体库。"));
    }
    TelaJobRecord metadata;
    metadata.job = result->job;
    metadata.requestPrompt = prompt;
    metadata.outputName = name;
    metadata.outputPath = destination;
    if (auto error = writeOutputMetadata(destination, metadata); !error.ok) {
        QFile::remove(destination);
        return error;
    }
    result->outputName = name;
    result->outputPath = destination;
    return {};
}

TelaError TelaService::writeOutputMetadata(const QString& path,
    const TelaJobRecord& record) const
{
    QJsonObject object;
    object.insert(QStringLiteral("job_id"), record.job.id);
    if (!record.requestPrompt.isEmpty())
        object.insert(QStringLiteral("prompt"), record.requestPrompt);
    object.insert(QStringLiteral("created_at"), nowText());
    QSaveFile file(path + QStringLiteral(".tela.json"));
    if (!file.open(QIODevice::WriteOnly))
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法写入 Tela 输出元数据。"));
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size() || !file.commit())
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法提交 Tela 输出元数据。"));
    return {};
}

TelaError TelaService::updateRecord(const TelaJobRecord& record) const
{
    return jobs_.upsert(record);
}

TelaError TelaService::cancelJob(const QString& id, TelaCancelled cancelled)
{
    const auto client = server_.client();
    if (!client)
        return failure(QStringLiteral("server_unavailable"),
            QStringLiteral("Tela 服务尚未启动。"));
    return client->cancelJob(id, std::move(cancelled));
}

TelaError TelaService::loadHistory(QVector<TelaJobRecord>* records) const
{
    return jobs_.load(records);
}

TelaError TelaService::recoverInterruptedJobs()
{
    return jobs_.recoverInterrupted(QStringLiteral("应用重启后任务已中断。"));
}

QString TelaService::outputRoot() const
{
    return QDir(installationRoot_).filePath(QStringLiteral("materials/output_media"));
}

QString TelaService::mediaLibraryRoot() const
{
    return QDir(installationRoot_).filePath(QStringLiteral("materials/media_library"));
}

QString TelaService::safeOutputPath(const QString& name) const
{
    return QDir(outputRoot()).filePath(name);
}

QString TelaService::outputPath(const QString& name) const
{
    if (!TelaPathPolicy::validateOutputName(name).ok)
        return {};
    return safeOutputPath(name);
}

TelaError TelaService::listAssets(QJsonArray* assets) const
{
    if (assets == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 素材列表输出为空。"));
    for (const QString& root : {mediaLibraryRoot(), outputRoot()}) {
        if (auto error = TelaPathPolicy::ensureNoReparse(root); !error.ok)
            return error;
    }
    QJsonArray items;
    const QDir library(mediaLibraryRoot());
    for (const QFileInfo& folder : library.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (!assetFolderName(folder.fileName()) || !TelaPathPolicy::ensureNoReparse(folder.absoluteFilePath()).ok)
            continue;
        for (const QFileInfo& file : QDir(folder.absoluteFilePath()).entryInfoList(QDir::Files, QDir::Name)) {
            const QString name = file.fileName();
            const auto kind = assetKindForPath(name);
            if (kind && !name.endsWith(QStringLiteral(".tela-cover.jpg"), Qt::CaseInsensitive)
                && TelaPathPolicy::ensureNoReparse(file.absoluteFilePath()).ok) {
                items.append(assetView(QStringLiteral("media:") + folder.fileName() + QLatin1Char('/') + name,
                    file, *kind, QStringLiteral("本地媒体")));
            }
        }
    }
    for (const QFileInfo& file : QDir(outputRoot()).entryInfoList(QDir::Files, QDir::Time)) {
        if (TelaPathPolicy::validateOutputName(file.fileName()).ok
            && TelaPathPolicy::ensureNoReparse(file.absoluteFilePath()).ok) {
            items.append(assetView(QStringLiteral("output:") + file.fileName(), file,
                TelaAssetKind::Video, QStringLiteral("输出视频")));
        }
    }
    *assets = std::move(items);
    return {};
}

TelaError TelaService::importAssets(const QStringList& localPaths, TelaCancelled cancelled, QStringList* importedIds) const
{
    if (importedIds == nullptr || localPaths.isEmpty() || localPaths.size() > 16)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("每次可导入 1 到 16 个 Tela 素材文件。"));
    importedIds->clear();
    QList<QFileInfo> sources;
    QSet<QString> seen;
    constexpr qint64 fileLimit = TelaRequestPolicy::MaxAssetBytes;
    qint64 total = 0;
    for (const QString& path : localPaths) {
        const QFileInfo file(path);
        if (!assetKindForPath(file.fileName())
            || file.fileName().endsWith(QStringLiteral(".tela-cover.jpg"), Qt::CaseInsensitive))
            return failure(QStringLiteral("invalid_asset"), QStringLiteral("Tela 素材类型不受支持。"));
        QString source;
        if (auto error = TelaPathPolicy::validateAbsoluteFile(path, {file.suffix().toLower()}, fileLimit, &source); !error.ok)
            return error;
        const QString key = source.toCaseFolded();
        if (seen.contains(key))
            continue;
        seen.insert(key);
        const QFileInfo inspected(source);
        total += inspected.size();
        sources.append(inspected);
    }
    if (total > 2 * fileLimit)
        return failure(QStringLiteral("invalid_asset"), QStringLiteral("一次最多导入 2 GB 的 Tela 素材。"));
    const QString root = mediaLibraryRoot();
    if (auto error = TelaPathPolicy::ensureDirectory(root); !error.ok)
        return error;

    for (const QFileInfo& source : sources) {
        if (cancelled && cancelled())
            return failure(QStringLiteral("cancelled"), QStringLiteral("素材导入已取消。"));
        if (auto error = TelaPathPolicy::ensureNoReparse(source.absoluteFilePath()); !error.ok)
            return error;
        const QString folder = QUuid::createUuid().toString(QUuid::Id128);
        QTemporaryDir staging(QDir(root).filePath(QStringLiteral(".import-XXXXXX")));
        if (!staging.isValid())
            return failure(QStringLiteral("io_error"), QStringLiteral("无法创建 Tela 素材暂存目录。"));
        const QString staged = staging.filePath(source.fileName());
        QFile input(source.absoluteFilePath());
        QFile output(staged);
        const qint64 size = source.size();
        if (!input.open(QIODevice::ReadOnly) || input.size() != size
            || !output.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return failure(QStringLiteral("io_error"), QStringLiteral("无法打开 Tela 素材进行复制。"));
        for (qint64 copied = 0; copied < size;) {
            if (cancelled && cancelled())
                return failure(QStringLiteral("cancelled"), QStringLiteral("素材导入已取消。"));
            const QByteArray block = input.read(std::min<qint64>(size - copied, 64 * 1024));
            if (block.isEmpty() || output.write(block) != block.size())
                return failure(QStringLiteral("io_error"), QStringLiteral("无法完整复制 Tela 素材。"));
            copied += block.size();
        }
        if (input.size() != size || !output.flush())
            return failure(QStringLiteral("io_error"), QStringLiteral("Tela 素材复制未完成。"));
        output.close();
        if (options_.mediaTools)
            probeAsset(*options_.mediaTools, managedProcessEnvironment(installationRoot_), staged, cancelled);
        if (cancelled && cancelled())
            return failure(QStringLiteral("cancelled"), QStringLiteral("素材导入已取消。"));
        if (!QDir().rename(staging.path(), QDir(root).filePath(folder)))
            return failure(QStringLiteral("io_error"), QStringLiteral("无法提交 Tela 素材。"));
        staging.setAutoRemove(false);
        importedIds->append(QStringLiteral("media:") + folder + QLatin1Char('/') + source.fileName());
    }
    return {};
}

TelaError TelaService::resolveAsset(const QString& id, TelaAssetRole role, TelaAssetReference* asset) const
{
    if (asset == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 素材输出为空。"));
    QString path;
    if (id.startsWith(QStringLiteral("media:"))) {
        const QStringList parts = id.mid(6).split(QLatin1Char('/'));
        if (parts.size() == 2 && assetFolderName(parts.first()) && !parts.last().contains(QLatin1Char('\\'))
            && !parts.last().contains(QLatin1Char(':')) && !parts.last().endsWith(QStringLiteral(".tela-cover.jpg"), Qt::CaseInsensitive))
            path = QDir(mediaLibraryRoot()).filePath(parts.join(QLatin1Char('/')));
    } else if (id.startsWith(QStringLiteral("output:"))) {
        path = outputPath(id.mid(7));
    }
    const auto kind = assetKindForPath(path);
    if (!kind)
        return failure(QStringLiteral("invalid_asset"), QStringLiteral("Tela 素材标识无效。"));
    TelaAssetReference resolved{id, QFileInfo(path).fileName(), *kind, role, path};
    if (auto error = TelaRequestPolicy::validateAsset(resolved, role, QStringLiteral("asset")); !error.ok)
        return error;
    *asset = std::move(resolved);
    return {};
}

TelaError TelaService::favoriteOutput(const QString& name, QString* libraryPath)
{
    if (libraryPath == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 收藏输出为空。"));
    if (auto error = TelaPathPolicy::validateOutputName(name); !error.ok)
        return error;
    QString source;
    if (auto error = TelaPathPolicy::validateAbsoluteFile(safeOutputPath(name),
            {QStringLiteral("mp4")}, 1024LL * 1024 * 1024, &source); !error.ok)
        return error;
    const QFileInfo sourceInfo(source);
    const QString root = mediaLibraryRoot();
    if (auto error = TelaPathPolicy::ensureDirectory(root); !error.ok)
        return error;
    QLockFile lock(QDir(root).filePath(QStringLiteral(".tela-favorite.lock")));
    lock.setStaleLockTime(10'000);
    if (!lock.tryLock(0))
        return failure(QStringLiteral("favorite_busy"),
            QStringLiteral("另一项 Tela 输出收藏正在进行。"));

    const QFileInfoList folders = QDir(root).entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo& folder : folders) {
        if (!assetFolderName(folder.fileName())
            || TelaPathPolicy::ensureNoReparse(folder.absoluteFilePath()).ok == false)
            continue;
        const QString existing = QDir(folder.absoluteFilePath()).filePath(name);
        if (!QFileInfo(existing).isFile() || !TelaPathPolicy::ensureNoReparse(existing).ok)
            continue;
        const QJsonObject metadata = readSmallObject(existing + QStringLiteral(".tela.json"));
        if (favoriteName(metadata).compare(name, Qt::CaseInsensitive) == 0) {
            *libraryPath = existing;
            return {};
        }
    }

    const QString folderId = guid8() + guid8() + guid8() + guid8();
    const QString staging = QDir(root).filePath(QStringLiteral(".favorite-") + folderId);
    const QString destinationDirectory = QDir(root).filePath(folderId);
    if (auto error = TelaPathPolicy::ensureDirectory(staging); !error.ok)
        return error;
    const QString staged = QDir(staging).filePath(name);
    bool copied = false;
    {
        QFile input(source);
        QFile output(staged);
        if (!input.open(QIODevice::ReadOnly) || !output.open(
                QIODevice::WriteOnly | QIODevice::NewOnly)) {
            QDir(staging).removeRecursively();
            return failure(QStringLiteral("io_error"),
                QStringLiteral("无法复制 Tela 收藏视频。"));
        }
        qint64 copiedBytes = 0;
        while (true) {
            const QByteArray chunk = input.read(64 * 1024);
            if (chunk.isEmpty())
                break;
            if (output.write(chunk) != chunk.size()) {
                QDir(staging).removeRecursively();
                return failure(QStringLiteral("io_error"),
                    QStringLiteral("无法完整复制 Tela 收藏视频。"));
            }
            copiedBytes += chunk.size();
        }
        if (copiedBytes != sourceInfo.size() || output.size() != sourceInfo.size()) {
            QDir(staging).removeRecursively();
            return failure(QStringLiteral("io_error"),
                QStringLiteral("Tela 收藏期间源视频发生变化。"));
        }
        copied = true;
    }
    if (!copied) {
        QDir(staging).removeRecursively();
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法复制 Tela 收藏视频。"));
    }

    if (options_.mediaTools)
        probeAsset(*options_.mediaTools, managedProcessEnvironment(installationRoot_), staged, {});
    QJsonObject sidecar = readSmallObject(staged + QStringLiteral(".tela.json"));
    if (sidecar.isEmpty())
        sidecar = readSmallObject(source + QStringLiteral(".tela.json"));
    sidecar.insert(QStringLiteral("FavoriteOf"), name);
    sidecar.insert(QStringLiteral("source"), QStringLiteral("tela"));
    sidecar.insert(QStringLiteral("copied_at"), nowText());
    QSaveFile metadata(staged + QStringLiteral(".tela.json"));
    if (!metadata.open(QIODevice::WriteOnly)) {
        QDir(staging).removeRecursively();
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法写入 Tela 收藏元数据。"));
    }
    const QByteArray bytes = QJsonDocument(sidecar).toJson(QJsonDocument::Compact);
    if (metadata.write(bytes) != bytes.size() || !metadata.commit()) {
        QDir(staging).removeRecursively();
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法提交 Tela 收藏元数据。"));
    }
    if (!QDir().rename(staging, destinationDirectory)) {
        QDir(staging).removeRecursively();
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法把 Tela 收藏视频移入素材库。"));
    }
    *libraryPath = QDir(destinationDirectory).filePath(name);
    return {};
}

QJsonObject TelaService::jobView(const TelaJobRecord& record)
{
    return jobRecordToJson(record);
}

} // namespace cj::tela
