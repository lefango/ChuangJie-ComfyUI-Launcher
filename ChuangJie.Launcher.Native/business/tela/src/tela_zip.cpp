#include "tela_zip.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>

#include <zlib.h>

#include <algorithm>
#include <array>
#include <optional>

namespace cj::tela::detail {

namespace {

constexpr qint64 MaxEntries = 100'000;
constexpr qint64 MaxExpandedBytes = 8LL * 1024 * 1024 * 1024;
constexpr qint64 MaxCentralDirectoryBytes = 64LL * 1024 * 1024;

quint16 readU16(const QByteArray& data, qsizetype offset)
{
    if (offset < 0 || offset + 2 > data.size())
        return 0;
    const auto* bytes = reinterpret_cast<const unsigned char*>(data.constData() + offset);
    return static_cast<quint16>(bytes[0] | (bytes[1] << 8));
}

quint32 readU32(const QByteArray& data, qsizetype offset)
{
    if (offset < 0 || offset + 4 > data.size())
        return 0;
    const auto* bytes = reinterpret_cast<const unsigned char*>(data.constData() + offset);
    return static_cast<quint32>(bytes[0] | (bytes[1] << 8) | (bytes[2] << 16)
        | (static_cast<quint32>(bytes[3]) << 24));
}

bool readExact(QFile& file, QByteArray* output, qint64 bytes)
{
    if (bytes < 0)
        return false;
    output->resize(static_cast<qsizetype>(bytes));
    qint64 total = 0;
    while (total < bytes) {
        const qint64 read = file.read(output->data() + total, bytes - total);
        if (read <= 0)
            return false;
        total += read;
    }
    return true;
}

bool containsControl(const QString& value)
{
    return std::any_of(value.cbegin(), value.cend(), [](QChar ch) {
        return ch.category() == QChar::Other_Control;
    });
}

bool reservedWindowsName(const QString& component)
{
    const QString base = component.section(QLatin1Char('.'), 0, 0).toUpper();
    static const QSet<QString> reserved{
        QStringLiteral("CON"), QStringLiteral("PRN"), QStringLiteral("AUX"),
        QStringLiteral("NUL"), QStringLiteral("COM1"), QStringLiteral("COM2"),
        QStringLiteral("COM3"), QStringLiteral("COM4"), QStringLiteral("COM5"),
        QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"),
        QStringLiteral("LPT3"), QStringLiteral("LPT4"), QStringLiteral("LPT5"),
        QStringLiteral("LPT6"), QStringLiteral("LPT7"), QStringLiteral("LPT8"),
        QStringLiteral("LPT9"), QStringLiteral("CLOCK$"),
    };
    return reserved.contains(base);
}

TelaError normalizeEntryName(const QByteArray& raw, bool utf8, QString* normalized,
    QString* error)
{
    QString name;
    if (utf8) {
        name = QString::fromUtf8(raw);
        if (name.toUtf8() != raw) {
            *error = QStringLiteral("Tela ZIP 文件名不是有效 UTF-8。");
            return failure(QStringLiteral("unsafe_archive"), *error);
        }
    } else {
        for (const char byte : raw) {
            if (static_cast<unsigned char>(byte) >= 0x80) {
                *error = QStringLiteral("Tela ZIP 文件名包含不受支持的编码。");
                return failure(QStringLiteral("unsafe_archive"), *error);
            }
        }
        name = QString::fromLatin1(raw);
    }
    QString value = name;
    value.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (value.startsWith(QLatin1Char('/')) || value.contains(QLatin1Char(':'))
        || value.contains(QChar::Null) || containsControl(value)) {
        *error = QStringLiteral("Tela ZIP 路径不安全。");
        return failure(QStringLiteral("unsafe_archive"), *error);
    }
    const bool directory = value.endsWith(QLatin1Char('/'));
    const QString trimmed = directory ? value.left(value.size() - 1) : value;
    if (trimmed.isEmpty()) {
        *error = QStringLiteral("Tela ZIP 路径不安全。");
        return failure(QStringLiteral("unsafe_archive"), *error);
    }
    const QStringList parts = trimmed.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    for (const QString& part : parts) {
        if (part.isEmpty() || part == QStringLiteral(".") || part == QStringLiteral("..")
            || part.endsWith(QLatin1Char(' ')) || part.endsWith(QLatin1Char('.'))
            || reservedWindowsName(part)) {
            *error = QStringLiteral("Tela ZIP 路径不安全。");
            return failure(QStringLiteral("unsafe_archive"), *error);
        }
        for (const QChar ch : QStringLiteral("<>\"/\\|?*"))
            if (part.contains(ch)) {
                *error = QStringLiteral("Tela ZIP 路径不安全。");
                return failure(QStringLiteral("unsafe_archive"), *error);
            }
    }
    *normalized = parts.join(QLatin1Char('/'));
    return {};
}

struct ZipEntry {
    QByteArray rawName;
    QString name;
    quint16 flags = 0;
    quint16 method = 0;
    quint32 crc = 0;
    qint64 compressedSize = 0;
    qint64 uncompressedSize = 0;
    quint32 externalAttributes = 0;
    qint64 localOffset = 0;
    bool directory = false;
};

bool zipHeaderAtEocd(const QByteArray& tail, qsizetype position)
{
    if (position < 0 || position + 22 > tail.size())
        return false;
    const quint16 comment = readU16(tail, position + 20);
    return position + 22 + comment == tail.size();
}

TelaError readDirectory(QFile& file, QVector<ZipEntry>* entries)
{
    const qint64 fileSize = file.size();
    if (fileSize < 22)
        return failure(QStringLiteral("unsafe_archive"), QStringLiteral("Tela ZIP 文件不完整。"));
    const qint64 tailSize = std::min<qint64>(fileSize, 65557);
    QByteArray tail(static_cast<qsizetype>(tailSize), Qt::Uninitialized);
    if (!file.seek(fileSize - tailSize) || file.read(tail.data(), tailSize) != tailSize)
        return failure(QStringLiteral("io_error"), QStringLiteral("无法读取 Tela ZIP 尾部。"));
    qsizetype eocd = -1;
    for (qsizetype position = tail.size() - 22; position >= 0; --position) {
        if (tail.at(position) == 'P' && tail.at(position + 1) == 'K'
            && tail.at(position + 2) == 5 && tail.at(position + 3) == 6
            && zipHeaderAtEocd(tail, position)) {
            eocd = position;
            break;
        }
    }
    if (eocd < 0)
        return failure(QStringLiteral("unsafe_archive"), QStringLiteral("Tela ZIP 找不到中央目录。"));
    if (readU16(tail, eocd + 4) != 0 || readU16(tail, eocd + 6) != 0)
        return failure(QStringLiteral("unsafe_archive"),
            QStringLiteral("Tela ZIP 不支持分卷压缩包。"));
    const quint16 count16 = readU16(tail, eocd + 10);
    const quint16 onDisk = readU16(tail, eocd + 8);
    const quint32 centralSize = readU32(tail, eocd + 12);
    const quint32 centralOffset = readU32(tail, eocd + 16);
    if (count16 == 0xFFFF || onDisk == 0xFFFF || centralSize == 0xFFFFFFFF
        || centralOffset == 0xFFFFFFFF)
        return failure(QStringLiteral("unsafe_archive"),
            QStringLiteral("Tela ZIP 不支持 ZIP64 或超大条目。"));
    if (count16 != onDisk)
        return failure(QStringLiteral("unsafe_archive"),
            QStringLiteral("Tela ZIP 条目计数不一致。"));
    if (count16 > MaxEntries || centralSize > MaxCentralDirectoryBytes
        || static_cast<qint64>(centralOffset) + centralSize > fileSize)
        return failure(QStringLiteral("unsafe_archive"),
            QStringLiteral("Tela ZIP 中央目录超出安全限制。"));
    if (!file.seek(centralOffset))
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法定位 Tela ZIP 中央目录。"));
    QByteArray central;
    if (!readExact(file, &central, centralSize))
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法读取 Tela ZIP 中央目录。"));

    QVector<ZipEntry> parsed;
    parsed.reserve(count16);
    qsizetype offset = 0;
    qint64 expanded = 0;
    for (int index = 0; index < count16; ++index) {
        if (offset + 46 > central.size() || readU32(central, offset) != 0x02014b50)
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 中央目录损坏。"));
        ZipEntry entry;
        entry.flags = readU16(central, offset + 8);
        entry.method = readU16(central, offset + 10);
        entry.crc = readU32(central, offset + 16);
        const quint32 compressed = readU32(central, offset + 20);
        const quint32 uncompressed = readU32(central, offset + 24);
        if (compressed == 0xFFFFFFFF || uncompressed == 0xFFFFFFFF)
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 不支持 ZIP64 条目。"));
        entry.compressedSize = compressed;
        entry.uncompressedSize = uncompressed;
        const quint16 nameLength = readU16(central, offset + 28);
        const quint16 extraLength = readU16(central, offset + 30);
        const quint16 commentLength = readU16(central, offset + 32);
        entry.externalAttributes = readU32(central, offset + 38);
        entry.localOffset = readU32(central, offset + 42);
        const qsizetype nameOffset = offset + 46;
        const qsizetype next = nameOffset + nameLength + extraLength + commentLength;
        if (next > central.size())
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 条目超出中央目录。"));
        entry.rawName = central.mid(nameOffset, nameLength);
        if ((entry.flags & 0x0001) != 0 || (entry.flags & 0x0040) != 0
            || (entry.flags & 0x2000) != 0)
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 不支持加密条目。"));
        if (entry.method != 0 && entry.method != 8)
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 使用不受支持的压缩方式。"));

        const quint32 unixMode = entry.externalAttributes >> 16;
        const quint32 kind = unixMode & 0xF000;
        if ((entry.externalAttributes & 0x00000400) != 0
            || (kind != 0 && kind != 0x8000 && kind != 0x4000)
            || kind == 0xA000)
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 包含符号链接或特殊文件。"));
        QString error;
        if (auto result = normalizeEntryName(entry.rawName,
                (entry.flags & 0x0800) != 0, &entry.name, &error); !result.ok)
            return result;
        entry.directory = entry.name.endsWith(QLatin1Char('/'))
            || kind == 0x4000;
        if (entry.directory && entry.rawName.endsWith('/'))
            entry.name = entry.name.left(entry.name.size() - 1);
        if (entry.directory && (entry.compressedSize != 0 || entry.uncompressedSize != 0))
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 目录条目带有文件数据。"));
        expanded += entry.uncompressedSize;
        if (expanded > MaxExpandedBytes)
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 展开大小超出安全限制。"));
        parsed.append(entry);
        offset = next;
    }

    QSet<QString> names;
    QSet<QString> fileNames;
    for (const ZipEntry& entry : parsed) {
        const QString key = entry.name.toCaseFolded();
        if (names.contains(key))
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 包含重复路径。"));
        names.insert(key);
        if (!entry.directory)
            fileNames.insert(key);
    }
    for (const ZipEntry& entry : parsed) {
        QString parent = entry.name;
        while (parent.contains(QLatin1Char('/'))) {
            parent = parent.section(QLatin1Char('/'), 0, -2);
            if (fileNames.contains(parent.toCaseFolded()))
                return failure(QStringLiteral("unsafe_archive"),
                    QStringLiteral("Tela ZIP 文件与目录路径冲突。"));
        }
    }
    *entries = parsed;
    return {};
}

TelaError writeStored(QFile& archive, const ZipEntry& entry, QFile& output,
    TelaCancelled cancelled)
{
    if (entry.compressedSize != entry.uncompressedSize)
        return failure(QStringLiteral("unsafe_archive"),
            QStringLiteral("Tela ZIP 存储条目大小不一致。"));
    quint32 crc = crc32(0L, Z_NULL, 0);
    qint64 remaining = entry.compressedSize;
    QByteArray buffer(64 * 1024, Qt::Uninitialized);
    while (remaining > 0) {
        if (cancelled && cancelled())
            return failure(QStringLiteral("cancelled"), QStringLiteral("Tela ZIP 解压已取消。"));
        const qint64 wanted = std::min<qint64>(remaining, buffer.size());
        const qint64 read = archive.read(buffer.data(), wanted);
        if (read != wanted)
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 条目数据不完整。"));
        if (output.write(buffer.constData(), read) != read)
            return failure(QStringLiteral("io_error"),
                QStringLiteral("无法写入 Tela ZIP 条目。"));
        crc = crc32(crc, reinterpret_cast<const Bytef*>(buffer.constData()),
            static_cast<uInt>(read));
        remaining -= read;
    }
    if (crc != entry.crc)
        return failure(QStringLiteral("unsafe_archive"),
            QStringLiteral("Tela ZIP 条目 CRC 校验失败。"));
    return {};
}

TelaError writeDeflated(QFile& archive, const ZipEntry& entry, QFile& output,
    TelaCancelled cancelled)
{
    z_stream stream{};
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK)
        return failure(QStringLiteral("archive_error"),
            QStringLiteral("无法初始化 Tela ZIP 解压器。"));
    struct Guard {
        z_stream* stream;
        ~Guard() { inflateEnd(stream); }
    } guard{&stream};

