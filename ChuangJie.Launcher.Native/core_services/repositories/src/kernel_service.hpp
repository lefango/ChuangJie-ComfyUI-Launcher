#pragma once

#include "repository_internal.hpp"

#include <QHash>
#include <QJsonObject>
#include <QString>

namespace cj::repositories::detail {

QJsonObject kernelDispatch(const RepositoryHooks& hooks, const QString& operation,
    const QJsonObject& request);

void applyReleaseFeed(const QByteArray& atomXml, QHash<QString, QString>* publishedDates);

} // namespace cj::repositories::detail
