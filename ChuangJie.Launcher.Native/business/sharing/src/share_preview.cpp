#include "cj/business/sharing/share_preview.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryFile>

namespace cj::sharing {
namespace {

constexpr qint64 kMaxPreviewSourceBytes = 128LL * 1024 * 1024;
constexpr qint64 kMaxPreviewOutputBytes = 8LL * 1024 * 1024;

QString supportedFormat(const QString& extension)
{
    const QString lower = extension.toLower();
    if (lower == QStringLiteral(".png")) {
        return QStringLiteral("png");
    }
    if (lower == QStringLiteral(".jpg") || lower == QStringLiteral(".jpeg")) {
        return QStringLiteral("jpeg");
    }
    if (lower == QStringLiteral(".webp")) {
        return QStringLiteral("webp");
    }
    if (lower == QStringLiteral(".gif")) {
        return QStringLiteral("gif");
    }
    if (lower == QStringLiteral(".bmp")) {
        return QStringLiteral("bmp");
    }
    if (lower == QStringLiteral(".avif")) {
        return QStringLiteral("avif");
    }
    return {};
}

} // namespace

PreviewResult defaultPreviewConverter(const QString& sourcePath, const QString& extension)
{
    if (supportedFormat(extension).isEmpty()) {
        return {QByteArray(), QStringLiteral("image/webp"), QStringLiteral("不支持的图片格式。")};
    }
    const QFileInfo source(sourcePath);
    if (!source.exists() || !source.isFile() || source.isSymLink()
        || source.size() <= 0 || source.size() > kMaxPreviewSourceBytes) {
        return {QByteArray(), QStringLiteral("image/webp"), QStringLiteral("素材图片不可用。")};
    }
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (executable.isEmpty()) {
        return {QByteArray(), QStringLiteral("image/webp"), QStringLiteral("缺少预览转换程序。")};
    }
    QTemporaryFile output(QDir::temp().filePath(QStringLiteral("cj-share-preview-XXXXXX.webp")));
    if (!output.open()) {
        return {QByteArray(), QStringLiteral("image/webp"), QStringLiteral("无法创建预览临时文件。")};
    }
    const QString outputPath = output.fileName();
    output.close();

    QProcess process;
    process.setProgram(executable);
    process.setArguments({
        QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-y"), QStringLiteral("-i"), sourcePath,
        QStringLiteral("-frames:v"), QStringLiteral("1"), QStringLiteral("-vf"),
        QStringLiteral("scale='min(640,iw)':'min(640,ih)':force_original_aspect_ratio=decrease"),
        QStringLiteral("-c:v"), QStringLiteral("libwebp"), QStringLiteral("-quality"), QStringLiteral("82"),
        QStringLiteral("-f"), QStringLiteral("webp"), outputPath,
    });
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start();
    if (!process.waitForStarted(5000)) {
        return {QByteArray(), QStringLiteral("image/webp"), QStringLiteral("无法启动预览转换程序。")};
    }
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished(5000);
        return {QByteArray(), QStringLiteral("image/webp"), QStringLiteral("预览转换超时。")};
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        return {QByteArray(), QStringLiteral("image/webp"), QStringLiteral("预览转换失败。")};
    }
    QFile converted(outputPath);
    if (!converted.open(QIODevice::ReadOnly)) {
        return {QByteArray(), QStringLiteral("image/webp"), QStringLiteral("无法读取预览结果。")};
    }
    const qint64 size = converted.size();
    if (size <= 0 || size > kMaxPreviewOutputBytes) {
        return {QByteArray(), QStringLiteral("image/webp"), QStringLiteral("预览结果大小无效。")};
    }
    const QByteArray bytes = converted.readAll();
    if (bytes.size() != size || !bytes.startsWith("RIFF") || bytes.mid(8, 4) != "WEBP") {
        return {QByteArray(), QStringLiteral("image/webp"), QStringLiteral("预览结果格式无效。")};
    }
    return {bytes, QStringLiteral("image/webp"), {}};
}

} // namespace cj::sharing
