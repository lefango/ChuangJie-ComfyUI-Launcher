#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace LauncherProtocol {
[[nodiscard]] const QStringList& allCommands();
[[nodiscard]] bool isAllowedCommand(const QString& command) noexcept;
[[nodiscard]] qsizetype maximumMessageBytes(const QString& command) noexcept;
[[nodiscard]] bool parseEnvelope(const QByteArray& json, QString& command, QVariantMap& payload, QString& error);
}
