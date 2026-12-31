#include "business_router_impl.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QSet>
#include <QUrl>

#include <algorithm>

namespace cj::business::route::detail {
namespace {

const QString kTelaReleasesApi = QStringLiteral(
    "https://api.github.com/repos/sfumato-ai/tela/releases?per_page=10");

QString routeJobStatusName(cj::tela::TelaJobStatus status)
{
    switch (status) {
    case cj::tela::TelaJobStatus::Queued: return QStringLiteral("queued");
    case cj::tela::TelaJobStatus::InProgress: return QStringLiteral("in_progress");
    case cj::tela::TelaJobStatus::Completed: return QStringLiteral("completed");
    case cj::tela::TelaJobStatus::Failed: return QStringLiteral("failed");
    case cj::tela::TelaJobStatus::Cancelled: return QStringLiteral("cancelled");
    case cj::tela::TelaJobStatus::Unknown: return QStringLiteral("unknown");
    }
    return QStringLiteral("unknown");
}

QString jobMessage(const cj::tela::TelaJobState& job)
{
    switch (job.status) {
    case cj::tela::TelaJobStatus::Queued: return QStringLiteral("任务排队中");
    case cj::tela::TelaJobStatus::InProgress: return QStringLiteral("Tela 正在生成视频");
    case cj::tela::TelaJobStatus::Completed: return QStringLiteral("视频已写入输出媒体库");
    case cj::tela::TelaJobStatus::Failed:
        return job.error.value_or(QStringLiteral("Tela 视频生成失败。"));
    case cj::tela::TelaJobStatus::Cancelled: return QStringLiteral("Tela 任务已取消");
    case cj::tela::TelaJobStatus::Unknown: return QStringLiteral("Tela 任务状态未知");
    }
    return QString();
}

QJsonObject jobEvent(const DispatchScope& scope, const QString& id,
    const QString& status, double progress, const QString& message)
{
    QJsonObject event = baseEvent(QStringLiteral("tela.job"), scope.requestId);
    event.insert(QStringLiteral("id"), id);
    event.insert(QStringLiteral("status"), status);
    event.insert(QStringLiteral("progress"), progress);
    event.insert(QStringLiteral("message"), message);
    return event;
}

QJsonObject releaseOption(const cj::tela::TelaReleaseAsset& asset)
{
    return QJsonObject{
        {QStringLiteral("version"), asset.version},
        {QStringLiteral("variant"), asset.variant},
        {QStringLiteral("size"), static_cast<double>(asset.size)},
        {QStringLiteral("local"), false},
    };
}

QJsonObject installedOption(const cj::tela::TelaManagedVersion& version)
{
    return QJsonObject{
        {QStringLiteral("version"), version.version},
        {QStringLiteral("variant"), version.variant},
        {QStringLiteral("size"), QJsonValue::Null},
        {QStringLiteral("local"), true},
    };
}

QJsonArray releaseOptions(const TelaRuntime& runtime)
{
    QJsonArray assets;
    QSet<QString> seen;
    for (const cj::tela::TelaManagedVersion& installed : runtime.installed) {
        const QString key = installed.version + QLatin1Char('\n') + installed.variant;
        if (seen.contains(key))
            continue;
        seen.insert(key);
        assets.append(installedOption(installed));
    }
    for (const cj::tela::TelaReleaseAsset& release : runtime.releases) {
        const QString key = release.version + QLatin1Char('\n') + release.variant;
        if (seen.contains(key))
            continue;
        seen.insert(key);
        assets.append(releaseOption(release));
    }
    return assets;
}

QString materialUrl(const QString& relative)
{
    QStringList encoded;
    const QStringList parts = relative.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& part : parts)
        encoded.append(QString::fromLatin1(QUrl::toPercentEncoding(part)));
    return QStringLiteral("https://materials.launcher.local/") + encoded.join(QLatin1Char('/'));
}

QJsonArray libraryAssets(const cj::native::BusinessContext& context)
{
    QJsonArray assets;
    cj::media::MediaLibrary library = context.paths.imageLibraryRoot.trimmed().isEmpty()
        ? cj::media::MediaLibrary(context.paths.installationRoot)
        : cj::media::MediaLibrary(context.paths.installationRoot, context.paths.imageLibraryRoot);
    cj::media::MediaLibraryState state;
    if (!library.load(&state).ok)
        return assets;
    for (const cj::media::MediaItem& item : state.materials) {
        if (!item.cover.has_value() || item.cover->trimmed().isEmpty())
            continue;
        const QString path = library.resolveLibraryPath(*item.cover);
        const QFileInfo info(path);
        if (!info.isFile())
            continue;
        assets.append(QJsonObject{
            {QStringLiteral("id"), item.id},
            {QStringLiteral("name"), item.name},
            {QStringLiteral("kind"), QStringLiteral("image")},
            {QStringLiteral("meta"), QStringLiteral("图片 · %1 KB").arg(info.size() / 1024)},
            {QStringLiteral("cover"), materialUrl(*item.cover)},
            {QStringLiteral("source"), QStringLiteral("library")},
            {QStringLiteral("favoriteOf"), QJsonValue::Null},
        });
    }
    return assets;
}

QJsonArray combinedAssets(const cj::native::BusinessContext& context,
    const cj::tela::TelaService& service, cj::tela::TelaError* error)
{
    QJsonArray assets = libraryAssets(context);
    QJsonArray serviceAssets;
    const cj::tela::TelaError serviceError = service.listAssets(&serviceAssets);
    if (error != nullptr)
        *error = serviceError;
    if (!serviceError.ok)
        return assets;
    for (const QJsonValue& value : serviceAssets)
        assets.append(value);
    return assets;
}

void refreshInstalled(TelaRuntime& runtime)
{
    runtime.installed.clear();
    runtime.updates.listInstalled(&runtime.installed);
}

QJsonObject telaStatusEvent(const DispatchScope& scope, TelaRuntime& runtime,
    const cj::tela::TelaError& statusError, const cj::tela::TelaServerStatus& status,
    bool currentExists, const cj::tela::TelaManagedVersion& current)
{
    QString message;
    if (status.ready)
        message = QStringLiteral("Tela 服务已就绪");
    else if (status.healthy)
        message = QStringLiteral("Tela 服务正在启动");
    else if (currentExists)
        message = QStringLiteral("Tela 已安装，生成时启动");
    else
        message = QStringLiteral("Tela 尚未安装");
    if (!statusError.ok && statusError.code != QStringLiteral("cancelled"))
        message = status.detail.trimmed().isEmpty() ? statusError.message : status.detail;

    QJsonObject event = baseEvent(QStringLiteral("tela.status"), scope.requestId);
    event.insert(QStringLiteral("installed"), currentExists);
    event.insert(QStringLiteral("available"), status.healthy);
    event.insert(QStringLiteral("ready"), status.ready);
    event.insert(QStringLiteral("version"), currentExists ? current.version : QString());
    event.insert(QStringLiteral("variant"), currentExists ? current.variant : QString());
    event.insert(QStringLiteral("message"), message);
    event.insert(QStringLiteral("busy"), scope.impl.telaRenderInFlight.load(std::memory_order_relaxed));
    event.insert(QStringLiteral("assets"), releaseOptions(runtime));
    return event;
}

TelaRuntime& ensureTela(Impl& impl, const cj::native::BusinessContext& context)
{
    const QString root = QDir::cleanPath(context.paths.installationRoot);
    QString modelsRoot = context.paths.modelsRoot;
    if (modelsRoot.trimmed().isEmpty())
        modelsRoot = QDir(root).filePath(QStringLiteral("mods"));
    modelsRoot = QDir::cleanPath(modelsRoot);
    if (!impl.tela || impl.tela->installationRoot != root || impl.tela->modelsRoot != modelsRoot) {
        if (impl.tela) {
            impl.tela->server.stop();
            impl.tela.reset();
        }
        impl.tela = std::make_unique<TelaRuntime>(root, modelsRoot);
    }
    if (!impl.tela->recovered) {
        const cj::tela::TelaError error = impl.tela->service.recoverInterruptedJobs();
        impl.tela->recovered = error.ok;
        if (!error.ok && context.log)
            context.log(QStringLiteral("Tela 恢复中断任务失败：") + error.message);
    }
    return *impl.tela;
}

QJsonObject telaJobView(const cj::tela::TelaModelInfo& model)
{
    QJsonArray capabilities;
    for (const QString& capability : model.capabilities)
        capabilities.append(capability);
    return QJsonObject{
        {QStringLiteral("id"), model.id},
        {QStringLiteral("name"), model.name},
        {QStringLiteral("family"), model.family},
        {QStringLiteral("capabilities"), capabilities},
        {QStringLiteral("isUpscaler"), model.isUpscaler},
    };
}

QJsonObject telaFailureEvent(const DispatchScope& scope, const QString& type,
    const cj::tela::TelaError& error)
{
    QJsonObject event = baseEvent(type, scope.requestId);
    event.insert(QStringLiteral("ok"), false);
    event.insert(QStringLiteral("error"), error.message);
    event.insert(QStringLiteral("code"), error.code);
    if (type == QStringLiteral("tela.assets.result"))
        event.insert(QStringLiteral("assets"), QJsonArray{});
    if (type == QStringLiteral("tela.models.result"))
        event.insert(QStringLiteral("models"), QJsonArray{});
    return event;
}

bool buildRenderRequest(const cj::native::BusinessContext& context,
    cj::tela::TelaService& service, cj::tela::TelaRenderRequest* request,
    cj::tela::TelaError* error)
{
    const QJsonObject& payload = context.request.payload;
    request->mode = stringValue(payload, QStringLiteral("mode"), QStringLiteral("full-reference"));
    request->prompt = stringValue(payload, QStringLiteral("prompt"));
    request->model = stringValue(payload, QStringLiteral("model"));
    request->sampler = stringValue(payload, QStringLiteral("sampler"), QStringLiteral("euler"));
    request->audioMode = stringValue(payload, QStringLiteral("audioMode"), QStringLiteral("generate"));
    if (valueInsensitive(payload, QStringLiteral("durationSeconds")).isDouble())
        request->seconds = valueInsensitive(payload, QStringLiteral("durationSeconds")).toDouble();
    if (valueInsensitive(payload, QStringLiteral("width")).isDouble())
        request->width = intValue(payload, QStringLiteral("width"));
    if (valueInsensitive(payload, QStringLiteral("height")).isDouble())
        request->height = intValue(payload, QStringLiteral("height"));
    if (valueInsensitive(payload, QStringLiteral("stage1Steps")).isDouble())
        request->stageOneSteps = intValue(payload, QStringLiteral("stage1Steps"));
    if (valueInsensitive(payload, QStringLiteral("stage2Steps")).isDouble()) {
        const int steps = intValue(payload, QStringLiteral("stage2Steps"));
        if (steps > 0)
            request->stageTwoSteps = steps;
    }
    const QString upscaler = stringValue(payload, QStringLiteral("latentUpscaler"));
    if (!upscaler.isEmpty())
        request->latentUpscaler = upscaler;

    auto resolve = [&](const QString& id, cj::tela::TelaAssetRole role,
                       cj::tela::TelaAssetReference* reference) -> bool {
        if (id.startsWith(QStringLiteral("media:")) || id.startsWith(QStringLiteral("output:"))) {
            const cj::tela::TelaError resolved = service.resolveAsset(id, role, reference);
            if (!resolved.ok) {
                if (error != nullptr)
                    *error = resolved;
                return false;
            }
            return true;
        }
        // Legacy library image ids: resolve through the active material library.
        cj::media::MediaLibrary library = context.paths.imageLibraryRoot.trimmed().isEmpty()
            ? cj::media::MediaLibrary(context.paths.installationRoot)
            : cj::media::MediaLibrary(context.paths.installationRoot, context.paths.imageLibraryRoot);
        cj::media::MediaLibraryState state;
        const cj::media::MediaError loaded = library.load(&state);
        if (!loaded.ok) {
            if (error != nullptr)
                *error = cj::tela::failure(QStringLiteral("invalid_asset"), loaded.message);
            return false;
        }
        const auto found = std::find_if(state.materials.cbegin(), state.materials.cend(),
            [&](const cj::media::MediaItem& item) { return item.id == id; });
        if (found == state.materials.cend() || !found->cover.has_value()
            || found->cover->trimmed().isEmpty()) {
            if (error != nullptr)
                *error = cj::tela::failure(QStringLiteral("invalid_asset"),
                    QStringLiteral("Tela 参考素材不存在，请刷新素材库后重试。"));
            return false;
        }
        const QString path = library.resolveLibraryPath(*found->cover);
        if (!QFileInfo(path).isFile()) {
            if (error != nullptr)
                *error = cj::tela::failure(QStringLiteral("invalid_asset"),
                    QStringLiteral("Tela 参考图片已移除，请刷新素材库。"));
            return false;
        }
        *reference = cj::tela::TelaAssetReference{
            id, found->name, cj::tela::TelaAssetKind::Image, role, QDir::cleanPath(path)};
        const cj::tela::TelaError validated = cj::tela::TelaRequestPolicy::validateAsset(
            *reference, role, QStringLiteral("asset"));
        if (!validated.ok) {
            if (error != nullptr)
                *error = validated;
            return false;
        }
        return true;
    };

    if (request->mode == QStringLiteral("full-reference")) {
        const QJsonArray ids = valueInsensitive(payload, QStringLiteral("referenceAssetIds")).toArray();
        if (ids.size() > 16) {
            if (error != nullptr)
                *error = cj::tela::failure(QStringLiteral("invalid_request"),
                    QStringLiteral("最多选择 16 个参考素材。"));
            return false;
        }
        QSet<QString> seen;
        for (const QJsonValue& value : ids) {
            if (!value.isString())
                continue;
            const QString id = value.toString();
            if (seen.contains(id))
                continue;
            seen.insert(id);
            cj::tela::TelaAssetReference reference;
            if (!resolve(id, cj::tela::TelaAssetRole::Reference, &reference))
                return false;
            request->references.append(reference);
        }
    }
    if (request->mode == QStringLiteral("first-last-frame")) {
        const QString firstId = stringValue(payload, QStringLiteral("firstFrameId"));
        const QString lastId = stringValue(payload, QStringLiteral("lastFrameId"));
        if (!firstId.isEmpty()) {
            cj::tela::TelaAssetReference reference;
            if (!resolve(firstId, cj::tela::TelaAssetRole::FirstFrame, &reference))
                return false;
            request->firstFrame = reference;
        }
        if (!lastId.isEmpty()) {
            cj::tela::TelaAssetReference reference;
            if (!resolve(lastId, cj::tela::TelaAssetRole::LastFrame, &reference))
                return false;
            request->lastFrame = reference;
        }
    }
    if (request->audioMode == QStringLiteral("forced")) {
        int candidates = 0;
        for (const cj::tela::TelaAssetReference& reference : request->references) {
            if (reference.kind == cj::tela::TelaAssetKind::Audio
                || reference.kind == cj::tela::TelaAssetKind::Video)
                ++candidates;
        }
        if (candidates != 1) {
            if (error != nullptr)
                *error = cj::tela::failure(QStringLiteral("invalid_request"),
                    QStringLiteral("保留参考音频需要选择一个音频文件或一个有声视频。"));
            return false;
        }
    }
    const cj::tela::TelaError validated = cj::tela::TelaRequestPolicy::validate(*request);
    if (!validated.ok) {
        if (error != nullptr)
            *error = validated;
        return false;
    }
    return true;
}

} // namespace

