pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Item {
    id: page
    objectName: "patchesPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string currentRoute: "patches"
    property bool active: false
    signal navigate(string route)
    signal notify(string message)

    readonly property bool ready: !!launcherState.environment && !launcherState.environmentBlocked
    property bool refreshing: false
    property bool updating: false
    property bool installingCore: false
    property string refreshRequestId: ""
    property string updateRequestId: ""
    property string installRequestId: ""
    property string patchFeedback: ""
    property bool patchRejected: false
    property string diagnosticProfile: ""
    property var diagnosticOverride: []
    property bool hasDiagnosticOverride: false
    property string settingRequestId: ""
    property bool settingSaving: false
    readonly property bool busy: refreshing || updating || installingCore
    readonly property bool controlsEnabled: ready && !busy && !settingSaving
    readonly property string environmentKey: JSON.stringify([
        String(launcherState.currentProfileId || ""),
        launcherState.environment ? String(launcherState.environment.comfyPath || "") : "",
        launcherState.environment ? String(launcherState.environment.pythonPath || "") : "",
        launcherState.environment ? String(launcherState.environment.gitPath || "") : ""
    ])
    readonly property var diagnostics: hasDiagnosticOverride
                                       && diagnosticProfile === String(launcherState.currentProfileId || "")
                                       ? diagnosticOverride : launcherState.diagnostics

    function requestKey(prefix) {
        return prefix + "-" + Date.now() + "-" + Math.floor(Math.random() * 1000000000)
    }

    function setLaunchFlag(name, value) {
        if (!ready || busy || settingSaving) return false
        const payload = {
            "scope": "launch",
            "name": name,
            "value": value,
            "editId": requestKey("patches-setting")
        }
        if (launcherState.currentProfileId) payload.profileId = launcherState.currentProfileId
        settingRequestId = String(payload.editId)
        settingSaving = true
        const accepted = adapter.sendCommand("settings.setValue", payload)
        if (!accepted) {
            settingRequestId = ""
            settingSaving = false
            patchRejected = true
            patchFeedback = "未能保存兼容性开关。"
        } else {
            patchRejected = false
            patchFeedback = ""
        }
        return accepted
    }
    function resetPatchState() {
        refreshing = false
        updating = false
        installingCore = false
        refreshRequestId = ""
        updateRequestId = ""
        installRequestId = ""
        patchFeedback = ""
        patchRejected = false
        diagnosticProfile = ""
        diagnosticOverride = []
        hasDiagnosticOverride = false
        settingRequestId = ""
        settingSaving = false
    }
    function refreshPatches() {
        if (!launcherState.environment || !launcherState.currentProfileId || busy) return
        refreshing = true
        patchFeedback = ""
        patchRejected = false
        refreshRequestId = requestKey("patches-refresh")
        if (!adapter.sendCommand("patches.refresh", {
            "profileId": launcherState.currentProfileId,
            "requestId": refreshRequestId
        })) {
            refreshing = false
            refreshRequestId = ""
            patchRejected = true
            patchFeedback = "未能提交兼容状态刷新请求。"
        }
    }
    function updatePatches() {
        if (!ready || busy) return
        updating = true
        patchFeedback = ""
        patchRejected = false
        updateRequestId = requestKey("patches-update")
        if (!adapter.sendCommand("patches.update", {
            "profileId": launcherState.currentProfileId,
            "requestId": updateRequestId
        })) {
            updating = false
            updateRequestId = ""
            patchRejected = true
            patchFeedback = "未能提交依赖补丁更新请求。"
        }
    }
    function installCore() {
        if (!ready || busy) return
        installingCore = true
        patchFeedback = ""
        patchRejected = false
        installRequestId = requestKey("patches-install-core")
        if (!adapter.sendCommand("packages.installCore", {
            "profileId": launcherState.currentProfileId,
            "requestId": installRequestId
        })) {
            installingCore = false
            installRequestId = ""
            patchRejected = true
            patchFeedback = "未能提交内核依赖安装请求。"
        }
    }

    onActiveChanged: if (active && ready) refreshPatches()
    Component.onCompleted: if (active && ready) refreshPatches()
    onCurrentRouteChanged: {
        if (currentRoute === "patches" && active && ready && !busy) Qt.callLater(refreshPatches)
    }
    onEnvironmentKeyChanged: {
        resetPatchState()
        if (active && ready) Qt.callLater(refreshPatches)
    }
    onReadyChanged: if (!ready) resetPatchState()

    Connections {
        target: page.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            const command = String(event.command || "")
            const requestId = String(event.requestId || "")
            const matchesRefresh = page.refreshRequestId.length > 0
                    && (!requestId || requestId === page.refreshRequestId)
            const matchesUpdate = page.updateRequestId.length > 0
                    && (!requestId || requestId === page.updateRequestId)
            const matchesInstall = page.installRequestId.length > 0
                    && (!requestId || requestId === page.installRequestId)
            if (type === "diagnostics") {
                if (event.profileId && String(event.profileId) !== page.launcherState.currentProfileId)
                    return
                if (event.items !== undefined && event.items !== null) {
                    page.diagnosticOverride = page.launcherState.asList(event.items)
                    page.diagnosticProfile = String(page.launcherState.currentProfileId || "")
                    page.hasDiagnosticOverride = true
                }
                if (matchesRefresh || (command === "patches.refresh"
                                       && (!requestId || requestId === page.refreshRequestId))) {
                    page.refreshing = false
                    page.refreshRequestId = ""
                    page.patchRejected = event.ok === false
                    page.patchFeedback = String(event.message || (page.patchRejected
                            ? "刷新兼容状态失败。" : "兼容状态已刷新。"))
                }
                return
            }
            if (type === "settingSaved" || type === "settingRejected") {
                if (page.settingRequestId.length > 0 && event.editId === page.settingRequestId) {
                    const failed = type === "settingRejected"
                    page.settingRequestId = ""
                    page.settingSaving = false
                    page.patchRejected = failed
                    page.patchFeedback = failed
                            ? String(event.message || "保存兼容性开关失败。")
                            : String(event.message || "兼容性开关已保存。")
                }
                return
            }
            if (type === "packages" || type === "packageResult"
                    || type === "environmentSnapshot" || type === "components") {
                if (matchesUpdate || matchesInstall
                        || (command === "patches.update"
                            && (!requestId || requestId === page.updateRequestId))
                        || (command === "packages.installCore"
                            && (!requestId || requestId === page.installRequestId))) {
                    const failed = event.ok === false
                    const message = String(event.message || (failed
                            ? "依赖维护操作失败。" : "依赖维护操作已完成。"))
                    if (matchesUpdate || command === "patches.update") {
                        page.updating = false
                        page.updateRequestId = ""
                    }
                    if (matchesInstall || command === "packages.installCore") {
                        page.installingCore = false
                        page.installRequestId = ""
                    }
                    page.patchRejected = failed
                    page.patchFeedback = message
                }
                return
            }
            if (type === "toast") {
                const failed = String(event.severity || "") !== "info"
                if (page.settingSaving && page.settingRequestId.length > 0
                        && (!requestId || requestId === page.settingRequestId)
                        && (command.length === 0 || command === "settings.setValue")) {
                    page.settingRequestId = ""
                    page.settingSaving = false
                    page.patchRejected = failed
                    page.patchFeedback = failed
                            ? String(event.message || "保存兼容性开关失败。")
                            : String(event.message || "兼容性开关已保存。")
                    return
                }
                if (matchesRefresh || (command === "patches.refresh"
                                       && (!requestId || requestId === page.refreshRequestId))) {
                    page.refreshing = false
                    page.refreshRequestId = ""
                    page.patchRejected = failed
                    page.patchFeedback = String(event.message || (failed
                            ? "刷新兼容状态失败。" : "兼容状态已刷新。"))
                    return
                }
                if (matchesUpdate || (command === "patches.update"
                                      && (!requestId || requestId === page.updateRequestId))) {
                    page.updating = false
                    page.updateRequestId = ""
                    page.patchRejected = failed
                    page.patchFeedback = String(event.message || (failed
                            ? "依赖补丁更新失败。" : "依赖补丁已更新。"))
                    return
                }
                if (matchesInstall || (command === "packages.installCore"
                                       && (!requestId || requestId === page.installRequestId))) {
                    page.installingCore = false
                    page.installRequestId = ""
                    page.patchRejected = failed
                    page.patchFeedback = String(event.message || (failed
                            ? "内核依赖安装失败。" : "内核依赖已安装。"))
                }
            }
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

            CjSectionTabs {
                Layout.preferredWidth: 352
                theme: page.theme
                items: page.launcherState.settingsTabs
                current: "advanced"
                onSelected: function(id) { page.navigate(id) }
            }

            CjSectionTabs {
                Layout.preferredWidth: 240
                theme: page.theme
                items: page.launcherState.advancedTabs
                current: "patches"
                onSelected: function(id) { page.navigate(id) }
            }

            CjPageHeader {
                Layout.fillWidth: true
                theme: page.theme
                scenery: true
                title: "补丁管理"
                description: "兼容性开关与当前环境同步，保存后在下一次启动时生效。"
            }

            Rectangle {
                Layout.fillWidth: true
                visible: page.patchFeedback.length > 0
                Layout.preferredHeight: visible ? patchFeedbackText.implicitHeight + 22 : 0
                radius: 10
                color: page.patchRejected ? page.theme.dangerSoft : page.theme.panelRaised
                border.color: page.patchRejected ? page.theme.danger : page.theme.border
                border.width: 1
                Text {
                    id: patchFeedbackText
                    anchors.fill: parent
                    anchors.margins: 11
                    text: page.patchFeedback
                    color: page.patchRejected ? page.theme.danger : page.theme.text
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "当前环境的兼容性设置"
                description: "这些选项由启动器按当前环境管理；它们直接写入当前环境的启动配置。"

                CjEmptyState {
                    Layout.fillWidth: true
                    visible: !page.launcherState.environment
                    theme: page.theme
                    glyph: "◇"
                    title: "尚未配置 ComfyUI 环境"
                    actionText: "配置环境"
                    onAction: page.navigate("environment")
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    visible: !!page.launcherState.environment
                    spacing: 12

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        CjSwitch {
                            theme: page.theme
                            accessibleLabel: "安全启动：跳过自定义节点"
                            checked: page.launcherState.launch.disableCustomNodes === true
                            enabled: page.controlsEnabled
                            onToggled: page.setLaunchFlag("disableCustomNodes", checked)
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Text {
                                text: "安全启动：跳过自定义节点"
                                color: page.theme.text
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                            }
                            Text {
                                Layout.fillWidth: true
                                text: "当第三方插件导致启动失败时，可先禁用全部自定义节点再启动。"
                                color: page.theme.textMuted
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                            }
                        }
                    }

                    Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        CjSwitch {
                            theme: page.theme
                            accessibleLabel: "关闭 CUDA 异步内存分配"
                            checked: page.launcherState.launch.disableCudaMalloc === true
                            enabled: page.controlsEnabled
                            onToggled: page.setLaunchFlag("disableCudaMalloc", checked)
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Text {
                                text: "关闭 CUDA 异步内存分配"
                                color: page.theme.text
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                            }
                            Text {
                                Layout.fillWidth: true
                                text: "在部分显卡驱动或显存紧张环境下，关闭异步分配可避免兼容性崩溃。"
                                color: page.theme.textMuted
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                            }
                        }
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "内核依赖修复"
                description: "重新安装启动器维护的内核依赖，用于修复缺失或损坏的运行组件。"

                RowLayout {
                    spacing: 8
                    CjButton {
                        theme: page.theme
                        tone: "primary"
                        text: page.installingCore ? "正在安装…" : "安装内核依赖"
                        enabled: page.controlsEnabled
                        onClicked: page.installCore()
                    }
                    CjButton {
                        theme: page.theme
                        text: page.updating ? "正在更新…" : "更新依赖补丁"
                        enabled: page.controlsEnabled
                        onClicked: page.updatePatches()
                    }
                    CjButton {
                        theme: page.theme
                        text: page.refreshing ? "刷新中…" : "刷新兼容状态"
                        enabled: page.controlsEnabled
                        onClicked: page.refreshPatches()
                    }
                    CjButton {
                        theme: page.theme
                        text: "打开控制台"
                        onClicked: page.navigate("console")
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "兼容状态"

                Text {
                    Layout.fillWidth: true
                    text: page.busy ? "当前有维护任务正在执行。"
                          : page.launcherState.taskBusy ? "当前有维护任务正在执行。"
                          : page.launcherState.running ? "ComfyUI 正在运行，请停止后再应用需要重启的修改。"
                          : page.launcherState.environment ? "当前环境就绪，可应用兼容性开关。"
                          : "请先添加或选择 ComfyUI 环境。"
                    color: page.theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
                Repeater {
                    model: page.diagnostics
                    delegate: Text {
                        required property var modelData
                        Layout.fillWidth: true
                        text: (modelData.passed ? "✓ " : "! ") + String(modelData.name || "")
                              + "：" + String(modelData.detail || "")
                        color: modelData.passed ? page.theme.success : page.theme.danger
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: page.launcherState.errorText.length > 0
                    text: page.launcherState.errorText
                    color: page.theme.danger
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }
        }
    }
}
