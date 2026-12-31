#pragma once

#include <QStringList>

namespace cj::native {

// Only the desktop envelope uses the page payloads. Direct ABI calls keep
// the underlying services' explicit profile and path contracts.
inline const QStringList& desktopCommands()
{
    static const QStringList commands = {
        QStringLiteral("environment.check"), QStringLiteral("environment.create"),
        QStringLiteral("environment.exportSnapshot"), QStringLiteral("environment.testMirror"),
        QStringLiteral("mirrors.test"),
        QStringLiteral("packages.refresh"), QStringLiteral("packages.install"),
        QStringLiteral("packages.installCore"), QStringLiteral("packages.uninstall"),
        QStringLiteral("packages.installRequirements"), QStringLiteral("packages.installTorch"),
        QStringLiteral("packages.installWheel"),
        QStringLiteral("components.refresh"), QStringLiteral("components.install"),
        QStringLiteral("components.package"), QStringLiteral("components.rollback"),
        QStringLiteral("patches.refresh"), QStringLiteral("patches.update"),
        QStringLiteral("kernel.refresh"), QStringLiteral("kernel.switch"),
        QStringLiteral("kernel.installFirst"),
        QStringLiteral("plugins.refresh"), QStringLiteral("plugins.install"),
        QStringLiteral("plugins.enable"), QStringLiteral("plugins.disable"),
        QStringLiteral("plugins.update"), QStringLiteral("plugins.switch"),
        QStringLiteral("plugins.uninstall"), QStringLiteral("plugins.confirmSwitch"),
        QStringLiteral("attention.check"), QStringLiteral("attention.install"),
    };
    return commands;
}

} // namespace cj::native
