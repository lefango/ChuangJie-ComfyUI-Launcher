pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Item {
    id: page
    objectName: "settingsPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property bool active: true
    property string currentRoute: "settings"
    signal navigate(string route)
    signal notify(string message)

    readonly property var snapshot: adapter.snapshot
    readonly property var settings: snapshot.settings && typeof snapshot.settings === "object"
                                    ? snapshot.settings : ({})
    readonly property var network: settings.network && typeof settings.network === "object"
                                   ? settings.network : ({})
    readonly property var mirrors: snapshot.mirrors && typeof snapshot.mirrors === "object"
                                   ? snapshot.mirrors : ({})
    readonly property var launcherUpdate: snapshot.launcherUpdate
                                          && typeof snapshot.launcherUpdate === "object"
                                          ? snapshot.launcherUpdate
                                          : ({ "message": "尚未检查；可手动检查新版本", "busy": false })

    readonly property var mirrorChannels: [
        { "id": "git", "label": "GitHub 仓库" },
        { "id": "files", "label": "GitHub 文件" },
        { "id": "python", "label": "Python" },
        { "id": "pip", "label": "pip 依赖" },
        { "id": "torch", "label": "PyTorch" },
        { "id": "cuda", "label": "CUDA" },
        { "id": "models", "label": "Hugging Face" },
        { "id": "kernel", "label": "ComfyUI 内核" },
        { "id": "plugins", "label": "插件" },
        { "id": "launcher", "label": "启动器更新" }
    ]

    property string activeMirror: "kernel"
    property var testingIds: []
    property var samples: ({})
    property string mirrorMessage: ""
    property bool customOpen: false
    property string customDraft: ""
    property string customError: ""

    readonly property var activeMirrorState: mirrors[activeMirror]
                                            && typeof mirrors[activeMirror] === "object"
                                            ? mirrors[activeMirror] : ({})
    readonly property var activeSources: launcherState.asList(activeMirrorState.sources)
    readonly property string savedChoice: String(activeMirrorState.choice || "auto")
    readonly property string customChoice: savedChoice.indexOf("https://") === 0 ? savedChoice : ""
    readonly property string selectedChoice: customChoice.length > 0 ? "custom" : savedChoice
    readonly property bool automatic: selectedChoice === "auto"
    readonly property bool testingAll: testingIds.length > 1
    readonly property bool testingActive: testingIds.indexOf(activeMirror) >= 0

    readonly property var mirrorOptions: {
        const result = []
        for (let index = 0; index < activeSources.length; ++index) {
            const source = activeSources[index]
            if (source && typeof source === "object")
                result.push({ "key": String(source.key || ""), "name": String(source.name || source.key || "") })
        }
        result.push({ "key": "official", "name": "官方源" })
        result.push({ "key": "custom", "name": "自定义地址" })
        return result
    }

    function sampleFor(channelId, sourceKey) {
        const entries = launcherState.asList(samples[channelId])
        for (let index = 0; index < entries.length; ++index) {
            if (String(entries[index].key || "") === sourceKey) return entries[index]
        }
        return null
    }

    function latencyText(source) {
        if (source.key === "custom" && customChoice.length === 0) return "—"
        if (testingActive) return "检测中…"
        const sample = sampleFor(activeMirror, source.key)
        if (!sample) return "—"
        if (sample.ms === null || sample.ms === undefined) return "不可用"
        return Math.round(Number(sample.ms)) + " ms"
    }

    function sourceName(key) {
        if (key === "official") return "官方源"
        if (key === "custom") return customChoice.length > 0 ? customChoice : "自定义地址"
        for (let index = 0; index < mirrorOptions.length; ++index) {
            if (mirrorOptions[index].key === key) return mirrorOptions[index].name
        }
        return key
    }

    function orderedMirrorPath() {
        const result = []
        const seen = ({})
        const choice = selectedChoice
        if (choice !== "official") {
            result.push(sourceName(choice))
            seen[choice] = true
        }
        const backups = []
        for (let index = 0; index < mirrorOptions.length; ++index) {
            const source = mirrorOptions[index]
            if (source.key === "official" || source.key === "custom" || source.key === choice) continue
            const sample = sampleFor(activeMirror, source.key)
            if (automatic && sample && sample.ms === null) continue
            backups.push({ "key": source.key, "ms": sample && sample.ms !== null ? Number(sample.ms) : Infinity })
        }
        if (automatic) backups.sort(function(left, right) { return left.ms - right.ms })
        for (let index = 0; index < backups.length; ++index) {
            if (!seen[backups[index].key]) {
                seen[backups[index].key] = true
                result.push(sourceName(backups[index].key))
            }
        }
        result.push("官方源")
        return result.join(" → ")
    }

    function validCustomAddress(value) {
        const text = String(value || "").trim()
        if (text.indexOf("https://") !== 0 || /\s/.test(text)) return false
        if (text.indexOf("@") >= 0 || text.indexOf("?") >= 0 || text.indexOf("#") >= 0) return false
        const host = text.slice(8).split("/")[0]
        return host.length > 0
    }

    function selectMirror(choice, address) {
        const value = address ? String(address).trim() : String(choice)
        if (!adapter.sendCommand("mirrors.save", { "id": activeMirror, "choice": value })) return
        customOpen = false
        mirrorMessage = ""
        if (address) {
            const next = Object.assign({}, samples)
            next[activeMirror] = []
            samples = next
        }
    }

    function testMirrors(ids) {
        if (testingIds.length > 0 || adapter.taskBusy) return
        const pending = launcherState.asList(ids)
        if (pending.length === 0) return
        testingIds = pending
        mirrorMessage = ""
        if (!adapter.sendCommand("mirrors.test", { "ids": pending })) {
            testingIds = []
        }
    }

    function allMirrorIds() {
        const ids = []
        for (let index = 0; index < mirrorChannels.length; ++index)
            ids.push(mirrorChannels[index].id)
        return ids
    }

    function setAppSetting(name, value) {
        return adapter.sendCommand("settings.setValue", {
            "scope": "app", "name": name, "value": value
        })
    }

    function scrollToMirrors(focus) {
        Qt.callLater(function() {
            const target = Math.max(0, mirrorSection.mapToItem(scroll.contentItem, 0, 0).y - 16)
            if (scroll.contentItem && scroll.contentItem.contentHeight !== undefined)
                scroll.contentItem.contentY = Math.min(target, Math.max(0, scroll.contentItem.contentHeight - scroll.height))
            if (focus)
                mirrorSection.forceActiveFocus()
        })
    }

    function scrollToTop() {
        Qt.callLater(function() {
            if (scroll.contentItem)
                scroll.contentItem.contentY = 0
        })
    }

    Connections {
        target: page.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            if (type === "mirrorDone" || type === "mirrorError" || type === "mirrorRejected") {
                page.testingIds = []
                if (type !== "mirrorDone" && String(event.message || "").length > 0)
                    page.mirrorMessage = String(event.message)
                return
            }
            if (type === "toast" && String(event.severity || "") === "error"
                    && page.testingIds.length > 0
                    && (String(event.command || "") === "mirrors.test"
                        || String(event.code || "") === "unsupported_command")) {
                page.testingIds = []
                if (String(event.message || "").length > 0)
                    page.mirrorMessage = String(event.message)
                return
            }
            if (type !== "mirrorResults") return
            const incoming = page.launcherState.asList(event.samples)
            const next = Object.assign({}, page.samples)
            for (let index = 0; index < incoming.length; ++index) {
                const entry = incoming[index]
                if (entry && typeof entry === "object" && entry.id !== undefined)
                    next[String(entry.id)] = page.launcherState.asList(entry.values)
            }
            page.samples = next
            if (event.done === true) page.testingIds = []
            page.mirrorMessage = String(event.message || "测速完成")
        }
    }

    CjConfirmDialog {
        id: confirmUpdate
        theme: page.theme
        title: "安装启动器 " + String(page.launcherUpdate.version || "")
        message: "下载校验通过后，启动器将退出并安装新版本。安装完成后会重新打开启动器。"
        confirmText: "下载并安装"
        onConfirmed: page.adapter.sendCommand("launcher.checkUpdate", { "action": "install" })
    }

    Rectangle {
        anchors.fill: parent
        color: page.theme.panel
    }

    ScrollView {
        id: scroll
        anchors.fill: parent
        clip: true
        contentWidth: availableWidth
        ScrollBar.vertical.policy: ScrollBar.AsNeeded

        ColumnLayout {
            width: scroll.availableWidth
            spacing: 14

            CjSectionTabs {
                Layout.leftMargin: 22
                Layout.topMargin: 18
                Layout.preferredWidth: 352
                theme: page.theme
                items: page.launcherState.settingsTabs
                current: "settings"
                onSelected: function(id) { page.navigate(id) }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 22
                Layout.rightMargin: 22
                Layout.topMargin: 4
                spacing: 12

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        text: "设置"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 24
                        font.weight: Font.DemiBold
                    }
                    Text {
                        text: "启动器更新、外观与网络配置"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                }

                Rectangle {
                    Layout.preferredHeight: 32
                    Layout.preferredWidth: snapshotChip.implicitWidth + 24
                    radius: 9
                    color: page.theme.surface
                    border.color: page.theme.border
                    border.width: 1
                    Text {
                        id: snapshotChip
                        anchors.centerIn: parent
                        text: "v" + String(page.adapter.snapshot.appVersion || "C++23")
                        color: page.theme.accent
                        font.family: "Cascadia Mono"
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 22
                Layout.rightMargin: 22
                spacing: 10

                Row {
                    spacing: 9
                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 3
                        height: 15
                        radius: 2
                        color: page.theme.accent
                    }
                    Text {
                        text: "启动器"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 16
                        font.weight: Font.DemiBold
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: settingsColumn.implicitHeight + 2
                    radius: 14
                    color: page.theme.surface
                    border.color: page.theme.border
                    border.width: 1
                    clip: true

                    ColumnLayout {
                        id: settingsColumn
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        spacing: 0

                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 86
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 20
                                anchors.rightMargin: 20
                                spacing: 18
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    Text {
                                        text: "启动器更新"
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: "当前版本 " + String(page.adapter.snapshot.appVersion || "C++23")
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        objectName: "launcherUpdateStatus"
                                        Layout.fillWidth: true
                                        text: String(page.launcherUpdate.message || "")
                                        textFormat: Text.PlainText
                                        color: page.theme.accent
                                        font.family: "Segoe UI"
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                }
                                CjButton {
                                    objectName: "checkUpdateButton"
                                    theme: page.theme
                                    text: "检查新版本"
                                    visible: !page.launcherUpdate.busy && !page.launcherUpdate.available
                                    onClicked: page.adapter.sendCommand("launcher.checkUpdate")
                                }
                                CjButton {
                                    objectName: "updateReleasePageButton"
                                    theme: page.theme
                                    text: "发布说明"
                                    visible: page.launcherUpdate.available === true && !page.launcherUpdate.busy
                                    onClicked: page.adapter.sendCommand("launcher.checkUpdate", { "action": "releasePage" })
                                }
                                CjButton {
                                    objectName: "installUpdateButton"
                                    theme: page.theme
                                    tone: "primary"
                                    text: "下载并安装"
                                    visible: page.launcherUpdate.canInstall === true && !page.launcherUpdate.busy
                                    enabled: !page.adapter.taskBusy && !page.launcherState.running
                                             && page.launcherState.launchState !== "Starting"
                                             && page.launcherState.launchState !== "Stopping"
                                    onClicked: confirmUpdate.open()
                                }
                                CjButton {
                                    objectName: "cancelUpdateButton"
                                    theme: page.theme
                                    text: "取消更新"
                                    visible: page.launcherUpdate.canCancel === true
                                    onClicked: page.adapter.sendCommand("launcher.checkUpdate", { "action": "cancel" })
                                }
                            }
                        }

                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 76
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 20
                                anchors.rightMargin: 20
                                spacing: 18
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    Text {
                                        text: "主题"
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        Layout.fillWidth: page.theme.isGold
                                        text: "切换启动器界面配色"
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                    }
                                }
                                Row {
                                    spacing: 9
                                    ThemePicker {
                                        id: settingsThemePicker
                                        objectName: "settingsThemeSelector"
                                        theme: page.theme
                                        onThemeSelected: function(name) {
                                            page.adapter.sendCommand("settings.setTheme", { "theme": name })
                                        }
                                    }
                                }
                            }
                        }

                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 74
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 20
                                anchors.rightMargin: 20
                                spacing: 18
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    Text {
                                        text: "启动后自动打开"
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: "进入画布或打开浏览器，由一键启动页的选择决定"
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                    }
                                }
                                Row {
                                    spacing: 9
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: page.settings.autoOpenBrowser === true ? "开启" : "关闭"
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                    }
                                    Rectangle {
                                        id: autoOpenSwitch
                                        objectName: "autoOpenBrowserSwitch"
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 42
                                        height: 24
                                        radius: 12
                                        color: page.settings.autoOpenBrowser === true
                                               ? page.theme.accent : page.theme.border
                                        border.color: autoOpenMouse.containsMouse
                                                      ? page.theme.focusRing : "transparent"
                                        border.width: autoOpenMouse.containsMouse ? 1 : 0
                                        Accessible.name: "启动后自动打开所选页面"

                                        Rectangle {
                                            x: page.settings.autoOpenBrowser === true ? parent.width - width - 3 : 3
                                            y: 3
                                            width: 18
                                            height: 18
                                            radius: 9
                                            color: page.theme.surface
                                            Behavior on x { NumberAnimation { duration: 100; easing.type: Easing.OutCubic } }
                                        }
                                        MouseArea {
                                            id: autoOpenMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: page.setAppSetting("autoOpenBrowser",
                                                                          page.settings.autoOpenBrowser !== true)
                                        }
                                    }
                                }
                            }
                        }

                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 74
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 20
                                anchors.rightMargin: 20
                                spacing: 18
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    Text {
                                        text: "浏览器程序"
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        text: "留空使用系统默认浏览器"
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                    }
                                }
                                CjDraftInput {
                                    objectName: "browserPathInput"
                                    theme: page.theme
                                    adapter: page.adapter
                                    scope: "app"
                                    settingName: "browserPath"
                                    label: "浏览器程序"
                                    placeholder: "系统默认"
                                    value: String(page.settings.browserPath || "")
                                    Layout.preferredWidth: Math.min(380, Math.max(240, scroll.availableWidth * 0.3))
                                    Layout.preferredHeight: 38
                                }
                            }
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 22
                Layout.rightMargin: 22
                Layout.topMargin: 8
                spacing: 10

                Row {
                    spacing: 9
                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 3
                        height: 15
                        radius: 2
                        color: page.theme.accent
                    }
                    Text {
                        text: "网络设置"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 16
                        font.weight: Font.DemiBold
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: networkColumn.implicitHeight + 2
                    radius: 14
                    color: page.theme.surface
                    border.color: page.theme.border
                    border.width: 1
                    clip: true

                    ColumnLayout {
                        id: networkColumn
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        spacing: 0

                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 74
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 20
                                anchors.rightMargin: 20
                                spacing: 18
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    Text {
                                        text: "代理地址"
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        text: "HTTP / HTTPS 代理，仅作用于启动器的子进程与下载"
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                    }
                                }
                                CjDraftInput {
                                    objectName: "proxyAddressInput"
                                    theme: page.theme
                                    adapter: page.adapter
                                    scope: "app"
                                    settingName: "proxyAddress"
                                    label: "代理地址"
                                    placeholder: "留空不使用代理"
                                    value: String(page.network.proxyAddress || "")
                                    Layout.preferredWidth: Math.min(380, Math.max(240, scroll.availableWidth * 0.3))
                                    Layout.preferredHeight: 38
                                }
                            }
                        }

                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 74
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 20
                                anchors.rightMargin: 20
                                spacing: 18
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    Text {
                                        text: "Python 包索引"
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        text: "pip 安装使用的 HTTPS 索引地址"
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                    }
                                }
                                CjDraftInput {
                                    objectName: "pipIndexUrlInput"
                                    theme: page.theme
                                    adapter: page.adapter
                                    scope: "app"
                                    settingName: "pipIndexUrl"
                                    label: "Python 包索引"
                                    placeholder: "https://pypi.org/simple"
                                    value: String(page.network.pipIndexUrl || "")
                                    Layout.preferredWidth: Math.min(380, Math.max(240, scroll.availableWidth * 0.3))
                                    Layout.preferredHeight: 38
                                }
                            }
                        }

                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 74
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 20
                                anchors.rightMargin: 20
                                spacing: 18
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    Text {
                                        text: "Git 镜像前缀"
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        text: "留空直接访问仓库；仅用于新安装"
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                    }
                                }
                                CjDraftInput {
                                    objectName: "gitMirrorPrefixInput"
                                    theme: page.theme
                                    adapter: page.adapter
                                    scope: "app"
                                    settingName: "gitMirrorPrefix"
                                    label: "Git 镜像前缀"
                                    placeholder: "留空直接访问仓库"
                                    value: String(page.network.gitMirrorPrefix || "")
                                    Layout.preferredWidth: Math.min(380, Math.max(240, scroll.availableWidth * 0.3))
                                    Layout.preferredHeight: 38
                                }
                            }
                        }

                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 74
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 20
                                anchors.rightMargin: 20
                                spacing: 18
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    Text {
                                        text: "Hugging Face 端点"
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        text: "留空使用默认服务"
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                    }
                                }
                                CjDraftInput {
                                    objectName: "huggingFaceEndpointInput"
                                    theme: page.theme
                                    adapter: page.adapter
                                    scope: "app"
                                    settingName: "huggingFaceEndpoint"
                                    label: "Hugging Face 端点"
                                    placeholder: "https://huggingface.co"
                                    value: String(page.network.huggingFaceEndpoint || "")
                                    Layout.preferredWidth: Math.min(380, Math.max(240, scroll.availableWidth * 0.3))
                                    Layout.preferredHeight: 38
                                }
                            }
                        }

                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 70
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 20
                                anchors.rightMargin: 20
                                spacing: 18
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    Text {
                                        text: "配置与日志目录"
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        text: "打开启动器数据文件夹"
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                    }
                                }
                                CjButton {
                                    objectName: "openDataButton"
                                    theme: page.theme
                                    text: "打开目录"
                                    onClicked: page.adapter.sendCommand("settings.openData")
                                }
                            }
                        }
                    }
                }
            }

            ColumnLayout {
                id: mirrorSection
                objectName: "mirrorSources"
                focus: true
                Layout.fillWidth: true
                Layout.leftMargin: 22
                Layout.rightMargin: 22
                Layout.topMargin: 8
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text {
                            text: "镜像源"
                            color: page.theme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 16
                            font.weight: Font.DemiBold
                        }
                        Text {
                            Layout.fillWidth: true
                            text: "优先使用可用镜像，下载失败时依次尝试备用镜像和官方源。"
                            color: page.theme.textMuted
                            font.family: "Segoe UI"
                            font.pixelSize: 12
                        }
                    }
                    CjButton {
                        objectName: "testAllMirrorsButton"
                        theme: page.theme
                        compact: true
                        text: page.testingAll ? "正在测速…" : "全部测速"
                        enabled: page.testingIds.length === 0 && !page.adapter.taskBusy
                        onClicked: page.testMirrors(page.allMirrorIds())
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: mirrorLayout.implicitHeight
                    radius: 12
                    color: page.theme.surface
                    border.color: page.theme.border
                    border.width: 1
                    clip: true

                    RowLayout {
                        id: mirrorLayout
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        spacing: 0

                        Rectangle {
                            Layout.preferredWidth: Math.max(190, Math.min(250, scroll.availableWidth * 0.21))
                            Layout.fillHeight: true
                            Layout.minimumHeight: channelColumn.implicitHeight + 18
                            color: page.theme.panel

                            Column {
                                id: channelColumn
                                x: 9
                                y: 9
                                width: parent.width - 18
                                spacing: 3

                                Repeater {
                                    model: page.mirrorChannels
                                    delegate: Rectangle {
                                        id: channelItem
                                        required property var modelData
                                        objectName: "mirrorChannel_" + modelData.id
                                        width: channelColumn.width
                                        height: 39
                                        radius: 7
                                        color: page.activeMirror === modelData.id
                                               ? page.theme.accentSoft
                                               : channelMouse.containsMouse ? page.theme.hover : "transparent"

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 11
                                            anchors.rightMargin: 11
                                            spacing: 8
                                            Text {
                                                Layout.fillWidth: true
                                                text: channelItem.modelData.label
                                                color: page.activeMirror === channelItem.modelData.id
                                                       ? page.theme.accent : page.theme.text
                                                font.family: "Segoe UI"
                                                font.pixelSize: 12
                                                font.weight: page.activeMirror === channelItem.modelData.id
                                                             ? Font.DemiBold : Font.Normal
                                                elide: Text.ElideRight
                                            }
                                            Text {
                                                text: page.testingIds.indexOf(channelItem.modelData.id) >= 0
                                                      ? "测速中"
                                                      : String((page.mirrors[channelItem.modelData.id]
                                                                && page.mirrors[channelItem.modelData.id].choice) || "auto") === "auto"
                                                        ? "自动" : "手动"
                                                color: page.activeMirror === channelItem.modelData.id
                                                       ? page.theme.accent : page.theme.textFaint
                                                font.family: "Segoe UI"
                                                font.pixelSize: 10
                                            }
                                        }
                                        MouseArea {
                                            id: channelMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: {
                                                page.activeMirror = channelItem.modelData.id
                                                page.customOpen = false
                                                page.customError = ""
                                                page.mirrorMessage = ""
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        Rectangle {
                            Layout.preferredWidth: 1
                            Layout.fillHeight: true
                            color: page.theme.border
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 340
                            Layout.margins: 16
                            spacing: 9

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 10
                                Text {
                                    Layout.fillWidth: true
                                    text: {
                                        for (let index = 0; index < page.mirrorChannels.length; ++index)
                                            if (page.mirrorChannels[index].id === page.activeMirror)
                                                return page.mirrorChannels[index].label
                                        return "镜像"
                                    }
                                    color: page.theme.text
                                    font.family: "Segoe UI"
                                    font.pixelSize: 15
                                    font.weight: Font.DemiBold
                                }
                                CjButton {
                                    objectName: "testActiveMirrorButton"
                                    theme: page.theme
                                    compact: true
                                    text: page.testingActive ? "测速中…" : "测速"
                                    enabled: page.testingIds.length === 0 && !page.adapter.taskBusy
                                    onClicked: page.testMirrors([page.activeMirror])
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                text: page.activeMirror === "models"
                                      ? "启动时选择公共模型端点，私有令牌请使用官方源。"
                                      : "测速检查代表文件或索引的响应时间，实际可用性取决于目标版本。"
                                color: page.theme.textMuted
                                font.family: "Segoe UI"
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 46
                                radius: 8
                                color: page.automatic && !page.customOpen
                                       ? page.theme.accentSoft : page.theme.field
                                border.color: page.automatic && !page.customOpen
                                              ? page.theme.accent : page.theme.border
                                border.width: 1
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 13
                                    anchors.rightMargin: 13
                                    spacing: 9
                                    Text {
                                        text: "⚡"
                                        color: page.theme.accent
                                        font.family: "Segoe UI Symbol"
                                        font.pixelSize: 14
                                    }
                                    Text {
                                        text: "自动选择"
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: "优先低延迟镜像"
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 11
                                    }
                                    Text {
                                        visible: page.automatic && !page.customOpen
                                        text: "✓"
                                        color: page.theme.accent
                                        font.family: "Segoe UI Symbol"
                                        font.pixelSize: 14
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: page.selectMirror("auto")
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                Layout.topMargin: 5
                                Text {
                                    text: "手动指定"
                                    color: page.theme.textMuted
                                    font.family: "Segoe UI"
                                    font.pixelSize: 11
                                }
                                Item { Layout.fillWidth: true }
                                Text {
                                    text: "响应时间"
                                    color: page.theme.textMuted
                                    font.family: "Segoe UI"
                                    font.pixelSize: 11
                                }
                            }

                            Repeater {
                                model: page.mirrorOptions
                                delegate: Rectangle {
                                    id: mirrorOption
                                    required property var modelData
                                    objectName: "mirrorOption_" + modelData.key
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 40
                                    radius: 7
                                    color: mirrorMouse.containsMouse ? page.theme.hover : "transparent"

                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        spacing: 9

                                        Rectangle {
                                            Layout.preferredWidth: 14
                                            Layout.preferredHeight: 14
                                            radius: 7
                                            color: "transparent"
                                            border.width: (page.customOpen ? mirrorOption.modelData.key === "custom"
                                                                           : mirrorOption.modelData.key === page.selectedChoice)
                                                          ? 4 : 1
                                            border.color: (page.customOpen ? mirrorOption.modelData.key === "custom"
                                                                           : mirrorOption.modelData.key === page.selectedChoice)
                                                          ? page.theme.accent : page.theme.textMuted
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: mirrorOption.modelData.name
                                            color: page.theme.text
                                            font.family: "Segoe UI"
                                            font.pixelSize: 12
                                            elide: Text.ElideRight
                                        }
                                        Text {
                                            text: page.latencyText(mirrorOption.modelData)
                                            color: page.theme.textMuted
                                            font.family: "Segoe UI"
                                            font.pixelSize: 11
                                        }
                                    }
                                    MouseArea {
                                        id: mirrorMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            if (mirrorOption.modelData.key !== "custom") {
                                                page.selectMirror(mirrorOption.modelData.key)
                                            } else {
                                                page.customDraft = page.customChoice
                                                page.customOpen = true
                                                page.customError = ""
                                                page.mirrorMessage = ""
                                            }
                                        }
                                    }
                                }
                            }

                            RowLayout {
                                visible: page.customOpen
                                Layout.fillWidth: true
                                spacing: 8
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 36
                                    radius: 8
                                    color: page.theme.field
                                    border.color: customInput.activeFocus ? page.theme.focusRing : page.theme.border
                                    border.width: customInput.activeFocus ? 2 : 1
                                    TextField {
                                        id: customInput
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        text: page.customDraft
                                        placeholderText: "https://mirror.example.com/"
                                        placeholderTextColor: page.theme.textFaint
                                        color: page.theme.text
                                        selectionColor: page.theme.accentSoft
                                        selectedTextColor: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                        selectByMouse: true
                                        Accessible.name: "自定义镜像地址"
                                        background: Item {}
                                        onTextEdited: page.customDraft = text
                                    }
                                }
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    text: "保存地址"
                                    onClicked: {
                                        if (!page.validCustomAddress(page.customDraft)) {
                                            page.customError = "请填写 HTTPS 地址，不含账号、密码、查询参数或片段。"
                                            return
                                        }
                                        page.selectMirror("custom", page.customDraft)
                                    }
                                }
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    tone: "ghost"
                                    text: "取消"
                                    onClicked: {
                                        page.customOpen = false
                                        page.customError = ""
                                    }
                                }
                            }

                            Text {
                                visible: page.customError.length > 0
                                Layout.fillWidth: true
                                text: page.customError
                                color: page.theme.danger
                                font.family: "Segoe UI"
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 1
                                color: page.theme.border
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Text {
                                    text: "◎"
                                    color: page.theme.accent
                                    font.family: "Segoe UI Symbol"
                                    font.pixelSize: 14
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    Text {
                                        Layout.fillWidth: true
                                        text: page.orderedMirrorPath()
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                    }
                                    Text {
                                        text: page.automatic ? "自动测速后选择可用镜像" : "按所选来源优先尝试"
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 10
                                    }
                                }
                            }
                        }
                    }
                }

                Text {
                    objectName: "mirrorStatus"
                    Layout.fillWidth: true
                    text: page.mirrorMessage
                    color: page.theme.accent
                    font.family: "Segoe UI"
                    font.pixelSize: 12
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: 22
                Layout.rightMargin: 22
                Layout.topMargin: 8
                Layout.bottomMargin: 24
                Layout.preferredHeight: 218
                radius: 14
                color: page.theme.surface
                border.color: page.theme.border
                border.width: 1

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 18
                    spacing: 10

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 9
                        Rectangle {
                            Layout.preferredWidth: 3
                            Layout.preferredHeight: 15
                            radius: 2
                            color: page.theme.accent
                        }
                        Text {
                            Layout.fillWidth: true
                            text: "当前环境与状态快照"
                            color: page.theme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 15
                            font.weight: Font.DemiBold
                        }
                        Text {
                            text: "实时"
                            color: page.theme.accent
                            font.family: "Segoe UI"
                            font.pixelSize: 11
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: page.theme.border
                    }

                    GridLayout {
                        id: snapshotView
                        objectName: "snapshotView"
                        Accessible.name: "状态快照"
                        Layout.fillWidth: true
                        columns: 4
                        columnSpacing: 16
                        rowSpacing: 10

                        Text { text: "环境"; color: page.theme.textMuted; font.pixelSize: 12; font.family: "Segoe UI" }
                        Text {
                            Layout.fillWidth: true
                            text: page.adapter.environmentName.length > 0 ? page.adapter.environmentName : "未选择"
                            textFormat: Text.PlainText
                            color: page.theme.text
                            font.pixelSize: 12
                            font.family: "Segoe UI"
                            elide: Text.ElideRight
                        }
                        Text { text: "环境标识"; color: page.theme.textMuted; font.pixelSize: 12; font.family: "Segoe UI" }
                        Text {
                            Layout.fillWidth: true
                            text: page.adapter.currentProfileId.length > 0 ? page.adapter.currentProfileId : "无"
                            textFormat: Text.PlainText
                            color: page.theme.text
                            font.pixelSize: 11
                            font.family: "Cascadia Mono"
                            elide: Text.ElideRight
                        }

                        Text { text: "启动状态"; color: page.theme.textMuted; font.pixelSize: 12; font.family: "Segoe UI" }
                        Text {
                            Layout.fillWidth: true
                            text: page.theme.stateLabel(page.adapter.launchState)
                            color: page.theme.stateColor(page.adapter.launchState)
                            font.pixelSize: 12
                            font.family: "Segoe UI"
                        }
                        Text { text: "服务地址"; color: page.theme.textMuted; font.pixelSize: 12; font.family: "Segoe UI" }
                        Text {
                            Layout.fillWidth: true
                            text: page.adapter.comfyAddress.length > 0 ? page.adapter.comfyAddress : "未运行"
                            textFormat: Text.PlainText
                            color: page.theme.text
                            font.pixelSize: 11
                            font.family: "Cascadia Mono"
                            elide: Text.ElideRight
                        }

                        Text { text: "活动任务"; color: page.theme.textMuted; font.pixelSize: 12; font.family: "Segoe UI" }
                        Text {
                            Layout.fillWidth: true
                            text: page.adapter.taskBusy ? "处理中" : "无"
                            color: page.theme.text
                            font.pixelSize: 12
                            font.family: "Segoe UI"
                        }
                        Text { text: "当前主题"; color: page.theme.textMuted; font.pixelSize: 12; font.family: "Segoe UI" }
                        Text {
                            Layout.fillWidth: true
                            text: page.theme.displayName
                            color: page.theme.text
                            font.pixelSize: 12
                            font.family: "Segoe UI"
                        }
                    }
                }
            }
        }
    }
}
