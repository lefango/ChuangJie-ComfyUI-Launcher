#include "LauncherProtocol.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSet>

namespace LauncherProtocol {
namespace {
const QStringList& allowedCommands()
{
    static const QStringList commands = {
        QStringLiteral("window.minimize"), QStringLiteral("window.maximize"), QStringLiteral("window.close"), QStringLiteral("window.drag"),
        QStringLiteral("progress.cancel"), QStringLiteral("components.refresh"), QStringLiteral("components.install"), QStringLiteral("components.package"), QStringLiteral("components.rollback"),
        QStringLiteral("attention.check"), QStringLiteral("attention.install"), QStringLiteral("launcher.start"), QStringLiteral("launcher.stop"), QStringLiteral("launcher.checkUpdate"), QStringLiteral("launcher.openComfy"), QStringLiteral("device.status"),
        QStringLiteral("folder.open"), QStringLiteral("settings.setTheme"), QStringLiteral("settings.setValue"), QStringLiteral("settings.reset"), QStringLiteral("settings.openData"), QStringLiteral("settings.showLaunchCommand"),
        QStringLiteral("environment.check"), QStringLiteral("environment.add"), QStringLiteral("environment.create"), QStringLiteral("environment.select"), QStringLiteral("environment.save"), QStringLiteral("environment.remove"), QStringLiteral("environment.exportSnapshot"), QStringLiteral("environment.testMirror"),
        QStringLiteral("packages.refresh"), QStringLiteral("packages.install"), QStringLiteral("packages.installCore"), QStringLiteral("packages.uninstall"), QStringLiteral("packages.installRequirements"), QStringLiteral("packages.installTorch"), QStringLiteral("packages.installWheel"),
        QStringLiteral("patches.refresh"), QStringLiteral("patches.update"), QStringLiteral("kernel.installFirst"), QStringLiteral("kernel.refresh"), QStringLiteral("kernel.switch"),
        QStringLiteral("plugins.refresh"), QStringLiteral("plugins.install"), QStringLiteral("plugins.enable"), QStringLiteral("plugins.disable"), QStringLiteral("plugins.update"), QStringLiteral("plugins.switch"), QStringLiteral("plugins.uninstall"), QStringLiteral("plugins.confirmSwitch"), QStringLiteral("plugins.cancelSwitch"),
        QStringLiteral("console.clear"), QStringLiteral("console.save"), QStringLiteral("console.cancel"), QStringLiteral("console.stop"), QStringLiteral("extensions.refresh"), QStringLiteral("extensions.open"), QStringLiteral("extensions.execute"), QStringLiteral("extensions.cancel"),
        QStringLiteral("lora.request"), QStringLiteral("models.move"), QStringLiteral("mirrors.save"), QStringLiteral("mirrors.test"), QStringLiteral("materials.request"), QStringLiteral("output.request"), QStringLiteral("shares.request"),
        QStringLiteral("ai.configs.get"), QStringLiteral("ai.configs.save"), QStringLiteral("ai.models.list"), QStringLiteral("ai.config.test"), QStringLiteral("ai.chat"),
        QStringLiteral("ai.agents.list"), QStringLiteral("ai.agents.get"), QStringLiteral("ai.agents.save"),
        QStringLiteral("ai.agents.delete"), QStringLiteral("ai.agents.message"),
        QStringLiteral("ai.agents.importLocalStorage"), QStringLiteral("ai.agents.exportLocalStorage"),
        QStringLiteral("ai.templates.list"), QStringLiteral("ai.templates.save"), QStringLiteral("ai.templates.delete"),
        QStringLiteral("tela.status"), QStringLiteral("tela.models"), QStringLiteral("tela.assets"), QStringLiteral("tela.render"), QStringLiteral("tela.cancel"), QStringLiteral("tela.checkUpdates"), QStringLiteral("tela.installVersion"), QStringLiteral("tela.importAsset"), QStringLiteral("tela.favoriteOutput")
    };
    return commands;
}
const QSet<QString>& allowedCommandSet()
{
    static const QSet<QString> commands(allowedCommands().cbegin(), allowedCommands().cend());
    return commands;
}
bool validDepth(const QJsonValue& value, int depth)
{
    if (!value.isArray() && !value.isObject()) return true;
    if (depth > 12) return false;
    if (value.isArray()) {
        for (const QJsonValue& child : value.toArray()) if (!validDepth(child, depth + 1)) return false;
    } else if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) if (!validDepth(it.value(), depth + 1)) return false;
    }
    return true;
}
}
const QStringList& allCommands() { return allowedCommands(); }
bool isAllowedCommand(const QString& command) noexcept { return allowedCommandSet().contains(command); }
qsizetype maximumMessageBytes(const QString& command) noexcept
{
    if (command == QStringLiteral("materials.request") || command == QStringLiteral("shares.request")) return 96 * 1024 * 1024;
    if (command == QStringLiteral("lora.request")) return 4 * 1024 * 1024;
    if (command == QStringLiteral("ai.agents.importLocalStorage")
        || command == QStringLiteral("ai.agents.exportLocalStorage")) return 16 * 1024 * 1024;
    if (command.startsWith(QStringLiteral("ai.agents."))
        || command.startsWith(QStringLiteral("ai.templates."))) return 4 * 1024 * 1024;
    if (command == QStringLiteral("ai.configs.save") || command == QStringLiteral("ai.chat") || command == QStringLiteral("tela.render")) return 256 * 1024;
    return 16 * 1024;
}
bool parseEnvelope(const QByteArray& json, QString& command, QVariantMap& payload, QString& error)
{
    if (json.size() > 96 * 1024 * 1024) { error = QStringLiteral("页面操作消息超过长度上限。"); return false; }
    if (json.trimmed().isEmpty()) { error = QStringLiteral("页面操作消息为空。"); return false; }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) { error = QStringLiteral("页面操作消息必须是有效的 JSON 对象。"); return false; }
    const QJsonObject envelope = document.object();
    if (envelope.size() > 2 || !envelope.contains(QStringLiteral("command")) || (envelope.contains(QStringLiteral("payload")) && !envelope.value(QStringLiteral("payload")).isObject())) {
        error = QStringLiteral("页面操作消息格式无效。"); return false;
    }
    for (auto it = envelope.begin(); it != envelope.end(); ++it) {
        if (it.key() != QStringLiteral("command") && it.key() != QStringLiteral("payload")) { error = QStringLiteral("页面操作消息包含未声明字段。"); return false; }
    }
    if (!envelope.value(QStringLiteral("command")).isString()) { error = QStringLiteral("页面操作消息缺少有效命令。"); return false; }
    command = envelope.value(QStringLiteral("command")).toString();
    if (!isAllowedCommand(command)) { error = QStringLiteral("页面操作命令未授权。"); return false; }
    if (json.size() > maximumMessageBytes(command)) { error = QStringLiteral("页面操作消息超过该命令的长度上限。"); return false; }
    if (!validDepth(QJsonValue(envelope), 1)) { error = QStringLiteral("页面操作消息嵌套过深。"); return false; }
    payload = envelope.value(QStringLiteral("payload")).toObject().toVariantMap();
    error.clear();
    return true;
}
}
