#include "cj/business/models/files.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>

#if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <Windows.h>
#endif

namespace cj::business::models {
namespace {

constexpr int kMaximumMoveFiles = 100;

const QStringList& allFolders()
{
    static const QStringList folders = {
        QStringLiteral("checkpoints"),
        QStringLiteral("diffusion_models"),
        QStringLiteral("loras"),
        QStringLiteral("vae"),
        QStringLiteral("text_encoders"),
        QStringLiteral("clip"),
        QStringLiteral("controlnet"),
        QStringLiteral("upscale_models"),
        QStringLiteral("latent_upscale_models"),
        QStringLiteral("embeddings"),
        QStringLiteral("clip_vision"),
    };
    return folders;
}

const QStringList& modelExtensions()
{
    static const QStringList extensions = {
        QStringLiteral("safetensors"), QStringLiteral("ckpt"), QStringLiteral("pt"),
        QStringLiteral("pt2"), QStringLiteral("pth"), QStringLiteral("bin"),
        QStringLiteral("pkl"), QStringLiteral("sft"), QStringLiteral("gguf"),
    };
    return extensions;
}

bool validSegment(const QString& segment)
{
    if (segment.trimmed().isEmpty() || segment.trimmed() != segment
        || segment.endsWith(QLatin1Char('.')) || segment == QStringLiteral(".")
        || segment == QStringLiteral("..") || segment.contains(QLatin1Char('/'))
        || segment.contains(QLatin1Char('\\')))
        return false;
    for (const QChar character : segment) {
        if (character.unicode() < 0x20)
            return false;
    }
    return true;
}

bool isReparsePoint(const QString& path, bool* queryFailed = nullptr)
{
    if (queryFailed != nullptr)
        *queryFailed = false;
    const QFileInfo info(path);
    if (!info.exists())
        return false;
#if defined(Q_OS_WIN)
    QString nativePath = QDir::toNativeSeparators(info.absoluteFilePath());
    if (!nativePath.startsWith(QStringLiteral("\\\\?\\")) && nativePath.size() >= 240) {
        if (nativePath.startsWith(QStringLiteral("\\\\")))
            nativePath = QStringLiteral("\\\\?\\UNC\\") + nativePath.mid(2);
        else
            nativePath = QStringLiteral("\\\\?\\") + nativePath;
    }
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(nativePath.utf16()));
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        if (queryFailed != nullptr)
            *queryFailed = true;
        return false;
    }
    return (attributes
        & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    Q_UNUSED(queryFailed);
    return info.isSymLink();
#endif
}

QString normalizedPath(const QString& value)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(value));
}

QString quoteYaml(const QString& value)
{
    QString escaped = normalizedPath(value);
    escaped.replace(QLatin1Char('\\'), QLatin1Char('/'));
    escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QStringLiteral("\"") + escaped + QStringLiteral("\"");
}

} // namespace

namespace shared {

QString modsRoot(const QString& installationRoot)
{
    return QDir(normalizedPath(installationRoot)).filePath(QStringLiteral("mods"));
}

QString configPath(const QString& installationRoot)
{
    return QDir(modsRoot(installationRoot)).filePath(QStringLiteral("chuangjie_extra_model_paths.yaml"));
}

QStringList allFolderNames()
{
    return allFolders();
}

QStringList scopeRoots(const QString& installationRoot, LibraryScope scope)
{
    QStringList roots;
    for (const QString& folder : scopeFolderNames(scope))
        roots.append(QDir(modsRoot(installationRoot)).filePath(folder));
    return roots;
}

QStringList extraModelPathArguments(const QString& installationRoot)
{
    return {QStringLiteral("--extra-model-paths-config"), configPath(installationRoot)};
}

bool ensure(const QString& installationRoot, QString* error)
{
    if (installationRoot.trimmed().isEmpty()) {
        if (error != nullptr)
            *error = QStringLiteral("安装根目录不能为空。");
        return false;
    }
    const QDir root(normalizedPath(installationRoot));
    if (!root.exists()) {
        if (error != nullptr)
            *error = QStringLiteral("安装根目录不存在。");
        return false;
    }
    bool rootQueryFailed = false;
    if (isReparsePoint(root.absolutePath(), &rootQueryFailed) || rootQueryFailed) {
        if (error != nullptr)
            *error = rootQueryFailed
                ? QStringLiteral("无法确认安装根目录属性。")
                : QStringLiteral("安装根目录不能是链接或重解析点。");
        return false;
    }
    const QString mods = modsRoot(installationRoot);
    if (!QDir().mkpath(mods)) {
        if (error != nullptr)
            *error = QStringLiteral("无法创建共享模型目录。");
        return false;
    }
    for (const QString& folder : allFolders()) {
        const QString directory = QDir(mods).filePath(folder);
        if (!QDir().mkpath(directory)) {
            if (error != nullptr)
                *error = QStringLiteral("无法创建共享模型分类目录：") + folder;
            return false;
        }
    }

    QString content;
    content += QStringLiteral("# Generated by ChuangJie ComfyUI Launcher. Do not edit; this file is refreshed on launcher start.\n");
    content += QStringLiteral("# Add custom model paths in your own ComfyUI extra_model_paths.yaml instead.\n");
    content += QStringLiteral("chuangjie_mods:\n");
    content += QStringLiteral("  base_path: ") + quoteYaml(mods) + QStringLiteral("\n");
    for (const QString& folder : allFolders())
        content += QStringLiteral("  ") + folder + QStringLiteral(": ") + folder + QStringLiteral("\n");

    const QString config = configPath(installationRoot);
    QFile existing(config);
    if (existing.exists() && existing.open(QIODevice::ReadOnly)) {
        const QString current = QString::fromUtf8(existing.readAll());
        existing.close();
        if (current == content)
            return true;
    }
    QSaveFile output(config);
    output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly)) {
        if (error != nullptr)
            *error = QStringLiteral("无法写入共享模型路径配置。");
        return false;
    }
    const QByteArray bytes = content.toUtf8();
    if (output.write(bytes) != bytes.size() || !output.commit()) {
        output.cancelWriting();
        if (error != nullptr)
            *error = QStringLiteral("无法提交共享模型路径配置。");
        return false;
    }
    return true;
}

} // namespace shared

