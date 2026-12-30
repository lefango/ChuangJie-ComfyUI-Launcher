#pragma once

#include <QByteArray>
#include <QProcess>
#include <QString>

#include <functional>

namespace cj::sharing {

struct PreviewResult {
    QByteArray bytes;
    QString mimeType;
    QString error;
    bool ok() const { return error.isEmpty() && !bytes.isEmpty(); }
};

using PreviewConverter = std::function<PreviewResult(const QString& sourcePath, const QString& extension)>;

PreviewResult defaultPreviewConverter(const QString& sourcePath, const QString& extension);

} // namespace cj::sharing
