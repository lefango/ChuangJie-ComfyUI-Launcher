#pragma once

#include <QJsonObject>
#include <QString>

namespace cj::config {

QJsonObject load(const QString& path);
QJsonObject save(const QString& path, const QJsonObject& settings);
QJsonObject save(
    const QString& path,
    const QJsonObject& settings,
    const QString& expectedRevision);

} // namespace cj::config
