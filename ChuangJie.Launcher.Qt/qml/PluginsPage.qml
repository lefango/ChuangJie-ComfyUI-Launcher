pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Item {
    id: page
    objectName: "pluginsPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string currentRoute: "plugins"
    property bool active: false
    signal navigate(string route)
    signal notify(string message)

    property string repository: ""
    property string pendingPlugin: ""
    property string pendingSignature: ""
    property string pendingEnvironmentKey: ""
    property string pendingRequestId: ""
    property int versionRequestSequence: 0
    property string pluginError: ""
    property bool pendingReceived: false
    property bool loadingVersions: false
    property var versionItems: []
    property string selectedRevision: ""
    property string refreshRequestId: ""
    property bool refreshing: false
    property string actionRequestId: ""
    property string actionCommand: ""
    property bool actionRunning: false
    property string actionPlugin: ""
    property string pluginNotice: ""
    property var pluginOverride: []
    property string pluginOverrideProfile: ""
    property bool hasPluginOverride: false
    property string settingRequestId: ""
    property bool settingSaving: false

    readonly property string environmentKey: JSON.stringify([
        String(launcherState.currentProfileId || ""),
        launcherState.environment ? String(launcherState.environment.comfyPath || "") : "",
        launcherState.environment ? String(launcherState.environment.pythonPath || "") : "",
        launcherState.environment ? String(launcherState.environment.gitPath || "") : ""
    ])
    readonly property bool blocked: launcherState.environmentBlocked
    readonly property bool dialogOpen: loadingVersions || versionItems.length > 0
    readonly property bool busy: refreshing || actionRunning || loadingVersions
                                || pendingPlugin.length > 0
    readonly property var sortedPlugins: {
        const source = hasPluginOverride && pluginOverrideProfile === launcherState.currentProfileId
                ? pluginOverride
                : launcherState.plugins
        const items = launcherState.asList(source).slice()
        items.sort(function(left, right) {
            const leftRequired = page.isRequiredPlugin(left) ? 1 : 0
            const rightRequired = page.isRequiredPlugin(right) ? 1 : 0
            if (leftRequired !== rightRequired) return rightRequired - leftRequired
            return page.pluginName(left).localeCompare(page.pluginName(right))
        })
        return items
    }
    readonly property int enabledCount: {
        let count = 0
        for (let index = 0; index < sortedPlugins.length; ++index)
            if (sortedPlugins[index] && sortedPlugins[index].enabled) count += 1
        return count
    }

    function pluginName(plugin) {
        if (!plugin) return ""
        return String(plugin.displayName || String(plugin.name || "").replace(/\.disabled$/i, ""))
    }
    function isRequiredPlugin(plugin) {
        if (!plugin) return false
        const required = String(launcherState.requiredPluginName || "ComfyUI-ChuangJie").toLowerCase()
        const rawName = String(plugin.name || "").replace(/\.disabled$/i, "").toLowerCase()
        return pluginName(plugin).toLowerCase() === required || rawName === required
    }
    function pluginSignature(plugin) {
        if (!plugin) return ""
        return JSON.stringify([plugin.name, plugin.enabled, plugin.isGit, plugin.remote])
    }
    function requestKey(prefix) {
        return prefix + "-" + Date.now() + "-" + Math.floor(Math.random() * 1000000000)
    }
    function selectedVersionItem() {
        for (let index = 0; index < versionItems.length; ++index) {
            if (String(versionItems[index].name || "") === selectedRevision)
                return versionItems[index]
        }
        return null
    }
    function currentPlugin(name) {
        for (let index = 0; index < sortedPlugins.length; ++index) {
            if (String(sortedPlugins[index].name || "") === name) return sortedPlugins[index]
        }
        return null
    }
    function fmtDate(value) {
        if (!value) return "—"
        const date = new Date(String(value))
        if (Number.isNaN(date.getTime())) return String(value)
        const pad = function(number) { return String(number).padStart(2, "0") }
        return date.getFullYear() + "-" + pad(date.getMonth() + 1) + "-" + pad(date.getDate())
                + " " + pad(date.getHours()) + ":" + pad(date.getMinutes())
    }
    function closeVersions(sendCancel) {
        const hadRequest = pendingPlugin.length > 0
        const pluginToCancel = pendingPlugin
        pendingPlugin = ""
        pendingSignature = ""
        pendingEnvironmentKey = ""
        pendingRequestId = ""
        pendingReceived = false
        loadingVersions = false
        versionItems = []
        selectedRevision = ""
        if (sendCancel === true && hadRequest) {
            const payload = { "profileId": launcherState.currentProfileId }
            if (pluginToCancel.length > 0) payload.plugin = pluginToCancel
            adapter.sendCommand("plugins.cancelSwitch", payload)
        }
    }
    function refreshIfActive() {
        if (!active || blocked || refreshing || actionRunning || pendingPlugin.length > 0) return
        pluginError = ""
        pluginNotice = ""
        refreshing = true
        refreshRequestId = requestKey("plugins-refresh")
        if (!adapter.sendCommand("plugins.refresh", {
            "profileId": launcherState.currentProfileId,
            "requestId": refreshRequestId
        })) {
            refreshing = false
            refreshRequestId = ""
            pluginError = "未能提交插件列表刷新请求。"
        }
    }
    function runAction(action, plugin) {
        if (!active || blocked || busy || settingSaving) return
        if (plugin && isRequiredPlugin(plugin) && action === "uninstall") {
            notify("创界插件是启动器必需组件，不能卸载。")
            return
        }
        if (action === "install" && repository.trim().length === 0) {
            notify("请输入插件仓库地址。")
            return
        }
        if (plugin && pluginSignature(currentPlugin(String(plugin.name || ""))) !== pluginSignature(plugin)) {
            notify("插件状态已变化，请重新选择。")
            return
        }
        const payload = action === "install"
                ? { "repository": repository.trim() }
                : { "plugin": String(plugin ? plugin.name : "") }
        if (action !== "install" && String(payload.plugin || "").trim().length === 0) {
            notify("插件名称为空，请刷新列表后重试。")
            return
        }
        pluginError = ""
        pluginNotice = ""
        actionPlugin = String(plugin ? plugin.name : "")
        actionCommand = "plugins." + action
        actionRequestId = requestKey("plugins-" + action)
        actionRunning = true
        payload.profileId = launcherState.currentProfileId
        payload.requestId = actionRequestId
        if (!adapter.sendCommand(actionCommand, payload)) {
            actionRunning = false
            actionCommand = ""
            actionRequestId = ""
            actionPlugin = ""
            pluginError = "未能提交插件操作。"
        }
    }
    function setAutoUpdate(value) {
        if (!active || blocked || busy || settingSaving) return
        settingRequestId = requestKey("plugins-auto-update")
        settingSaving = true
        pluginError = ""
        if (!adapter.sendCommand("settings.setValue", {
            "scope": "app",
            "name": "autoUpdatePlugins",
            "value": value,
            "editId": settingRequestId
        })) {
            settingRequestId = ""
            settingSaving = false
            pluginError = "未能保存插件自动更新设置。"
        }
    }
    function requestVersions(plugin) {
        if (!active || blocked || !plugin || !plugin.isGit || busy || settingSaving) return
        if (String(plugin.name || "").trim().length === 0) {
            pluginError = "插件名称为空，请刷新列表后重试。"
            return
        }
        pendingPlugin = String(plugin.name || "")
        pendingSignature = pluginSignature(plugin)
        pendingEnvironmentKey = environmentKey
        pendingRequestId = "plugins-switch-" + Date.now() + "-" + (++versionRequestSequence)
        pluginError = ""
        pendingReceived = false
        loadingVersions = true
        versionItems = []
        selectedRevision = ""
        if (!adapter.sendCommand("plugins.switch", {
            "plugin": pendingPlugin,
            "requestId": pendingRequestId,
            "profileId": launcherState.currentProfileId
        })) {
            closeVersions(false)
            pluginError = "未能读取插件版本列表。"
        }
    }
    function confirmVersion() {
        if (!active || blocked || busy || settingSaving
                || pendingPlugin.length === 0 || selectedRevision.length === 0) return
        const choice = selectedVersionItem()
        if (!choice || String(choice.name || "") !== selectedRevision) {
            pluginError = "所选插件版本不在当前列表中，请重新选择。"
            return
        }
        const plugin = currentPlugin(pendingPlugin)
        if (!plugin || pluginSignature(plugin) !== pendingSignature
                || pendingEnvironmentKey !== environmentKey) {
            closeVersions(true)
            notify("插件状态已变化，请重新选择。")
            return
        }
        const pluginName = pendingPlugin
        const revision = selectedRevision
        actionCommand = "plugins.confirmSwitch"
        actionRequestId = requestKey("plugins-confirm-switch")
        actionRunning = true
        pluginError = ""
        pluginNotice = ""
        if (adapter.sendCommand("plugins.confirmSwitch", {
            "plugin": pluginName,
            "revision": revision,
            "profileId": launcherState.currentProfileId,
            "requestId": actionRequestId
        })) {
            closeVersions(false)
        } else {
            actionRunning = false
            actionCommand = ""
            actionRequestId = ""
            pluginError = "未能提交插件版本切换请求。"
        }
    }

    onActiveChanged: {
        if (!active) closeVersions(true)
        else Qt.callLater(refreshIfActive)
    }
    onEnvironmentKeyChanged: {
        pluginError = ""
        pluginNotice = ""
        hasPluginOverride = false
        pluginOverride = []
        pluginOverrideProfile = ""
        actionRunning = false
        actionCommand = ""
        actionRequestId = ""
        actionPlugin = ""
        settingRequestId = ""
        settingSaving = false
        refreshing = false
        refreshRequestId = ""
        if (pendingPlugin.length > 0) {
            closeVersions(true)
            notify("环境已变化，请重新选择插件版本。")
        }
        if (active) Qt.callLater(refreshIfActive)
    }
    Component.onCompleted: {
        if (active) Qt.callLater(refreshIfActive)
    }

    Connections {
        target: page.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            const command = String(event.command || "")
            const requestId = String(event.requestId || "")
            if (type === "plugins") {
                if (event.profileId && String(event.profileId) !== page.launcherState.currentProfileId)
                    return
                if (page.refreshRequestId.length > 0
                        && (!requestId || requestId === page.refreshRequestId)
                        && (!command || command === "plugins.refresh")) {
                    const failed = event.ok === false
                    page.refreshing = false
                    page.refreshRequestId = ""
                    page.pluginError = failed
                            ? String(event.message || "刷新插件列表失败。") : ""
                    page.pluginNotice = failed
                            ? "" : String(event.message || "插件列表已刷新。")
                }
                if (page.actionRequestId.length > 0
                        && (!requestId || requestId === page.actionRequestId
                            || command === page.actionCommand)) {
                    const failed = event.ok === false
                    page.actionRunning = false
                    page.actionCommand = ""
                    page.actionRequestId = ""
                    page.actionPlugin = ""
                    page.pluginError = failed ? String(event.message || "插件操作失败。") : ""
                    page.pluginNotice = failed ? "" : String(event.message || "插件操作已完成。")
                }
                if (event.plugins !== undefined && event.plugins !== null && event.ok !== false) {
                    page.pluginOverride = page.launcherState.asList(event.plugins)
                    page.pluginOverrideProfile = page.launcherState.currentProfileId
                    page.hasPluginOverride = true
                }
                return
            }
            if (type === "pluginResult") {
                if (event.profileId && String(event.profileId) !== page.launcherState.currentProfileId)
                    return
                if (page.actionRequestId.length > 0
                        && (!requestId || requestId === page.actionRequestId
                            || command === page.actionCommand)) {
                    const failed = event.ok === false
                    page.actionRunning = false
                    page.actionCommand = ""
                    page.actionRequestId = ""
                    page.actionPlugin = ""
                    page.pluginError = failed ? String(event.message || "插件操作失败。") : ""
                    page.pluginNotice = failed ? "" : String(event.message || "插件操作已完成。")
                }
                return
            }
            if (type === "toast" && page.pendingRequestId.length > 0
                    && page.pendingPlugin.length > 0
                    && !command
                    && requestId === page.pendingRequestId) {
                page.closeVersions(false)
                page.pluginError = String(event.message || "读取插件版本列表失败。")
                return
            }
            if (type === "settingSaved" || type === "settingRejected") {
                if (page.settingRequestId.length > 0 && event.editId === page.settingRequestId) {
                    const failed = type === "settingRejected"
                    page.settingRequestId = ""
                    page.settingSaving = false
                    page.pluginError = failed ? String(event.message || "保存插件自动更新设置失败。") : ""
                    page.pluginNotice = failed ? "" : String(event.message || "插件自动更新设置已保存。")
                }
                return
            }
            if (type === "toast"
                    && (command.startsWith("plugins.")
                        || (page.actionRequestId.length > 0
                            && requestId === page.actionRequestId)
                        || (page.refreshRequestId.length > 0
                            && requestId === page.refreshRequestId)
                        || (page.pendingRequestId.length > 0
                            && requestId === page.pendingRequestId))) {
                const failed = String(event.severity || "") !== "info"
                if (page.pendingRequestId.length > 0 && page.pendingPlugin.length > 0
                        && (command === "plugins.switch"
                            || (!command && requestId === page.pendingRequestId))
                        && (!requestId || requestId === page.pendingRequestId)) {
                    page.closeVersions(false)
                    page.pluginError = String(event.message || "读取插件版本列表失败。")
                    return
                }
                if (command === "plugins.cancelSwitch") return
                if (page.actionRequestId.length > 0
                        && (!requestId || requestId === page.actionRequestId
                            || command === page.actionCommand)) {
                    page.actionRunning = false
                    page.actionCommand = ""
                    page.actionRequestId = ""
                    page.actionPlugin = ""
                    page.pluginError = failed ? String(event.message || "插件操作失败。") : ""
                    page.pluginNotice = failed ? "" : String(event.message || "插件操作已完成。")
                    return
                }
                if (page.refreshRequestId.length > 0
                        && (!requestId || requestId === page.refreshRequestId
                            || command === "plugins.refresh")) {
                    page.refreshing = false
                    page.refreshRequestId = ""
                    page.pluginError = failed ? String(event.message || "刷新插件列表失败。") : ""
                    page.pluginNotice = failed ? "" : String(event.message || "插件列表已刷新。")
                    return
                }
                return
            }
            if (type === "toast" && page.settingSaving && page.settingRequestId.length > 0
                    && (!requestId || requestId === page.settingRequestId)
                    && (command.length === 0 || command === "settings.setValue")) {
                const failed = String(event.severity || "") !== "info"
                page.settingRequestId = ""
                page.settingSaving = false
                page.pluginError = failed ? String(event.message || "保存插件自动更新设置失败。") : ""
                page.pluginNotice = failed ? "" : String(event.message || "插件自动更新设置已保存。")
                return
            }
            if (page.actionRunning && page.actionPlugin.length > 0
                    && type !== "snapshot" && type !== "progress" && type !== "log"
                    && type !== "plugins" && type !== "pluginVersions") {
                if (requestId && requestId !== page.actionRequestId) return
                if (type === "toast" || command.startsWith("plugins.")) {
                    const failed = type === "toast"
                            ? String(event.severity || "") !== "info"
                            : event.ok === false
                    page.actionRunning = false
                    page.actionCommand = ""
                    page.actionRequestId = ""
                    page.actionPlugin = ""
                    page.pluginError = failed ? String(event.message || "插件操作失败。") : ""
                    page.pluginNotice = failed ? "" : String(event.message || "插件操作已完成。")
                    return
                }
            }
            if (type !== "pluginVersions") return
            if (page.pendingPlugin.length === 0 || page.pendingReceived) return
            if (!page.active || page.pendingEnvironmentKey !== page.environmentKey) return
            if (requestId && requestId !== page.pendingRequestId) return
            if (event.profileId && event.profileId !== page.launcherState.currentProfileId) return
            if (event.ok === false) {
                page.closeVersions(false)
                page.pluginError = String(event.message || "读取插件版本列表失败。")
                return
            }
            if (String(event.plugin || "") !== page.pendingPlugin) return
            const plugin = page.currentPlugin(page.pendingPlugin)
            if (!plugin || page.pluginSignature(plugin) !== page.pendingSignature) {
                page.closeVersions(true)
                page.notify("插件状态已变化，请重新选择。")
                return
            }
            page.pendingReceived = true
            page.loadingVersions = false
            const rawItems = event.versions !== undefined && event.versions !== null
                    ? page.launcherState.asList(event.versions)
                    : page.launcherState.asList(event.references)
            const items = rawItems
                    ? rawItems.filter(function(item) {
                          return item && typeof item.name === "string" && item.name.trim().length > 0
                      })
                    : []
            if (items.length === 0) {
                page.closeVersions(true)
                page.notify("没有可切换的插件版本。")
                return
            }
            let initial = items[0].name
            for (let index = 0; index < items.length; ++index) {
                if (items[index].isCurrent === true) {
                    initial = items[index].name
                    break
                }
            }
            page.versionItems = items
            page.selectedRevision = String(initial)
        }
    }

    ScrollView {
        id: pageScroll
        anchors.fill: parent
        anchors.leftMargin: 22
        anchors.rightMargin: 22
        anchors.topMargin: 12
        clip: true
        contentWidth: pageScroll.availableWidth
        ScrollBar.vertical.policy: ScrollBar.AsNeeded

        ColumnLayout {
            width: pageScroll.availableWidth
            spacing: 14

            CjPageHeader {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(116, Math.min(170, page.height * 0.16))
                theme: page.theme
                scenery: true
                titlePixelSize: 22
                title: page.launcherState.environment ? String(page.launcherState.environment.name || "ComfyUI 环境") : "尚未配置环境"
                description: "已启用 " + page.enabledCount + " 个插件，共 " + page.sortedPlugins.length + " 个"
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "安装新插件"
                description: "粘贴 GitHub 仓库地址；仓库格式校验与克隆由启动器后端执行。"

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    CjTextField {
                        Layout.fillWidth: true
                        theme: page.theme
                        text: page.repository
                        enabled: !page.blocked && !page.busy
                        placeholderText: "https://github.com/owner/comfyui-plugin"
                        Accessible.name: "安装新插件"
                        onTextEdited: { page.repository = text; page.pluginError = "" }
                        Keys.onReturnPressed: page.runAction("install", null)
                    }
                    CjButton {
                        theme: page.theme
                        tone: "primary"
                        text: "安装"
                        enabled: !page.blocked && !page.busy
                                 && page.repository.trim().length > 0
                        onClicked: page.runAction("install", null)
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text {
                            text: "已安装插件"
                            color: page.theme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                        }
                        Text {
                            text: "创界插件由启动器自动维护，不可卸载或禁用。"
                            color: page.theme.textMuted
                            font.pixelSize: 11
                        }
                    }
                    Text {
                        text: "启动器启动时自动更新第三方插件"
                        color: page.theme.textMuted
                        font.pixelSize: 11
                    }
                    CjSwitch {
                        theme: page.theme
                        accessibleLabel: "打开启动器时自动更新第三方插件"
                        checked: page.launcherState.settings.autoUpdatePlugins !== false
                        enabled: !page.blocked && !page.busy && !page.settingSaving
                        onToggled: page.setAutoUpdate(checked)
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: page.refreshing ? "刷新中…" : "刷新列表"
                        enabled: !page.blocked && !page.busy && !page.settingSaving
                        onClicked: page.refreshIfActive()
                    }
                }

                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                CjEmptyState {
                    Layout.fillWidth: true
                    visible: page.sortedPlugins.length === 0
                    theme: page.theme
                    glyph: "◇"
                    title: page.launcherState.environment ? "当前环境还没有已安装插件。" : "请先添加 ComfyUI 环境。"
                    actionText: page.launcherState.environment ? "刷新列表" : "配置环境"
                    onAction: {
                        if (page.launcherState.environment) page.refreshIfActive()
                        else page.navigate("environment")
                    }
                }

                Text {
                    Layout.fillWidth: true
                    visible: page.pluginNotice.length > 0
                    text: page.pluginNotice
                    color: page.theme.success
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                Repeater {
                    model: page.sortedPlugins
                    delegate: Rectangle {
                        id: pluginRow
                        required property var modelData
                        readonly property bool required: page.isRequiredPlugin(modelData)
                        readonly property bool busy: page.pendingPlugin.length > 0
                                                    || page.actionRunning || page.refreshing
                        Layout.fillWidth: true
                        Layout.preferredHeight: 58
                        radius: 9
                        color: page.theme.panelRaised
                        border.color: page.theme.border
                        border.width: 1

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 10

                            CjSwitch {
                                theme: page.theme
                                accessibleLabel: "启用 " + page.pluginName(pluginRow.modelData)
                                checked: pluginRow.required || pluginRow.modelData.enabled === true
                                enabled: !page.blocked && !pluginRow.busy && !pluginRow.required
                                onToggled: page.runAction(checked ? "enable" : "disable", pluginRow.modelData)
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                RowLayout {
                                    spacing: 7
                                    Text {
                                        text: page.pluginName(pluginRow.modelData)
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                    }
                                    Rectangle {
                                        visible: pluginRow.required
                                        implicitWidth: requiredLabel.implicitWidth + 12
                                        implicitHeight: 20
                                        radius: 5
                                        color: page.theme.accentSoft
                                        Text {
                                            id: requiredLabel
                                            anchors.centerIn: parent
                                            text: "启动器必需"
                                            color: page.theme.accent
                                            font.pixelSize: 10
                                        }
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: String(pluginRow.modelData.displayRemote || pluginRow.modelData.remote || "—")
                                    color: page.theme.textMuted
                                    font.family: "Cascadia Mono"
                                    font.pixelSize: 10
                                    elide: Text.ElideMiddle
                                }
                            }

                            Text {
                                Layout.preferredWidth: 118
                                text: page.fmtDate(pluginRow.modelData.updatedAt)
                                color: page.theme.textMuted
                                font.pixelSize: 10
                                horizontalAlignment: Text.AlignRight
                                elide: Text.ElideRight
                            }

                            RowLayout {
                                spacing: 5
                                visible: !pluginRow.required
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    text: "更新"
                                    enabled: !page.blocked && !pluginRow.busy
                                    onClicked: page.runAction("update", pluginRow.modelData)
                                }
                                CjButton {
                                    visible: pluginRow.modelData.isGit === true
                                    theme: page.theme
                                    compact: true
                                    text: "切换版本"
                                    enabled: !page.blocked && !pluginRow.busy
                                    onClicked: page.requestVersions(pluginRow.modelData)
                                }
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    destructive: true
                                    text: "卸载"
                                    enabled: !page.blocked && !pluginRow.busy
                                    onClicked: page.runAction("uninstall", pluginRow.modelData)
                                }
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: page.pluginError.length > 0
                Layout.preferredHeight: visible ? errorText.implicitHeight + 22 : 0
                radius: 10
                color: page.theme.dangerSoft
                border.color: page.theme.danger
                border.width: 1
                Text {
                    id: errorText
                    anchors.fill: parent
                    anchors.margins: 11
                    text: page.pluginError
                    color: page.theme.danger
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }
        }
    }

    Dialog {
        id: versionDialog
        objectName: "pluginVersionDialog"
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: Math.min(540, Overlay.overlay ? Overlay.overlay.width - 48 : 540)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 20
        visible: page.dialogOpen
        title: "切换插件版本"

        onClosed: {
            if (page.dialogOpen) page.closeVersions(true)
        }

        background: Rectangle {
            radius: 14
            color: page.theme.surface
            border.color: page.theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 14

            Text {
                Layout.fillWidth: true
                text: "切换插件版本"
                color: page.theme.text
                font.family: "Segoe UI"
                font.pixelSize: 17
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                text: "插件：" + page.pendingPlugin
                color: page.theme.textMuted
                font.pixelSize: 11
                elide: Text.ElideMiddle
            }

            Text {
                Layout.fillWidth: true
                visible: page.loadingVersions
                text: "正在读取插件版本…"
                color: page.theme.textMuted
                font.pixelSize: 12
                topPadding: 12
                bottomPadding: 12
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: !page.loadingVersions && page.versionItems.length > 0
                spacing: 8

                Text {
                    text: "选择版本"
                    color: page.theme.textMuted
                    font.pixelSize: 11
                }
                CjComboBox {
                    Layout.fillWidth: true
                    theme: page.theme
                    model: {
                        const labels = []
                        for (let index = 0; index < page.versionItems.length; ++index) {
                            const item = page.versionItems[index]
                            const hash = String(item.shortHash || String(item.commitHash || "").slice(0, 7) || "")
                            const current = item.isCurrent === true ? " · 当前" : ""
                            labels.push(String(item.name || "") + (hash ? "  " + hash : "") + current)
                        }
                        return labels
                    }
                    currentIndex: {
                        for (let index = 0; index < page.versionItems.length; ++index) {
                            if (String(page.versionItems[index].name || "") === page.selectedRevision) return index
                        }
                        return 0
                    }
                    onActivated: function(index) {
                        if (index >= 0 && index < page.versionItems.length)
                            page.selectedRevision = String(page.versionItems[index].name || "")
                    }
                }
                Repeater {
                    model: page.versionItems
                    delegate: Text {
                        required property var modelData
                        visible: String(modelData.name || "") === page.selectedRevision
                        Layout.fillWidth: true
                        text: page.fmtDate(modelData.date) + (modelData.isCurrent === true ? " · 当前版本" : "")
                        color: page.theme.textFaint
                        font.pixelSize: 10
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }
                CjButton {
                    theme: page.theme
                    text: "取消"
                    onClicked: page.closeVersions(true)
                }
                CjButton {
                    theme: page.theme
                    tone: "primary"
                    text: "确认切换"
                    enabled: !page.blocked && !page.actionRunning && !page.loadingVersions
                             && page.selectedRevision.length > 0
                    onClicked: page.confirmVersion()
                }
            }
        }
    }
}
