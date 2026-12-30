#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace cj::bootstrap {

using ProgressCallback = std::function<void(const QJsonObject&)>;
using CancelledCallback = std::function<bool()>;
using LogCallback = std::function<void(const QString&)>;

QStringList operations();

QJsonObject invoke(
    const QString& operation,
    const QJsonObject& request,
    ProgressCallback progress = {},
    CancelledCallback cancelled = {},
    LogCallback log = {});

QJsonObject invoke(
    const QJsonObject& request,
    ProgressCallback progress = {},
    CancelledCallback cancelled = {},
    LogCallback log = {});

// Registers the first-install/environment-create workflow executor with the
// environment module. Applications should call this once during startup.
void registerEnvironmentExecutor();
void clearEnvironmentExecutor();

} // namespace cj::bootstrap
