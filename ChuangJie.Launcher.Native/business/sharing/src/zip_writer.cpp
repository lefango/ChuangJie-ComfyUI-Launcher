#include "cj/business/sharing/zip_writer.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <QStringList>

#include <array>
#include <limits>

namespace cj::sharing {
namespace {

constexpr quint32 kLocalHeaderSignature = 0x04034b50U;
constexpr quint32 kCentralHeaderSignature = 0x02014b50U;
constexpr quint32 kEndSignature = 0x06054b50U;
constexpr quint16 kUtf8Flag = 0x0800U;
constexpr quint16 kVersionNeeded = 20U;
constexpr quint16 kVersionMadeBy = 20U;
constexpr quint16 kMethodStored = 0U;

void appendU16(QByteArray* output, quint16 value)
{
    output->append(static_cast<char>(value & 0xffU));
    output->append(static_cast<char>((value >> 8U) & 0xffU));
}

void appendU32(QByteArray* output, quint32 value)
{
    output->append(static_cast<char>(value & 0xffU));
    output->append(static_cast<char>((value >> 8U) & 0xffU));
    output->append(static_cast<char>((value >> 16U) & 0xffU));
    output->append(static_cast<char>((value >> 24U) & 0xffU));
}

bool writeAll(QFileDevice* output, const QByteArray& bytes)
{
    return output->write(bytes) == bytes.size();
}

QByteArray safeEntryName(QString name)
{
    name.replace(QLatin1Char('\\'), QLatin1Char('/'));
    QStringList parts;
    for (const QString& part : name.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        if (part == QStringLiteral(".") || part == QStringLiteral("..")) {
            continue;
        }
        QString cleaned = part;
        cleaned.replace(QChar(0), QChar());
        parts.append(cleaned);
    }
    return parts.join(QLatin1Char('/')).toUtf8();
}

QString uniqueName(QString name, QSet<QString>* used)
{
    const QString extension = QFileInfo(name).suffix();
    const QString stem = extension.isEmpty() ? name : name.left(name.size() - extension.size() - 1);
    QString candidate = name;
    for (int suffix = 2; used->contains(candidate.toCaseFolded()); ++suffix) {
        candidate = QStringLiteral("%1 (%2)%3").arg(stem).arg(suffix).arg(
            extension.isEmpty() ? QString() : QStringLiteral(".") + extension);
    }
    used->insert(candidate.toCaseFolded());
    return candidate;
}

} // namespace

quint32 ZipWriter::crc32(const QByteArray& bytes, quint32 initial)
{
    quint32 crc = ~initial;
    for (const char byte : bytes) {
        crc ^= static_cast<quint8>(byte);
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1U) ^ ((crc & 1U) != 0U ? 0xedb88320U : 0U);
        }
    }
    return ~crc;
}

