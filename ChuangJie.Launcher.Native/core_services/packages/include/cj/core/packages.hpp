#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace cj::packages {

using ProgressCallback = std::function<void(const QJsonObject&)>;
using CancelledCallback = std::function<bool()>;
using LogCallback = std::function<void(const QString&)>;

QStringList operations();

QJsonObject invoke(const QString& operation, const QJsonObject& request,
    ProgressCallback progress = {}, CancelledCallback cancelled = {}, LogCallback log = {});
QJsonObject invoke(const QJsonObject& request,
    ProgressCallback progress = {}, CancelledCallback cancelled = {}, LogCallback log = {});

} // namespace cj::packages
