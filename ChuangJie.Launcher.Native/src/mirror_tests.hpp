#pragma once

#include <QJsonObject>

#include <atomic>
#include <memory>

namespace cj::native {

QJsonObject testMirrors(const QJsonObject& payload, const QJsonObject& network,
                        const std::shared_ptr<std::atomic_bool>& cancelled);

} // namespace cj::native