FileMoveBatch ModelFileMover::moveFiles(const QString& installationRoot,
    LibraryScope scope,
    const QStringList& categoryParts,
    const QStringList& files) const
{
    FileMoveBatch batch;
    if (files.isEmpty() || files.size() > kMaximumMoveFiles) {
        batch.outcomes.append(FileMoveOutcome{
            {}, {}, false, QStringLiteral("每次请拖入 1 到 100 个模型文件。")});
        return batch;
    }
    const QString root = normalizedPath(installationRoot);
    const QString folderName = scopeFolderNames(scope).isEmpty()
        ? QString()
        : scopeFolderNames(scope).first();
    if (folderName.isEmpty() || !QFileInfo(root).isDir()) {
        batch.outcomes.append(FileMoveOutcome{{}, {}, false, QStringLiteral("模型库类型或安装目录无效。")});
        return batch;
    }
    for (const QString& part : categoryParts) {
        if (!validSegment(part)) {
            batch.outcomes.append(FileMoveOutcome{{}, {}, false, QStringLiteral("分类路径无效。")});
            return batch;
        }
    }

    QString target = root;
    const QStringList segments = QStringList{QStringLiteral("mods"), folderName} + categoryParts;
    for (const QString& segment : segments) {
        target = QDir(target).filePath(segment);
        if (!QFileInfo(target).isDir()) {
            batch.outcomes.append(FileMoveOutcome{
                {}, target, false, QStringLiteral("分类目录不存在或为链接，请刷新。")});
            return batch;
        }
        bool targetQueryFailed = false;
        if (isReparsePoint(target, &targetQueryFailed) || targetQueryFailed) {
            batch.outcomes.append(FileMoveOutcome{
                {}, target, false, targetQueryFailed
                    ? QStringLiteral("无法确认分类目录属性，请刷新。")
                    : QStringLiteral("分类目录为链接或重解析点，请刷新。")});
            return batch;
        }
    }

    for (const QString& sourceValue : files) {
        FileMoveOutcome outcome;
        outcome.source = sourceValue;
        const QString source = normalizedPath(sourceValue);
        const QFileInfo info(source);
        const QString extension = info.suffix().toLower();
        bool sourceQueryFailed = false;
        if (sourceValue.trimmed().isEmpty() || !info.isAbsolute() || !info.isFile()
            || !modelExtensions().contains(extension)
            || isReparsePoint(source, &sourceQueryFailed) || sourceQueryFailed) {
            outcome.error = QStringLiteral("只支持直接拖入本地模型文件。");
            batch.outcomes.append(outcome);
            continue;
        }
        const QString destination = QDir(target).filePath(info.fileName());
        outcome.destination = destination;
        if (QFileInfo::exists(destination)) {
            outcome.error = QStringLiteral("目标已有同名文件，已保留原文件。");
            batch.outcomes.append(outcome);
            continue;
        }
        if (!QFile::rename(source, destination)) {
            // On Windows a destination can appear between the existence check
            // and rename. Recheck before reporting a generic move failure.
            if (QFileInfo::exists(destination)) {
                outcome.error = QStringLiteral("目标已有同名文件，已保留原文件。");
                batch.outcomes.append(outcome);
                continue;
            }
            outcome.error = QStringLiteral("移动模型文件失败，原文件已保留。");
            batch.outcomes.append(outcome);
            continue;
        }
        outcome.moved = true;
        ++batch.moved;
        batch.outcomes.append(outcome);
    }
    return batch;
}

} // namespace cj::business::models
