#pragma once

#include <QString>

namespace cj::bootstrap::detail {

bool pathExistsNoFollow(const QString& path);
bool isReparsePoint(const QString& path);
bool removeTreeNoFollow(const QString& path);
bool ensureManagedDirectory(const QString& path);
QString sha256File(const QString& path, bool* ok = nullptr);

} // namespace cj::bootstrap::detail
