#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace cj::sharing {

struct ZipEntrySource {
    QString name;
    QString filePath;
    qint64 size = 0;
};

struct ZipError {
    QString code;
    QString message;

    bool ok() const { return code.isEmpty(); }
};

class ZipWriter final {
public:
    static quint32 crc32(const QByteArray& bytes, quint32 initial = 0);
    static ZipError writeStored(const QString& outputPath, const QVector<ZipEntrySource>& entries);
};

} // namespace cj::sharing
