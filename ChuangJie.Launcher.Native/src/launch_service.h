#pragma once

#include <QJsonObject>

#include <functional>

namespace cj::launch {

using CancelledCallback = std::function<bool()>;

QJsonObject start(
    const QJsonObject& request,
    CancelledCallback cancelled = {});
QJsonObject status(const QJsonObject& request);
QJsonObject logs(const QJsonObject& request);
QJsonObject stop(const QJsonObject& request);
QJsonObject release(const QJsonObject& request);

} // namespace cj::launch