    QByteArray input(64 * 1024, Qt::Uninitialized);
    QByteArray buffer(64 * 1024, Qt::Uninitialized);
    qint64 consumed = 0;
    qint64 produced = 0;
    quint32 crc = crc32(0L, Z_NULL, 0);
    while (true) {
        if (cancelled && cancelled())
            return failure(QStringLiteral("cancelled"), QStringLiteral("Tela ZIP 解压已取消。"));
        if (stream.avail_in == 0 && consumed < entry.compressedSize) {
            const qint64 wanted = std::min<qint64>(
                entry.compressedSize - consumed, input.size());
            const qint64 read = archive.read(input.data(), wanted);
            if (read != wanted)
                return failure(QStringLiteral("unsafe_archive"),
                    QStringLiteral("Tela ZIP 压缩数据不完整。"));
            consumed += read;
            stream.next_in = reinterpret_cast<Bytef*>(input.data());
            stream.avail_in = static_cast<uInt>(read);
        }
        stream.next_out = reinterpret_cast<Bytef*>(buffer.data());
        stream.avail_out = static_cast<uInt>(buffer.size());
        const int result = inflate(&stream, Z_NO_FLUSH);
        const qint64 written = buffer.size() - stream.avail_out;
        if (written > 0) {
            if (produced + written > entry.uncompressedSize)
                return failure(QStringLiteral("unsafe_archive"),
                    QStringLiteral("Tela ZIP 条目展开大小超出声明。"));
            if (output.write(buffer.constData(), written) != written)
                return failure(QStringLiteral("io_error"),
                    QStringLiteral("无法写入 Tela ZIP 条目。"));
            crc = crc32(crc, reinterpret_cast<const Bytef*>(buffer.constData()),
                static_cast<uInt>(written));
            produced += written;
        }
        if (result == Z_STREAM_END) {
            if (stream.avail_in != 0 || consumed != entry.compressedSize)
                return failure(QStringLiteral("unsafe_archive"),
                    QStringLiteral("Tela ZIP 压缩条目包含尾随数据。"));
            break;
        }
        if (result != Z_OK && result != Z_BUF_ERROR)
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 压缩数据损坏。"));
        if (result == Z_BUF_ERROR
            && stream.avail_in == 0 && consumed >= entry.compressedSize)
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 压缩数据不完整。"));
    }
    if (produced != entry.uncompressedSize || crc != entry.crc)
        return failure(QStringLiteral("unsafe_archive"),
            QStringLiteral("Tela ZIP 条目校验失败。"));
    return {};
}

TelaError extractEntry(QFile& archive, const ZipEntry& entry, const QString& target,
    TelaCancelled cancelled)
{
    const QString destination = QDir(target).filePath(entry.name);
    const QString normalizedTarget = QDir::cleanPath(QFileInfo(target).absoluteFilePath());
    const QString normalizedDestination = QDir::cleanPath(QFileInfo(destination).absoluteFilePath());
    const QString prefix = normalizedTarget + QLatin1Char('/');
    if (!normalizedDestination.startsWith(prefix, Qt::CaseInsensitive))
        return failure(QStringLiteral("unsafe_archive"),
            QStringLiteral("Tela ZIP 路径越界。"));
    if (entry.directory) {
        if (!QDir().mkpath(destination))
            return failure(QStringLiteral("io_error"),
                QStringLiteral("无法创建 Tela ZIP 目录。"));
        return {};
    }
    if (!QDir().mkpath(QFileInfo(destination).absolutePath()))
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法创建 Tela ZIP 文件目录。"));
    if (!archive.seek(entry.localOffset))
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法定位 Tela ZIP 条目。"));
    QByteArray local;
    if (!readExact(archive, &local, 30) || readU32(local, 0) != 0x04034b50)
        return failure(QStringLiteral("unsafe_archive"),
            QStringLiteral("Tela ZIP 本地条目头损坏。"));
    const quint16 nameLength = readU16(local, 26);
    const quint16 extraLength = readU16(local, 28);
    QByteArray localName;
    if (!readExact(archive, &localName, nameLength))
        return failure(QStringLiteral("unsafe_archive"),
            QStringLiteral("Tela ZIP 本地条目名不完整。"));
    if (localName != entry.rawName)
        return failure(QStringLiteral("unsafe_archive"),
            QStringLiteral("Tela ZIP 本地条目名不一致。"));
    if (extraLength > 0) {
        QByteArray extra;
        if (!readExact(archive, &extra, extraLength))
            return failure(QStringLiteral("unsafe_archive"),
                QStringLiteral("Tela ZIP 本地条目扩展字段不完整。"));
    }
    QFile output(destination);
    if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法创建 Tela ZIP 条目文件。"));
    TelaError error;
    if (entry.method == 0)
        error = writeStored(archive, entry, output, cancelled);
    else
        error = writeDeflated(archive, entry, output, cancelled);
    if (!output.flush())
        error = failure(QStringLiteral("io_error"),
            QStringLiteral("无法刷新 Tela ZIP 条目文件。"));
    output.close();
    if (!error.ok)
        QFile::remove(destination);
    return error;
}

} // namespace

TelaError extractZipArchive(const QString& archivePath, const QString& target,
    TelaCancelled cancelled)
{
    if (!QFileInfo(archivePath).isFile())
        return failure(QStringLiteral("archive_missing"),
            QStringLiteral("Tela ZIP 文件不存在。"));
    if (auto error = TelaPathPolicy::ensureNoReparse(archivePath); !error.ok)
        return error;
    if (auto error = TelaPathPolicy::ensureDirectory(target); !error.ok)
        return error;
    QFile archive(archivePath);
    if (!archive.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("io_error"), QStringLiteral("无法打开 Tela ZIP 文件。"));
    QVector<ZipEntry> entries;
    if (auto error = readDirectory(archive, &entries); !error.ok)
        return error;
    for (const ZipEntry& entry : entries) {
        if (cancelled && cancelled())
            return failure(QStringLiteral("cancelled"), QStringLiteral("Tela ZIP 解压已取消。"));
        if (auto error = extractEntry(archive, entry, target, cancelled); !error.ok)
            return error;
    }
    return {};
}

} // namespace cj::tela::detail
