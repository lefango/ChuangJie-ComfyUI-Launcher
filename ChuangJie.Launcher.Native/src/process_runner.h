#pragma once

#include <QJsonObject>

namespace cj::process {

QJsonObject prepare(const QJsonObject& request);

QJsonObject run(const QJsonObject& request);
QJsonObject cancel(const QJsonObject& request);
QJsonObject read(const QJsonObject& request);

} // namespace cj::process