QJsonObject Impl::handleTela(const DispatchScope& scope, const cj::native::BusinessContext& context)
{
    const QString& command = scope.command;
    const QJsonObject& payload = context.request.payload;

    if (command == QStringLiteral("tela.cancel")) {
        const QString requested = stringValue(payload, QStringLiteral("jobId"));
        QString jobId;
        {
            std::lock_guard lock(telaJobMutex);
            if (!activeTelaToken || (!requested.isEmpty() && requested != activeTelaJobId))
                return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("cancelled"), false}};
            activeTelaToken->store(true, std::memory_order_relaxed);
            jobId = activeTelaJobId;
        }
        scope.publishEvent(jobEvent(scope, jobId, QStringLiteral("cancelling"), 0,
            QStringLiteral("正在取消 Tela 任务…")));
        return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("cancelled"), true}};
    }

    if (command == QStringLiteral("tela.installVersion")) {
        if (stringValue(payload, QStringLiteral("version")).isEmpty()
            || stringValue(payload, QStringLiteral("variant")).isEmpty())
            return failure(QStringLiteral("invalid_request"), QStringLiteral("Tela 版本选项无效。"));
    }

    if (command == QStringLiteral("tela.importAsset")) {
        QStringList files = stringListValue(payload, QStringLiteral("files"));
        if (files.isEmpty())
            files = stringListValue(payload, QStringLiteral("paths"));
        if (files.size() < 1 || files.size() > 16) {
            QJsonObject event = baseEvent(QStringLiteral("tela.assets.result"), scope.requestId);
            event.insert(QStringLiteral("ok"), false);
            event.insert(QStringLiteral("error"), QStringLiteral("每次可导入 1 到 16 个 Tela 素材文件。"));
            event.insert(QStringLiteral("assets"), QJsonArray{});
            scope.publishEvent(event);
            return failure(QStringLiteral("invalid_request"), event.value(QStringLiteral("error")).toString());
        }
    }

    if (command == QStringLiteral("tela.favoriteOutput")) {
        const QString name = stringValue(payload, QStringLiteral("name"));
        if (name.isEmpty() || name.size() > 512) {
            const QJsonObject event = telaFailureEvent(scope, QStringLiteral("tela.assets.result"),
                cj::tela::failure(QStringLiteral("invalid_request"),
                    QStringLiteral("要收藏的 Tela 输出文件名无效。")));
            scope.publishEvent(event);
            return failure(QStringLiteral("invalid_request"), event.value(QStringLiteral("error")).toString());
        }
    }

    // The host write lease is acquired on the Native dispatch thread; Qt based
    // work runs on the dedicated Qt worker thread below.
    WriteLease writeLease;
    if (command == QStringLiteral("tela.importAsset")
        || command == QStringLiteral("tela.favoriteOutput")) {
        writeLease = acquireWriteLease(context, false);
        if (!writeLease.held) {
            const QJsonObject event = telaFailureEvent(scope, QStringLiteral("tela.assets.result"),
                cj::tela::failure(QStringLiteral("busy"), writeLease.error));
            scope.publishEvent(event);
            return failure(QStringLiteral("busy"), writeLease.error);
        }
    }

    return qt().invoke([this, &scope, &context, command, payload, &writeLease]() -> QJsonObject {
        TelaRuntime& runtime = ensureTela(*this, context);
        const cj::native::BusinessContext& ctx = context;
        const cj::tela::TelaCancelled cancel = [&scope] { return scope.cancelled(); };

        if (command == QStringLiteral("tela.status")) {
            refreshInstalled(runtime);
            cj::tela::TelaServerStatus status;
            const cj::tela::TelaError statusError = runtime.service.status(cancel, &status);
            if (!statusError.ok) {
                status.healthy = false;
                status.ready = false;
                status.detail = statusError.message;
            }
            cj::tela::TelaManagedVersion current;
            bool exists = false;
            const cj::tela::TelaError currentError = runtime.updates.readCurrent(&current, &exists);
            if (!currentError.ok)
                exists = false;
            if (!runtime.installed.isEmpty() && !exists) {
                current = runtime.installed.first();
                exists = true;
            }
            const QJsonObject event = telaStatusEvent(scope, runtime, statusError, status,
                exists, current);
            scope.publishEvent(event);
            return event;
        }

        if (command == QStringLiteral("tela.models")) {
            QVector<cj::tela::TelaModelInfo> models;
            const cj::tela::TelaError error = runtime.service.listModels(cancel, &models);
            QJsonObject event = baseEvent(QStringLiteral("tela.models.result"), scope.requestId);
            QJsonArray items;
            for (const cj::tela::TelaModelInfo& model : models)
                items.append(telaJobView(model));
            event.insert(QStringLiteral("models"), items);
            event.insert(QStringLiteral("message"), error.ok ? QJsonValue::Null : QJsonValue(error.message));
            event.insert(QStringLiteral("ok"), error.ok);
            if (!error.ok)
                event.insert(QStringLiteral("error"), error.message);
            scope.publishEvent(event);
            return event;
        }

        if (command == QStringLiteral("tela.assets")) {
            cj::tela::TelaError error;
            const QJsonArray assets = combinedAssets(ctx, runtime.service, &error);
            QJsonObject event = baseEvent(QStringLiteral("tela.assets.result"), scope.requestId);
            event.insert(QStringLiteral("assets"), assets);
            event.insert(QStringLiteral("ok"), error.ok);
            if (!error.ok) {
                event.insert(QStringLiteral("error"), error.message);
                event.insert(QStringLiteral("code"), error.code);
            }
            scope.publishEvent(event);
            return event;
        }

        if (command == QStringLiteral("tela.favoriteOutput")) {
            const QString name = stringValue(payload, QStringLiteral("name"));
            if (name.isEmpty() || name.size() > 512)
                return failure(QStringLiteral("invalid_request"),
                    QStringLiteral("要收藏的 Tela 输出文件名无效。"));
            QString libraryPath;
            const cj::tela::TelaError error = runtime.service.favoriteOutput(name, &libraryPath);
            if (!error.ok) {
                const QJsonObject event = telaFailureEvent(scope, QStringLiteral("tela.assets.result"), error);
                scope.publishEvent(event);
                return event;
            }
            cj::tela::TelaError listError;
            const QJsonArray assets = combinedAssets(ctx, runtime.service, &listError);
            QJsonObject event = baseEvent(QStringLiteral("tela.assets.result"), scope.requestId);
            event.insert(QStringLiteral("assets"), assets);
            event.insert(QStringLiteral("favoriteName"), name);
            event.insert(QStringLiteral("ok"), listError.ok);
            scope.publishEvent(event);
            scope.publishEvent(QJsonObject{
                {QStringLiteral("type"), QStringLiteral("toast")},
                {QStringLiteral("requestId"), scope.requestId},
                {QStringLiteral("message"), QStringLiteral("已收藏 Tela 输出视频到素材库")},
            });
            return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("favoriteName"), name}};
        }

        if (command == QStringLiteral("tela.importAsset")) {
            QStringList files = stringListValue(payload, QStringLiteral("files"));
            if (files.isEmpty())
                files = stringListValue(payload, QStringLiteral("paths"));
            QStringList importedIds;
            const cj::tela::TelaError error = runtime.service.importAssets(files, cancel, &importedIds);
            if (!error.ok) {
                const QJsonObject event = telaFailureEvent(scope, QStringLiteral("tela.assets.result"), error);
                scope.publishEvent(event);
                return event;
            }
            cj::tela::TelaError listError;
            const QJsonArray assets = combinedAssets(ctx, runtime.service, &listError);
            QJsonObject event = baseEvent(QStringLiteral("tela.assets.result"), scope.requestId);
            event.insert(QStringLiteral("assets"), assets);
            event.insert(QStringLiteral("importedIds"), QJsonArray::fromStringList(importedIds));
            event.insert(QStringLiteral("ok"), true);
            scope.publishEvent(event);
            return event;
        }

        if (command == QStringLiteral("tela.checkUpdates")) {
            QJsonObject busy = baseEvent(QStringLiteral("tela.update"), scope.requestId);
            busy.insert(QStringLiteral("message"), QStringLiteral("正在检查 Tela 官方版本…"));
            busy.insert(QStringLiteral("busy"), true);
            busy.insert(QStringLiteral("percent"), QJsonValue::Null);
            busy.insert(QStringLiteral("stage"), QString());
            busy.insert(QStringLiteral("assets"), releaseOptions(runtime));
            scope.publishEvent(busy);

            QVector<cj::tela::TelaReleaseAsset> releases;
            const cj::tela::TelaError error = runtime.updates.listReleases(
                QUrl(kTelaReleasesApi), cj::tela::TelaUpdateService::DefaultReleaseLimit,
                cancel, &releases);
            runtime.releases = releases;
            refreshInstalled(runtime);
            QString message;
            if (!error.ok)
                message = QStringLiteral("Tela 版本检查失败：") + error.message;
            else if (releases.isEmpty())
                message = QStringLiteral("没有找到兼容的 Windows x64 发布包");
            else {
                QSet<QString> versions;
                for (const cj::tela::TelaReleaseAsset& release : releases)
                    versions.insert(release.version);
                message = QStringLiteral("找到 %1 个可选版本").arg(versions.size());
            }
            cj::tela::TelaManagedVersion current;
            bool exists = false;
            runtime.updates.readCurrent(&current, &exists);
            QJsonObject done = baseEvent(QStringLiteral("tela.update"), scope.requestId);
            done.insert(QStringLiteral("message"), message);
            done.insert(QStringLiteral("busy"), false);
            done.insert(QStringLiteral("percent"), QJsonValue::Null);
            done.insert(QStringLiteral("stage"), QString());
            done.insert(QStringLiteral("version"), exists ? current.version : QString());
            done.insert(QStringLiteral("variant"), exists ? current.variant : QString());
            done.insert(QStringLiteral("assets"), releaseOptions(runtime));
            done.insert(QStringLiteral("ok"), error.ok);
            if (!error.ok) {
                done.insert(QStringLiteral("error"), error.message);
                done.insert(QStringLiteral("code"), error.code);
            }
            scope.publishEvent(done);
            return done;
        }

        if (command == QStringLiteral("tela.installVersion")) {
            const QString version = stringValue(payload, QStringLiteral("version"));
            const QString variant = stringValue(payload, QStringLiteral("variant"));
            const QString variantText = version + QStringLiteral(" · ") + variant;
            auto updateEvent = [&](bool busyValue, const QString& message,
                                   const QJsonValue& percent, const QString& stage) {
                cj::tela::TelaManagedVersion current;
                bool exists = false;
                runtime.updates.readCurrent(&current, &exists);
                QJsonObject event = baseEvent(QStringLiteral("tela.update"), scope.requestId);
                event.insert(QStringLiteral("message"), message);
                event.insert(QStringLiteral("busy"), busyValue);
                event.insert(QStringLiteral("percent"), percent);
                event.insert(QStringLiteral("stage"), stage);
                event.insert(QStringLiteral("version"), exists ? current.version : QString());
                event.insert(QStringLiteral("variant"), exists ? current.variant : QString());
                event.insert(QStringLiteral("assets"), releaseOptions(runtime));
                return event;
            };
            scope.publishEvent(updateEvent(true, QStringLiteral("正在准备 Tela 版本…"), QJsonValue::Null, QString()));

            refreshInstalled(runtime);
            cj::tela::TelaManagedVersion* local = nullptr;
            for (cj::tela::TelaManagedVersion& item : runtime.installed) {
                if (item.version == version && item.variant == variant) {
                    local = &item;
                    break;
                }
            }
            if (!local && runtime.releases.isEmpty()) {
                QVector<cj::tela::TelaReleaseAsset> releases;
                const cj::tela::TelaError listed = runtime.updates.listReleases(
                    QUrl(kTelaReleasesApi), cj::tela::TelaUpdateService::DefaultReleaseLimit,
                    cancel, &releases);
                if (listed.ok)
                    runtime.releases = releases;
            }
            const cj::tela::TelaReleaseAsset* release = nullptr;
            for (const cj::tela::TelaReleaseAsset& item : runtime.releases) {
                if (item.version == version && item.variant == variant) {
                    release = &item;
                    break;
                }
            }
            if (!local && !release) {
                const QJsonObject event = updateEvent(false,
                    QStringLiteral("未找到所选 Tela 版本，请先检查更新。"), QJsonValue::Null, QString());
                scope.publishEvent(event);
                return failure(QStringLiteral("not_found"), event.value(QStringLiteral("message")).toString());
            }

            runtime.server.stop();
            cj::tela::TelaManagedVersion installed;
            if (!local) {
                const cj::tela::TelaError installError = runtime.updates.install(*release, false,
                    [&](const cj::tela::TelaUpdateProgress& progress) {
                        if (scope.cancelled())
                            return;
                        QJsonObject event = updateEvent(true,
                            QStringLiteral("正在安装 Tela %1：%2").arg(variantText, progress.message),
                            progress.percent.has_value()
                                ? QJsonValue(*progress.percent) : QJsonValue(QJsonValue::Null),
                            progress.stage);
                        scope.publishEvent(event);
                    },
                    cancel, &installed);
                if (!installError.ok) {
                    const QString message = installError.code == QStringLiteral("cancelled")
                        ? QStringLiteral("Tela 安装已取消。")
                        : QStringLiteral("Tela 安装失败：") + installError.message;
                    const QJsonObject event = updateEvent(false, message, QJsonValue::Null, QString());
                    scope.publishEvent(event);
                    return failure(installError.code, message);
                }
            } else {
                installed = *local;
            }
            const cj::tela::TelaError activateError = runtime.updates.activate(installed, cancel);
            if (!activateError.ok) {
                const QString message = QStringLiteral("Tela 版本切换失败：") + activateError.message;
                const QJsonObject event = updateEvent(false, message, QJsonValue::Null, QString());
                scope.publishEvent(event);
                return failure(activateError.code, message);
            }
            refreshInstalled(runtime);
            const QJsonObject done = updateEvent(false,
                QStringLiteral("已启用 Tela ") + variantText, QJsonValue::Null, QString());
            scope.publishEvent(done);

            // Refresh the status snapshot as well so the page sees the active version.
            cj::tela::TelaServerStatus status;
            const cj::tela::TelaError statusError = runtime.service.status(cancel, &status);
            cj::tela::TelaManagedVersion current;
            bool exists = false;
            runtime.updates.readCurrent(&current, &exists);
            if (!statusError.ok) {
                status.healthy = false;
                status.ready = false;
                status.detail = statusError.message;
            }
            const QJsonObject statusEvent = telaStatusEvent(scope, runtime, statusError, status,
                exists, current);
            scope.publishEvent(statusEvent);
            return done;
        }

        if (command == QStringLiteral("tela.render")) {
            {
                std::lock_guard lock(telaJobMutex);
                if (activeTelaToken)
                    return failure(QStringLiteral("busy"), QStringLiteral("已有 Tela 任务正在运行。"));
                activeTelaJobId.clear();
                activeTelaToken = scope.flag;
                telaRenderInFlight.store(true, std::memory_order_relaxed);
            }
            struct RenderGuard final {
                Impl& impl;
                ~RenderGuard()
                {
                    std::lock_guard lock(impl.telaJobMutex);
                    impl.telaRenderInFlight.store(false, std::memory_order_relaxed);
                    impl.activeTelaJobId.clear();
                    impl.activeTelaToken.reset();
                }
            } guard{*this};

            scope.publishEvent(jobEvent(scope, QString(), QStringLiteral("submitting"), 0,
                QStringLiteral("正在准备 Tela 视频任务…")));

            cj::tela::TelaRenderRequest request;
            cj::tela::TelaError requestError;
            if (!buildRenderRequest(ctx, runtime.service, &request, &requestError)) {
                const QJsonObject event = jobEvent(scope, QString(),
                    requestError.code == QStringLiteral("cancelled")
                        ? QStringLiteral("cancelled") : QStringLiteral("failed"),
                    0, requestError.message);
                scope.publishEvent(event);
                return failure(requestError.code, requestError.message);
            }

            bool completedJobEmitted = false;
            QString jobId;
            const cj::tela::TelaRenderCallbacks callbacks{
                [&](const cj::tela::TelaJobState& job) {
                    if (job.id != jobId)
                        jobId = job.id;
                    {
                        std::lock_guard lock(telaJobMutex);
                        activeTelaJobId = job.id;
                    }
                    if (job.status == cj::tela::TelaJobStatus::Completed) {
                        completedJobEmitted = true;
                        return;
                    }
                    if (job.status == cj::tela::TelaJobStatus::Unknown)
                        return;
                    scope.publishEvent(jobEvent(scope, job.id, routeJobStatusName(job.status),
                        job.progress, jobMessage(job)));
                },
                [&](const QString& id, const QByteArray& preview) {
                    if (preview.isEmpty())
                        return;
                    QJsonObject event = baseEvent(QStringLiteral("tela.preview"), scope.requestId);
                    event.insert(QStringLiteral("jobId"), id);
                    event.insert(QStringLiteral("url"),
                        QStringLiteral("data:image/png;base64,")
                            + QString::fromLatin1(preview.toBase64()));
                    scope.publishEvent(event);
                },
            };
            cj::tela::TelaRenderResult renderResult;
            const cj::tela::TelaError renderError = runtime.service.render(
                request, cancel, callbacks, &renderResult);
            if (!renderError.ok) {
                const bool wasCancelled = renderError.code == QStringLiteral("cancelled");
                QString message = wasCancelled
                    ? QStringLiteral("Tela 任务已取消") : renderError.message;
                if (!wasCancelled && renderError.code == QStringLiteral("busy"))
                    message = QStringLiteral("已有 Tela 视频任务正在运行。");
                const QJsonObject event = jobEvent(scope, renderResult.job.id,
                    wasCancelled ? QStringLiteral("cancelled") : QStringLiteral("failed"),
                    renderResult.job.progress, message);
                scope.publishEvent(event);
                return failure(renderError.code, message);
            }

            const QString outputName = renderResult.outputName;
            const QString url = QStringLiteral("https://outputs.launcher.local/output_media/")
                + QString::fromLatin1(QUrl::toPercentEncoding(outputName));
            QJsonObject output = baseEvent(QStringLiteral("tela.output"), scope.requestId);
            output.insert(QStringLiteral("jobId"), renderResult.job.id);
            output.insert(QStringLiteral("name"), outputName);
            output.insert(QStringLiteral("kind"), QStringLiteral("video"));
            output.insert(QStringLiteral("url"), url);
            scope.publishEvent(output);
            const QJsonObject completed = jobEvent(scope, renderResult.job.id,
                QStringLiteral("completed"), 100,
                QStringLiteral("视频已写入输出媒体库"));
            scope.publishEvent(completed);
            QJsonObject response = output;
            response.insert(QStringLiteral("ok"), true);
            response.insert(QStringLiteral("completedJobEmitted"), completedJobEmitted);
            return response;
        }

        const cj::tela::TelaError error = cj::tela::failure(QStringLiteral("unsupported_command"),
            QStringLiteral("未知的 Tela 命令。"));
        return telaFailureEvent(scope, QStringLiteral("tela.status"), error);
    });
}

} // namespace cj::business::route::detail
