#include "cj/business/tela/tela_service.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>

#include <algorithm>
#include <cmath>

#if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <Windows.h>
#endif

namespace cj::tela {

namespace {

QString normalizedPath(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool pathPrefixMatches(const QString& root, const QString& candidate)
{
    if (candidate.compare(root, Qt::CaseInsensitive) == 0)
        return true;
    const QString prefix = root.endsWith('/') ? root : root + '/';
    return candidate.startsWith(prefix, Qt::CaseInsensitive);
}

bool hasReparsePoint(const QString& path)
{
#if defined(_WIN32)
    const DWORD attributes = GetFileAttributesW(
        reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    return attributes != INVALID_FILE_ATTRIBUTES
        && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return QFileInfo(path).isSymLink();
#endif
}

bool supportedFolder(const QString& folder)
{
    return folder.compare(TelaModelLibrary::DiffusionModels, Qt::CaseInsensitive) == 0
        || folder.compare(TelaModelLibrary::LatentUpscalers, Qt::CaseInsensitive) == 0
        || folder.compare(TelaModelLibrary::TextEncoders, Qt::CaseInsensitive) == 0
        || folder.compare(TelaModelLibrary::Vae, Qt::CaseInsensitive) == 0;
}

bool containsControl(const QString& value)
{
    return std::any_of(value.cbegin(), value.cend(), [](QChar ch) {
        return ch.category() == QChar::Other_Control;
    });
}

QString baseName(const QString& path)
{
    return QFileInfo(path).fileName();
}

} // namespace

TelaError failure(const QString& code, const QString& message)
{
    return TelaError{code, message, false};
}

QString assetKindName(TelaAssetKind kind)
{
    switch (kind) {
    case TelaAssetKind::Image:
        return QStringLiteral("image");
    case TelaAssetKind::Video:
        return QStringLiteral("video");
    case TelaAssetKind::Audio:
        return QStringLiteral("audio");
    }
    return QStringLiteral("unknown");
}

QString jobStatusName(TelaJobStatus status)
{
    switch (status) {
    case TelaJobStatus::Queued:
        return QStringLiteral("queued");
    case TelaJobStatus::InProgress:
        return QStringLiteral("in_progress");
    case TelaJobStatus::Completed:
        return QStringLiteral("completed");
    case TelaJobStatus::Failed:
        return QStringLiteral("failed");
    case TelaJobStatus::Cancelled:
        return QStringLiteral("cancelled");
    case TelaJobStatus::Unknown:
        return QStringLiteral("unknown");
    }
    return QStringLiteral("unknown");
}

std::optional<TelaAssetKind> assetKindForPath(const QString& path)
{
    const QString extension = QFileInfo(path).suffix().toLower();
    if (QStringList{QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
            QStringLiteral("webp"), QStringLiteral("gif"), QStringLiteral("bmp"),
            QStringLiteral("avif")}
            .contains(extension))
        return TelaAssetKind::Image;
    if (QStringList{QStringLiteral("mp4"), QStringLiteral("webm"), QStringLiteral("mov")}
            .contains(extension))
        return TelaAssetKind::Video;
    if (QStringList{QStringLiteral("wav"), QStringLiteral("mp3"), QStringLiteral("m4a"),
            QStringLiteral("flac")}
            .contains(extension))
        return TelaAssetKind::Audio;
    return std::nullopt;
}

TelaError TelaPathPolicy::isWithin(const QString& root, const QString& path)
{
    const QString fullRoot = normalizedPath(root);
    const QString candidate = normalizedPath(path);
    if (!pathPrefixMatches(fullRoot, candidate))
        return failure(QStringLiteral("path_outside_root"),
            QStringLiteral("Tela 路径超出允许的目录。"));
    return {};
}

TelaError TelaPathPolicy::ensureNoReparse(const QString& path)
{
    QString current = normalizedPath(path);
    while (!current.isEmpty()) {
        if (QFileInfo::exists(current) && hasReparsePoint(current))
            return failure(QStringLiteral("path_reparse"),
                QStringLiteral("Tela 路径包含符号链接或重解析点。"));
        const QString parent = QFileInfo(current).absolutePath();
        if (parent == current)
            break;
        current = parent;
    }
    return {};
}

TelaError TelaPathPolicy::ensureDirectory(const QString& path, QString* normalized)
{
    if (path.trimmed().isEmpty())
        return failure(QStringLiteral("invalid_path"), QStringLiteral("Tela 目录路径为空。"));
    const QString full = normalizedPath(path);
    if (QFileInfo::exists(full) && !QFileInfo(full).isDir())
        return failure(QStringLiteral("path_conflict"),
            QStringLiteral("Tela 目录路径被文件占用。"));
    if (auto error = ensureNoReparse(full); !error.ok)
        return error;
    if (!QDir().mkpath(full))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法创建 Tela 目录：") + full);
    if (normalized != nullptr)
        *normalized = full;
    return {};
}

TelaError TelaPathPolicy::validateAbsoluteFile(const QString& path,
    const QStringList& extensions, qint64 maxBytes, QString* normalized)
{
    if (path.trimmed().isEmpty() || !QDir::isAbsolutePath(path))
        return failure(QStringLiteral("invalid_path"), QStringLiteral("Tela 文件路径必须是绝对路径。"));
    if (containsControl(path))
        return failure(QStringLiteral("invalid_path"), QStringLiteral("Tela 文件路径包含控制字符。"));
    const QString full = normalizedPath(path);
    const QFileInfo info(full);
    if (!info.exists() || !info.isFile())
        return failure(QStringLiteral("file_missing"), QStringLiteral("Tela 文件不存在：") + full);
    if (maxBytes > 0 && (info.size() <= 0 || info.size() > maxBytes))
        return failure(QStringLiteral("file_size"),
            QStringLiteral("Tela 文件必须非空且不超过允许大小。"));
    if (!extensions.isEmpty() && !extensions.contains(info.suffix(), Qt::CaseInsensitive))
        return failure(QStringLiteral("unsupported_media"),
            QStringLiteral("Tela 素材类型不受支持。"));
    if (auto error = ensureNoReparse(full); !error.ok)
        return error;
    if (normalized != nullptr)
        *normalized = full;
    return {};
}

TelaError TelaPathPolicy::validateOutputName(const QString& name)
{
    if (name.trimmed().isEmpty() || name != QFileInfo(name).fileName())
        return failure(QStringLiteral("invalid_name"), QStringLiteral("Tela 输出文件名无效。"));
    if (name.size() > 255 || !name.endsWith(QStringLiteral(".mp4"), Qt::CaseInsensitive))
        return failure(QStringLiteral("invalid_name"), QStringLiteral("Tela 输出文件名无效。"));
    if (containsControl(name) || name.contains(QLatin1Char(':'))
        || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')))
        return failure(QStringLiteral("invalid_name"), QStringLiteral("Tela 输出文件名无效。"));
    for (const QChar ch : QStringLiteral("<>\"/\\|?*")) {
        if (name.contains(ch))
            return failure(QStringLiteral("invalid_name"), QStringLiteral("Tela 输出文件名无效。"));
    }
    return {};
}

TelaError TelaRequestPolicy::validateModelId(const QString& id, const QString& field)
{
    if (id.isEmpty())
        return {};
    if (id == QStringLiteral(".") || id == QStringLiteral("..") || id.contains(QLatin1Char('/'))
        || id.contains(QLatin1Char('\\')) || id.contains(QLatin1Char(':'))
        || containsControl(id))
        return failure(QStringLiteral("invalid_model"),
            QStringLiteral("Tela %1 必须使用模型库中的文件名。").arg(field));
    if (QFileInfo(id).fileName() != id)
        return failure(QStringLiteral("invalid_model"),
            QStringLiteral("Tela %1 必须使用模型库中的文件名。").arg(field));
    return {};
}

TelaError TelaRequestPolicy::validateAsset(const std::optional<TelaAssetReference>& asset,
    TelaAssetRole allowedRole, const QString& field)
{
    if (!asset.has_value())
        return {};
    if (asset->id.trimmed().isEmpty() || asset->path.trimmed().isEmpty())
        return failure(QStringLiteral("invalid_asset"),
            QStringLiteral("Tela %1 缺少稳定 ID 或路径。").arg(field));
    if (asset->role != allowedRole)
        return failure(QStringLiteral("invalid_asset"),
            QStringLiteral("Tela %1 的素材角色与插槽不匹配。").arg(field));
    if (allowedRole != TelaAssetRole::Reference && asset->kind != TelaAssetKind::Image)
        return failure(QStringLiteral("invalid_asset"),
            QStringLiteral("Tela 首尾帧需要图片素材。"));
    if (!QDir::isAbsolutePath(asset->path))
        return failure(QStringLiteral("invalid_asset"),
            QStringLiteral("Tela %1 路径必须是绝对路径。").arg(field));
    if (containsControl(asset->path))
        return failure(QStringLiteral("invalid_asset"),
            QStringLiteral("Tela %1 路径包含控制字符。").arg(field));
    if (const auto actual = assetKindForPath(asset->path); actual.has_value() && *actual != asset->kind) {
        return failure(QStringLiteral("invalid_asset"),
            QStringLiteral("Tela %1 的素材类型与文件扩展名不一致。").arg(field));
    }
    if (auto error = TelaPathPolicy::ensureNoReparse(asset->path); !error.ok)
        return error;
    return {};
}

TelaError TelaRequestPolicy::validate(const TelaRenderRequest& request)
{
    if (request.prompt.trimmed().isEmpty())
        return failure(QStringLiteral("invalid_prompt"), QStringLiteral("Tela 提示词不能为空。"));
    if (request.prompt.size() > MaxPromptLength)
        return failure(QStringLiteral("invalid_prompt"),
            QStringLiteral("Tela 提示词最多 20,000 字符。"));
    if (request.mode != QStringLiteral("full-reference")
        && request.mode != QStringLiteral("text-to-video")
        && request.mode != QStringLiteral("first-last-frame")) {
        return failure(QStringLiteral("invalid_mode"), QStringLiteral("Tela 视频模式无效。"));
    }
    if (request.audioMode != QStringLiteral("forced")
        && request.audioMode != QStringLiteral("generate")
        && request.audioMode != QStringLiteral("none")
        && request.audioMode != QStringLiteral("path")) {
        return failure(QStringLiteral("invalid_audio"), QStringLiteral("Tela 音频模式无效。"));
    }
    if (request.audioMode == QStringLiteral("path")
        && (!request.audioPath.has_value() || request.audioPath->trimmed().isEmpty())) {
        return failure(QStringLiteral("invalid_audio"),
            QStringLiteral("音频路径模式必须提供参考音频。"));
    }
    if (request.audioPath.has_value() && !request.audioPath->isEmpty()) {
        if (!QDir::isAbsolutePath(*request.audioPath))
            return failure(QStringLiteral("invalid_audio"),
                QStringLiteral("参考音频路径必须是绝对路径。"));
        if (containsControl(*request.audioPath))
            return failure(QStringLiteral("invalid_audio"),
                QStringLiteral("参考音频路径包含控制字符。"));
        if (auto error = TelaPathPolicy::ensureNoReparse(*request.audioPath); !error.ok)
            return error;
    }
    if (request.seconds.has_value()
        && (!std::isfinite(*request.seconds) || *request.seconds <= 0
            || *request.seconds > 3600)) {
        return failure(QStringLiteral("invalid_duration"),
            QStringLiteral("Tela 视频时长必须大于 0 且不超过 3600 秒。"));
    }
    if (request.frames.has_value() && (*request.frames <= 0 || *request.frames > 100'000))
        return failure(QStringLiteral("invalid_frames"),
            QStringLiteral("Tela 视频帧数必须大于 0 且不超过 100,000。"));
    if (request.seconds.has_value() && request.frames.has_value())
        return failure(QStringLiteral("invalid_duration"),
            QStringLiteral("Tela 时长和帧数只能选择一个。"));

    if (request.width.has_value() != request.height.has_value())
        return failure(QStringLiteral("invalid_size"),
            QStringLiteral("Tela 宽度和高度必须同时填写。"));
    if (request.width.has_value()) {
        if (*request.width <= 0 || *request.height <= 0)
            return failure(QStringLiteral("invalid_size"),
                QStringLiteral("Tela 宽度和高度必须大于 0。"));
        if (*request.width % 32 != 0 || *request.height % 32 != 0)
            return failure(QStringLiteral("invalid_size"),
                QStringLiteral("Tela 分辨率的宽和高都必须是 32 的倍数。"));
    }
    if (request.stageOneSteps.has_value()
        && (*request.stageOneSteps <= 0 || *request.stageOneSteps > 100'000))
        return failure(QStringLiteral("invalid_steps"),
            QStringLiteral("Tela 一采步数必须在 1 到 100,000 之间。"));
    if (request.stageTwoSteps.has_value()
        && (*request.stageTwoSteps <= 0 || *request.stageTwoSteps > 100'000))
        return failure(QStringLiteral("invalid_steps"),
            QStringLiteral("Tela 二采步数必须在 1 到 100,000 之间。"));
    if (request.stageTwoSteps.has_value()) {
        if (!request.stageOneSteps.has_value() || !request.width.has_value()
            || *request.width < 64 || *request.height < 64
            || !request.latentUpscaler.has_value()
            || request.latentUpscaler->trimmed().isEmpty()) {
            return failure(QStringLiteral("invalid_upscaler"),
                QStringLiteral("二采需要设置一采步数和放大模型，宽和高至少 64。"));
        }
    }
    if (request.model.has_value()) {
        if (auto error = validateModelId(*request.model, QStringLiteral("model")); !error.ok)
            return error;
    }
    if (request.latentUpscaler.has_value()) {
        if (auto error = validateModelId(*request.latentUpscaler,
                QStringLiteral("latent_upscaler")); !error.ok)
            return error;
    }
    if (request.mode == QStringLiteral("first-last-frame") && !request.firstFrame.has_value())
        return failure(QStringLiteral("invalid_asset"),
            QStringLiteral("首尾帧模式至少需要首帧。"));
    if (auto error = validateAsset(request.firstFrame, TelaAssetRole::FirstFrame,
            QStringLiteral("first_frame")); !error.ok)
        return error;
    if (auto error = validateAsset(request.lastFrame, TelaAssetRole::LastFrame,
            QStringLiteral("last_frame")); !error.ok)
        return error;
    if (request.references.size() > MaxReferences)
        return failure(QStringLiteral("invalid_asset"), QStringLiteral("参考素材最多 16 个。"));
    for (const TelaAssetReference& asset : request.references) {
        if (auto error = validateAsset(asset, TelaAssetRole::Reference,
                QStringLiteral("references")); !error.ok)
            return error;
    }
    return {};
}

std::optional<QString> TelaRequestPolicy::sizeText(const TelaRenderRequest& request)
{
    if (!request.width.has_value() || !request.height.has_value())
        return std::nullopt;
    return QStringLiteral("%1x%2").arg(*request.width).arg(*request.height);
}

QJsonObject TelaRequestPolicy::buildPayload(const TelaRenderRequest& request)
{
    QStringList references;
    references.reserve(request.references.size() + 1);
    for (const TelaAssetReference& asset : request.references)
        references.append(asset.path);
    if (request.audioMode == QStringLiteral("path") && request.audioPath.has_value()) {
        const QString audio = QDir::cleanPath(*request.audioPath);
        const bool present = std::any_of(references.cbegin(), references.cend(),
            [&](const QString& path) {
                return QDir::cleanPath(path).compare(audio, Qt::CaseInsensitive) == 0;
            });
        if (!present)
            references.append(*request.audioPath);
    }

    QJsonArray referenceArray;
    for (const QString& reference : references)
        referenceArray.append(reference);

    std::optional<QString> baseSize = sizeText(request);
    std::optional<qint64> steps;
    if (request.stageOneSteps.has_value())
        steps = *request.stageOneSteps;
    QJsonArray options;
    if (request.stageTwoSteps.has_value()) {
        baseSize = QStringLiteral("%1x%2")
                       .arg(*request.width / 64 * 32)
                       .arg(*request.height / 64 * 32);
        steps = static_cast<qint64>(*request.stageOneSteps) + *request.stageTwoSteps;
        options.append(QStringLiteral("latent-upscaler=%1:%2+%3:size=%4")
                           .arg(*request.latentUpscaler)
                           .arg(*request.stageOneSteps)
                           .arg(*request.stageTwoSteps)
                           .arg(*sizeText(request)));
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("prompt"), request.prompt);
    payload.insert(QStringLiteral("refs"), referenceArray);
    if (request.model.has_value() && !request.model->isEmpty())
        payload.insert(QStringLiteral("model"), *request.model);
    if (request.sampler.has_value() && !request.sampler->isEmpty())
        payload.insert(QStringLiteral("sampler"), *request.sampler);
    payload.insert(QStringLiteral("audio"),
        request.audioMode == QStringLiteral("path") ? QStringLiteral("forced")
                                                    : request.audioMode);
    if (request.seconds.has_value())
        payload.insert(QStringLiteral("seconds"), *request.seconds);
    if (request.frames.has_value())
        payload.insert(QStringLiteral("frames"), *request.frames);
    if (baseSize.has_value())
        payload.insert(QStringLiteral("size"), *baseSize);
    if (steps.has_value())
        payload.insert(QStringLiteral("steps"), *steps);
    if (request.seed.has_value())
        payload.insert(QStringLiteral("seed"), *request.seed);
    if (request.firstFrame.has_value())
        payload.insert(QStringLiteral("first_frame"), request.firstFrame->path);
    if (request.lastFrame.has_value())
        payload.insert(QStringLiteral("last_frame"), request.lastFrame->path);
    payload.insert(QStringLiteral("preview"), QStringLiteral("auto"));
    payload.insert(QStringLiteral("pix_fmt"), QStringLiteral("yuv420p"));
    payload.insert(QStringLiteral("options"), options);
    return payload;
}

QJsonObject jobStateToJson(const TelaJobState& state)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), state.id);
    object.insert(QStringLiteral("status"), jobStatusName(state.status));
    object.insert(QStringLiteral("progress"), state.progress);
    object.insert(QStringLiteral("preview_available"), state.previewAvailable);
    if (state.previewSequence.has_value())
        object.insert(QStringLiteral("preview_seq"), *state.previewSequence);
    if (!state.prompt.isEmpty())
        object.insert(QStringLiteral("prompt"), state.prompt);
    if (state.elapsedSeconds.has_value())
        object.insert(QStringLiteral("elapsed_seconds"), *state.elapsedSeconds);
    if (state.error.has_value())
        object.insert(QStringLiteral("error"), *state.error);
    return object;
}

TelaError jobStateFromJson(const QJsonObject& object, TelaJobState* state)
{
    TelaJobState parsed;
    parsed.id = object.value(QStringLiteral("id")).toString().trimmed();
    if (parsed.id.isEmpty())
        return failure(QStringLiteral("invalid_response"),
            QStringLiteral("Tela 任务记录缺少 ID。"));
    const QString status = object.value(QStringLiteral("status")).toString().toLower();
    if (status == QStringLiteral("queued") || status == QStringLiteral("pending"))
        parsed.status = TelaJobStatus::Queued;
    else if (status == QStringLiteral("in_progress") || status == QStringLiteral("processing")
        || status == QStringLiteral("running"))
        parsed.status = TelaJobStatus::InProgress;
    else if (status == QStringLiteral("completed") || status == QStringLiteral("succeeded")
        || status == QStringLiteral("success"))
        parsed.status = TelaJobStatus::Completed;
    else if (status == QStringLiteral("failed") || status == QStringLiteral("error"))
        parsed.status = TelaJobStatus::Failed;
    else if (status == QStringLiteral("cancelled") || status == QStringLiteral("canceled"))
        parsed.status = TelaJobStatus::Cancelled;
    else
        parsed.status = TelaJobStatus::Unknown;
    parsed.progress = object.value(QStringLiteral("progress")).toDouble(0);
    parsed.previewAvailable = object.value(QStringLiteral("preview_available")).toBool();
    if (object.value(QStringLiteral("preview_seq")).isDouble())
        parsed.previewSequence = object.value(QStringLiteral("preview_seq")).toInt();
    parsed.prompt = object.value(QStringLiteral("prompt")).toString();
    if (object.value(QStringLiteral("elapsed_seconds")).isDouble())
        parsed.elapsedSeconds = object.value(QStringLiteral("elapsed_seconds")).toDouble();
    if (object.value(QStringLiteral("error")).isString())
        parsed.error = object.value(QStringLiteral("error")).toString();
    *state = parsed;
    return {};
}

QJsonObject jobRecordToJson(const TelaJobRecord& record)
{
    QJsonObject object = jobStateToJson(record.job);
    if (!record.outputName.isEmpty())
        object.insert(QStringLiteral("output_name"), record.outputName);
    if (!record.outputPath.isEmpty())
        object.insert(QStringLiteral("output_path"), record.outputPath);
    if (!record.requestPrompt.isEmpty())
        object.insert(QStringLiteral("request_prompt"), record.requestPrompt);
    object.insert(QStringLiteral("created_at"), record.createdAt);
    object.insert(QStringLiteral("updated_at"), record.updatedAt);
    return object;
}

TelaError jobRecordFromJson(const QJsonObject& object, TelaJobRecord* record)
{
    TelaJobRecord parsed;
    if (auto error = jobStateFromJson(object, &parsed.job); !error.ok)
        return error;
    parsed.outputName = object.value(QStringLiteral("output_name")).toString();
    parsed.outputPath = object.value(QStringLiteral("output_path")).toString();
    parsed.requestPrompt = object.value(QStringLiteral("request_prompt")).toString();
    parsed.createdAt = static_cast<qint64>(object.value(QStringLiteral("created_at")).toDouble());
    parsed.updatedAt = static_cast<qint64>(object.value(QStringLiteral("updated_at")).toDouble());
    *record = parsed;
    return {};
}

TelaError TelaModelLibrary::enumerate(const QString& modelsRoot, const QString& folder,
    QVector<TelaModelFile>* files)
{
    if (files == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 模型输出为空。"));
    files->clear();
    if (!supportedFolder(folder))
        return failure(QStringLiteral("invalid_category"), QStringLiteral("Tela 模型分类无效。"));
    const QString root = normalizedPath(modelsRoot);
    if (auto error = TelaPathPolicy::ensureNoReparse(root); !error.ok)
        return error;
    if (!QFileInfo(root).isDir())
        return failure(QStringLiteral("models_missing"),
            QStringLiteral("创界模型库目录不存在：") + root);
    const QString category = normalizedPath(QDir(root).filePath(folder));
    if (!QFileInfo(category).exists())
        return {};
    if (auto error = TelaPathPolicy::ensureNoReparse(category); !error.ok)
        return error;
    if (!QFileInfo(category).isDir())
        return failure(QStringLiteral("models_invalid"),
            QStringLiteral("Tela 模型分类不是目录。"));

    auto appendFiles = [&](const QString& directory) {
        const QFileInfoList entries = QDir(directory).entryInfoList(
            QDir::Files | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
        for (const QFileInfo& entry : entries) {
            if (entry.suffix().compare(QStringLiteral("safetensors"), Qt::CaseInsensitive) != 0)
                continue;
            if (hasReparsePoint(entry.absoluteFilePath()))
                continue;
            TelaModelFile file;
            file.fullPath = normalizedPath(entry.absoluteFilePath());
            file.relativePath = QDir(category).relativeFilePath(file.fullPath);
            file.relativePath.replace(QLatin1Char('\\'), QLatin1Char('/'));
            files->append(file);
        }
    };
    appendFiles(category);
    const QFileInfoList subdirectories = QDir(category).entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo& subdirectory : subdirectories) {
        if (hasReparsePoint(subdirectory.absoluteFilePath()))
            continue;
        appendFiles(subdirectory.absoluteFilePath());
    }
    std::sort(files->begin(), files->end(), [](const TelaModelFile& left, const TelaModelFile& right) {
        return left.relativePath.compare(right.relativePath, Qt::CaseInsensitive) < 0;
    });
    return {};
}

TelaError TelaModelLibrary::resolve(const QString& modelsRoot, const QString& folder,
    const QString& relativePath, QString* fullPath)
{
    if (!supportedFolder(folder))
        return failure(QStringLiteral("invalid_category"), QStringLiteral("Tela 模型分类无效。"));
    if (relativePath.trimmed().isEmpty() || QDir::isAbsolutePath(relativePath)
        || relativePath.startsWith(QLatin1Char('/'))
        || relativePath.startsWith(QLatin1Char('\\')) || relativePath.contains(QLatin1Char(':')))
        return failure(QStringLiteral("invalid_model_path"),
            QStringLiteral("Tela 模型相对路径无效。"));

    QString normalized = relativePath;
    normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const QStringList components = normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (components.size() < 1 || components.size() > 2)
        return failure(QStringLiteral("invalid_model_path"),
            QStringLiteral("Tela 模型相对路径无效。"));
    for (const QString& component : components) {
        if (component == QStringLiteral(".") || component == QStringLiteral("..")
            || component.isEmpty() || containsControl(component)
            || component.contains(QLatin1Char(':')))
            return failure(QStringLiteral("invalid_model_path"),
                QStringLiteral("Tela 模型相对路径无效。"));
        if (QFileInfo(component).fileName() != component)
            return failure(QStringLiteral("invalid_model_path"),
                QStringLiteral("Tela 模型相对路径无效。"));
        for (const QChar ch : QStringLiteral("<>\"/\\|?*"))
            if (component.contains(ch))
                return failure(QStringLiteral("invalid_model_path"),
                    QStringLiteral("Tela 模型相对路径无效。"));
    }

    const QString root = normalizedPath(modelsRoot);
    if (auto error = TelaPathPolicy::ensureNoReparse(root); !error.ok)
        return error;
    const QString category = normalizedPath(QDir(root).filePath(folder));
    QString candidate = category;
    for (const QString& component : components)
        candidate = normalizedPath(QDir(candidate).filePath(component));
    if (auto error = TelaPathPolicy::isWithin(category, candidate); !error.ok)
        return error;
    if (auto error = TelaPathPolicy::ensureNoReparse(candidate); !error.ok)
        return error;
    const QFileInfo info(candidate);
    if (!info.exists() || !info.isFile()
        || info.suffix().compare(QStringLiteral("safetensors"), Qt::CaseInsensitive) != 0)
        return failure(QStringLiteral("model_missing"),
            QStringLiteral("创界模型库找不到 %1，请刷新模型列表。").arg(relativePath));
    if (fullPath != nullptr)
        *fullPath = candidate;
    return {};
}

TelaError TelaModelLibrary::listModels(const QString& modelsRoot,
    QVector<TelaModelInfo>* models)
{
    if (models == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 模型输出为空。"));
    models->clear();
    for (const auto& [folder, upscaler] :
        QVector<QPair<QString, bool>>{{QString::fromLatin1(DiffusionModels), false},
            {QString::fromLatin1(LatentUpscalers), true}}) {
        QVector<TelaModelFile> files;
        if (auto error = enumerate(modelsRoot, folder, &files); !error.ok)
            return error;
        for (const TelaModelFile& file : files) {
            const QString lower = file.relativePath.toLower();
            if (upscaler) {
                if (file.relativePath.contains(QLatin1Char('/')) || lower.contains(QStringLiteral("refvsr"))
                    || lower.contains(QStringLiteral("seedvr")))
                    continue;
                models->append(TelaModelInfo{file.relativePath, file.relativePath,
                    QStringLiteral("h3-latent"), {}, true});
                continue;
            }
            if (!lower.contains(QStringLiteral("h3"))
                || lower.contains(QStringLiteral("h3_image"))
                || lower.contains(QStringLiteral("h3-image")))
                continue;
            models->append(TelaModelInfo{file.relativePath, file.relativePath,
                QStringLiteral("h3"), {QStringLiteral("video")}, false});
        }
    }
    std::sort(models->begin(), models->end(), [](const TelaModelInfo& left,
                                                   const TelaModelInfo& right) {
        return left.id.compare(right.id, Qt::CaseInsensitive) < 0;
    });
    return {};
}

TelaError TelaCodecLibrary::arguments(const QString& modelsRoot, QStringList* arguments)
{
    if (arguments == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 编码器输出为空。"));
    arguments->clear();
    const QStringList defaultEncoders{
        QStringLiteral("qwen3vl_32b_minimax_h3_nvfp4_awq.safetensors"),
        QStringLiteral("qwen3vl_32b_minimax_h3_nvfp4.safetensors"),
        QStringLiteral("qwen3vl_32b_minimax_h3_int4.safetensors"),
        QStringLiteral("qwen3vl_32b_minimax_h3_int8_convrot.safetensors"),
        QStringLiteral("qwen3vl_32b_minimax_h3_bf16.safetensors"),
    };
    const QStringList defaultVideo{
        QStringLiteral("minimax_h3_video_vae_int8_convrot.safetensors")};
    const QStringList defaultAudio{
        QStringLiteral("minimax_h3_audio_vae_fp32.safetensors")};

    auto findFallback = [](const QVector<TelaModelFile>& files, const QStringList& defaults,
                            const std::function<bool(const QString&)>& matches)
        -> std::optional<TelaModelFile> {
        for (const TelaModelFile& file : files) {
            if (defaults.contains(file.relativePath, Qt::CaseInsensitive))
                return std::nullopt;
        }
        std::optional<TelaModelFile> found;
        int count = 0;
        for (const TelaModelFile& file : files) {
            if (!matches(QFileInfo(file.fullPath).fileName()))
                continue;
            ++count;
            if (count > 1)
                return std::nullopt;
            found = file;
        }
        return found;
    };

    QVector<TelaModelFile> encoders;
    if (auto error = TelaModelLibrary::enumerate(modelsRoot,
            QString::fromLatin1(TelaModelLibrary::TextEncoders), &encoders); !error.ok)
        return error;
    if (const auto selected = findFallback(encoders, defaultEncoders,
            [](const QString& name) {
                return name.startsWith(QStringLiteral("qwen3vl_32b_"), Qt::CaseInsensitive)
                    && name.contains(QStringLiteral("h3"), Qt::CaseInsensitive);
            });
        selected.has_value())
        arguments->append(QStringList{QStringLiteral("--text-encoder"), selected->fullPath});

    QVector<TelaModelFile> vaes;
    if (auto error = TelaModelLibrary::enumerate(modelsRoot,
            QString::fromLatin1(TelaModelLibrary::Vae), &vaes); !error.ok)
        return error;
    if (const auto selected = findFallback(vaes, defaultVideo,
            [](const QString& name) {
                return name.startsWith(QStringLiteral("minimax_h3_video_vae_"), Qt::CaseInsensitive);
            });
        selected.has_value())
        arguments->append(QStringList{QStringLiteral("--video-vae-decode"), selected->fullPath});
    if (const auto selected = findFallback(vaes, defaultAudio,
            [](const QString& name) {
                return name.startsWith(QStringLiteral("minimax_h3_audio_vae_"), Qt::CaseInsensitive);
            });
        selected.has_value())
        arguments->append(QStringList{QStringLiteral("--audio-vae"), selected->fullPath});
    return {};
}

} // namespace cj::tela
