#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace cj::launch_control {

using ProgressCallback = std::function<void(const QJsonObject&)>;
using CancelledCallback = std::function<bool()>;

QStringList operations();
QJsonObject invoke(
    const QString& operation,
    const QJsonObject& input,
    ProgressCallback progress = {},
    CancelledCallback cancelled = {});
QJsonObject invoke(
    const QJsonObject& request,
    ProgressCallback progress = {},
    CancelledCallback cancelled = {});

} // namespace cj::launch_control
