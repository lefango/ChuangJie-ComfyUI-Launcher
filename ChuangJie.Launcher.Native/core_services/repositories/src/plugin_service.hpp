#pragma once

#include "repository_internal.hpp"

#include <QJsonObject>
#include <QString>

namespace cj::repositories::detail {

QJsonObject pluginDispatch(const RepositoryHooks& hooks, const QString& operation,
    const QJsonObject& request);

} // namespace cj::repositories::detail
