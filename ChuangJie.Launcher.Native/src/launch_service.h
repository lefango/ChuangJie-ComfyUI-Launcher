#pragma once

#include <QJsonObject>

namespace cj::launch {

QJsonObject start(const QJsonObject& request);
QJsonObject status(const QJsonObject& request);
QJsonObject logs(const QJsonObject& request);
QJsonObject stop(const QJsonObject& request);
QJsonObject release(const QJsonObject& request);

} // namespace cj::launch