ZipError ZipWriter::writeStored(const QString& outputPath, const QVector<ZipEntrySource>& entries)
{
    if (entries.isEmpty()) {
        return {QStringLiteral("invalid_arguments"), QStringLiteral("ZIP 中没有可打包的文件。")};
    }
    if (entries.size() > std::numeric_limits<quint16>::max()) {
        return {QStringLiteral("invalid_arguments"), QStringLiteral("ZIP 文件数量过多。")};
    }
    const QFileInfo outputInfo(outputPath);
    if (!QDir().mkpath(outputInfo.absolutePath())) {
        return {QStringLiteral("io_error"), QStringLiteral("无法创建 ZIP 临时目录。")};
    }
    QSaveFile output(outputPath);
    output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly)) {
        return {QStringLiteral("io_error"), QStringLiteral("无法创建 ZIP 临时文件。")};
    }

    struct CentralEntry {
        QByteArray name;
        quint32 crc = 0;
        quint32 size = 0;
        quint32 offset = 0;
    };
    QVector<CentralEntry> central;
    central.reserve(entries.size());
    QSet<QString> usedNames;
    quint64 offset = 0;

    for (const ZipEntrySource& source : entries) {
        QFile file(source.filePath);
        if (!file.open(QIODevice::ReadOnly)) {
            output.cancelWriting();
            return {QStringLiteral("not_found"), QStringLiteral("素材文件已不可用。")};
        }
        const qint64 actualSize = file.size();
        if (actualSize < 0 || actualSize > std::numeric_limits<quint32>::max()
            || (source.size > 0 && actualSize != source.size)) {
            output.cancelWriting();
            return {QStringLiteral("conflict"), QStringLiteral("素材文件在打包过程中发生变化。")};
        }
        const QByteArray name = safeEntryName(uniqueName(source.name, &usedNames));
        if (name.isEmpty() || name.size() > std::numeric_limits<quint16>::max()) {
            output.cancelWriting();
            return {QStringLiteral("invalid_arguments"), QStringLiteral("ZIP 文件名无效。")};
        }
        const quint32 size = static_cast<quint32>(actualSize);
        QByteArray local;
        local.reserve(30);
        appendU32(&local, kLocalHeaderSignature);
        appendU16(&local, kVersionNeeded);
        appendU16(&local, kUtf8Flag);
        appendU16(&local, kMethodStored);
        appendU16(&local, 0);
        appendU16(&local, 0);
        appendU32(&local, 0);
        appendU32(&local, size);
        appendU32(&local, size);
        appendU16(&local, static_cast<quint16>(name.size()));
        appendU16(&local, 0);
        if (!writeAll(&output, local) || !writeAll(&output, name)) {
            output.cancelWriting();
            return {QStringLiteral("io_error"), QStringLiteral("写入 ZIP 文件头失败。")};
        }
        quint32 crc = 0;
        quint32 written = 0;
        std::array<char, 64 * 1024> buffer{};
        while (written < size) {
            const qint64 wanted = std::min<qint64>(buffer.size(), static_cast<qint64>(size - written));
            const qint64 count = file.read(buffer.data(), wanted);
            if (count <= 0) {
                output.cancelWriting();
                return {QStringLiteral("io_error"), QStringLiteral("读取素材文件不完整。")};
            }
            crc = crc32(QByteArray::fromRawData(buffer.data(), static_cast<qsizetype>(count)), crc);
            if (output.write(buffer.data(), count) != count) {
                output.cancelWriting();
                return {QStringLiteral("io_error"), QStringLiteral("写入 ZIP 素材失败。")};
            }
            written += static_cast<quint32>(count);
        }
        central.append(CentralEntry{name, crc, size, static_cast<quint32>(offset)});
        offset += 30U + static_cast<quint64>(name.size()) + size;
    }

    const quint32 centralOffset = static_cast<quint32>(offset);
    QByteArray directory;
    directory.reserve(central.size() * 46);
    for (const CentralEntry& entry : central) {
        appendU32(&directory, kCentralHeaderSignature);
        appendU16(&directory, kVersionMadeBy);
        appendU16(&directory, kVersionNeeded);
        appendU16(&directory, kUtf8Flag);
        appendU16(&directory, kMethodStored);
        appendU16(&directory, 0);
        appendU16(&directory, 0);
        appendU32(&directory, entry.crc);
        appendU32(&directory, entry.size);
        appendU32(&directory, entry.size);
        appendU16(&directory, static_cast<quint16>(entry.name.size()));
        appendU16(&directory, 0);
        appendU16(&directory, 0);
        appendU16(&directory, 0);
        appendU16(&directory, 0);
        appendU32(&directory, 0);
        appendU32(&directory, entry.offset);
        directory.append(entry.name);
    }
    QByteArray end;
    appendU32(&end, kEndSignature);
    appendU16(&end, 0);
    appendU16(&end, 0);
    appendU16(&end, static_cast<quint16>(central.size()));
    appendU16(&end, static_cast<quint16>(central.size()));
    appendU32(&end, static_cast<quint32>(directory.size()));
    appendU32(&end, centralOffset);
    appendU16(&end, 0);
    if (!writeAll(&output, directory) || !writeAll(&output, end) || !output.flush()) {
        output.cancelWriting();
        return {QStringLiteral("io_error"), QStringLiteral("写入 ZIP 目录失败。")};
    }
    if (!output.commit()) {
        return {QStringLiteral("io_error"), QStringLiteral("提交 ZIP 临时文件失败。")};
    }
    return {};
}

} // namespace cj::sharing
