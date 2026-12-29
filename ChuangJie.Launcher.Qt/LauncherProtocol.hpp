#pragma once

#include <QByteArray>
#include <QString>
#include <QVariantMap>

namespace LauncherProtocol {
[[nodiscard]] bool isAllowedCommand(const QString& command) noexcept;
[[nodiscard]] qsizetype maximumMessageBytes(const QString& command) noexcept;
[[nodiscard]] bool parseEnvelope(const QByteArray& json, QString& command, QVariantMap& payload, QString& error);
}
