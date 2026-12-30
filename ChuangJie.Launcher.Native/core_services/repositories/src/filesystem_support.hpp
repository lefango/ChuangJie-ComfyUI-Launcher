#pragma once

#include <QString>

namespace cj::repositories::detail {

bool pathExistsNoFollow(const QString& path);
bool isReparsePoint(const QString& path);
bool removeTreeNoFollow(const QString& path);

} // namespace cj::repositories::detail
