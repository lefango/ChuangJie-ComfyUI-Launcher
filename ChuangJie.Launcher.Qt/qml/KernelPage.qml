pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Item {
    id: page
    objectName: "kernelPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string currentRoute: "versions"
    property bool active: false
    signal navigate(string route)
    signal notify(string message)

    property string selectedRevision: ""
    property bool confirmSwitch: false

    readonly property var tabs: [
        { "id": "versions", "label": "ComfyUI 内核" },
        { "id": "environment", "label": "环境设置" },
        { "id": "python", "label": "Python" },
        { "id": "torch", "label": "CUDA" },
        { "id": "git", "label": "Git" }
    ]
    readonly property bool working: launcherState.taskBusy || launcherState.switchingEnvironment
                                    || launcherState.launchState === "Starting"
                                    || launcherState.launchState === "Stopping"
    readonly property bool blocked: working || launcherState.running
    readonly property var stableList: {
        const all = launcherState.versions || []
        const stable = all.filter(function(item) {
            return item && item.kind === "稳定版" && /^v?\d+(\.\d+){1,3}$/.test(String(item.name || ""))
        })
        return stable.length > 0 ? stable : all
    }
    readonly property var currentVersion: {
        for (let index = 0; index < stableList.length; ++index) {
            if (stableList[index].isCurrent === true) return stableList[index]
        }
        return null
    }
    readonly property var selectedVersion: {
        for (let index = 0; index < stableList.length; ++index) {
            if (stableList[index].name === selectedRevision) return stableList[index]
        }
        return currentVersion || (stableList.length > 0 ? stableList[0] : null)
    }

    function refreshKernel() {
        if (!launcherState.environment || !launcherState.currentProfileId) return
        adapter.sendCommand("kernel.refresh", { "profileId": launcherState.currentProfileId })
    }
    function switchKernel() {
        if (!selectedVersion || blocked || selectedVersion.isCurrent) return
        const revision = String(selectedVersion.name || "")
        if (!adapter.sendCommand("kernel.switch", {
                "revision": revision,
                "profileId": launcherState.currentProfileId
            })) {
            notify("未能提交版本切换。")
        }
    }
    function fmtDate(value) {
        if (!value) return "—"
        const date = new Date(String(value))
        if (Number.isNaN(date.getTime())) return String(value)
        const pad = function(number) { return String(number).padStart(2, "0") }
        return date.getFullYear() + "-" + pad(date.getMonth() + 1) + "-" + pad(date.getDate())
                + " " + pad(date.getHours()) + ":" + pad(date.getMinutes())
    }

    onActiveChanged: if (active && launcherState.environment && launcherState.currentProfileId) refreshKernel()
    Component.onCompleted: if (active && launcherState.environment && launcherState.currentProfileId) refreshKernel()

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
                Layout.preferredWidth: 490
                theme: page.theme
                items: page.tabs
                current: "versions"
                onSelected: function(id) { page.navigate(id) }
            }

            CjPageHeader {
                Layout.fillWidth: true
                theme: page.theme
                scenery: true
                glyph: "{ }"
                titlePixelSize: 16
                title: page.launcherState.environment
                       ? String(page.launcherState.environment.name || "ComfyUI 环境")
                       : "尚未添加 ComfyUI 环境"
                description: page.launcherState.environment
                             ? String(page.launcherState.environment.comfyPath || "未设置 ComfyUI 路径")
                             : "首次使用可安装并初始化 ComfyUI，也可以添加本机已有环境。"

                CjButton {
                    visible: !page.launcherState.environment
                    theme: page.theme
                    tone: "primary"
                    text: "安装并初始化 ComfyUI"
                    enabled: !page.working && !page.launcherState.running
                    onClicked: page.adapter.sendCommand("kernel.installFirst")
                }
                CjButton {
                    theme: page.theme
                    text: "添加本机环境"
                    enabled: !page.blocked
                    onClicked: page.adapter.sendCommand("environment.add")
                }
            }

            CjCard {
                Layout.fillWidth: true
                Layout.preferredHeight: 430
                theme: page.theme

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text {
                            text: "正式版本"
                            color: page.theme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                        }
                        Text {
                            text: page.stableList.length + " 个版本"
                                  + (page.currentVersion ? " · 当前 " + page.currentVersion.name : "")
                            color: page.theme.textMuted
                            font.family: "Segoe UI"
                            font.pixelSize: 11
                        }
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "刷新版本列表"
                        enabled: !page.working && !!page.launcherState.environment && !!page.launcherState.currentProfileId
                        onClicked: page.refreshKernel()
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: page.theme.border
                }

                CjEmptyState {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    visible: page.stableList.length === 0
                    theme: page.theme
                    glyph: "⌘"
                    title: page.launcherState.environment ? "暂无正式版，请刷新列表。" : "初始化环境后，这里会显示可切换的 ComfyUI 正式版。"
                }

                ListView {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 260
                    visible: page.stableList.length > 0
                    clip: true
                    spacing: 6
                    model: page.stableList
                    boundsBehavior: Flickable.StopAtBounds

                    delegate: Rectangle {
                        id: versionRow
                        required property var modelData
                        required property int index
                        readonly property bool current: modelData.isCurrent === true
                        readonly property bool selected: page.selectedVersion && page.selectedVersion.name === modelData.name
                        width: ListView.view.width
                        height: 48
                        radius: 8
                        color: selected ? page.theme.accentSoft : page.theme.panelRaised
                        border.color: selected ? page.theme.borderStrong : page.theme.border
                        border.width: 1

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: page.selectedRevision = String(versionRow.modelData.name || "")
                        }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 12
                            Text {
                                Layout.preferredWidth: 180
                                text: String(versionRow.modelData.name || "")
                                color: page.theme.text
                                font.family: "Cascadia Mono"
                                font.pixelSize: 12
                                font.weight: versionRow.current ? Font.DemiBold : Font.Normal
                                elide: Text.ElideRight
                            }
                            Text {
                                visible: versionRow.current
                                text: "当前"
                                color: page.theme.accent
                                font.family: "Segoe UI"
                                font.pixelSize: 10
                            }
                            Text {
                                Layout.fillWidth: true
                                text: page.fmtDate(versionRow.modelData.publishedAt || versionRow.modelData.date)
                                color: page.theme.textMuted
                                font.family: "Segoe UI"
                                font.pixelSize: 11
                                horizontalAlignment: Text.AlignRight
                            }
                            Text {
                                text: versionRow.selected ? "●" : "○"
                                color: versionRow.selected ? page.theme.accent : page.theme.textFaint
                                font.family: "Segoe UI Symbol"
                                font.pixelSize: 14
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    Text {
                        Layout.fillWidth: true
                        text: page.launcherState.running ? "请先停止 ComfyUI 再切换版本。"
                              : page.selectedVersion ? "已选择 " + page.selectedVersion.name : "请选择版本"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                    CjButton {
                        theme: page.theme
                        tone: "primary"
                        text: "切换版本"
                        enabled: !page.blocked && !!page.selectedVersion && !page.selectedVersion.isCurrent
                        onClicked: page.confirmSwitch = true
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "当前环境概览"

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 18
                    rowSpacing: 8
                    Text { text: "环境名称"; color: page.theme.textMuted; font.pixelSize: 11 }
                    Text { Layout.fillWidth: true; text: page.launcherState.environment ? String(page.launcherState.environment.name || "—") : "未配置"; color: page.theme.text; font.pixelSize: 12; elide: Text.ElideRight }
                    Text { text: "Python"; color: page.theme.textMuted; font.pixelSize: 11 }
                    Text {
                        Layout.fillWidth: true
                        readonly property var detection: page.launcherState.componentPages.torch && page.launcherState.componentPages.torch.detection
                                                        ? page.launcherState.componentPages.torch.detection
                                                        : page.launcherState.componentPages.python && page.launcherState.componentPages.python.detection
                                                          ? page.launcherState.componentPages.python.detection : null
                        text: detection ? [detection.pythonVersion, detection.platform].filter(Boolean).join(" · ") : "待检测"
                        color: page.theme.text
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    Text { text: "PyTorch / CUDA"; color: page.theme.textMuted; font.pixelSize: 11 }
                    Text {
                        Layout.fillWidth: true
                        readonly property var detection: page.launcherState.componentPages.torch && page.launcherState.componentPages.torch.detection
                                                        ? page.launcherState.componentPages.torch.detection : null
                        text: detection ? [detection.torchVersion, detection.cudaRuntime ? "CUDA " + detection.cudaRuntime : ""].filter(Boolean).join(" · ") : "待检测"
                        color: page.theme.text
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    Text { text: "依赖状态"; color: page.theme.textMuted; font.pixelSize: 11 }
                    Text {
                        Layout.fillWidth: true
                        text: !page.launcherState.environment ? "未配置环境"
                              : page.launcherState.packages.length > 0 ? "已读取 · " + page.launcherState.packages.length + " 个软件包" : "待检测"
                        color: page.theme.text
                        font.pixelSize: 12
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "环境工具与维护"
                description: "检查运行环境、导出快照或进入组件维护。"

                Flow {
                    Layout.fillWidth: true
                    spacing: 8
                    CjButton { theme: page.theme; compact: true; text: "环境检查"; enabled: !page.blocked; onClicked: page.adapter.sendCommand("environment.check") }
                    CjButton { theme: page.theme; compact: true; text: "刷新依赖"; enabled: !page.blocked; onClicked: page.adapter.sendCommand("packages.refresh") }
                    CjButton { theme: page.theme; compact: true; text: "安装 requirements"; enabled: !page.blocked; onClicked: page.adapter.sendCommand("packages.installRequirements") }
                    CjButton { theme: page.theme; compact: true; text: "安装内核依赖"; enabled: !page.blocked; onClicked: page.adapter.sendCommand("packages.installCore") }
                    CjButton { theme: page.theme; compact: true; text: "导出快照"; enabled: !page.blocked; onClicked: page.adapter.sendCommand("environment.exportSnapshot") }
                    CjButton { theme: page.theme; compact: true; text: "管理镜像源"; onClicked: page.navigate("settings") }
                    CjButton { theme: page.theme; compact: true; text: "打开控制台"; onClicked: page.navigate("console") }
                }
                Text {
                    Layout.fillWidth: true
                    visible: page.launcherState.canRollbackComponents
                    text: "存在可用的组件恢复点，可在 Python / CUDA / Git 页面执行恢复。"
                    color: page.theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }
        }
    }

    CjConfirmDialog {
        id: switchDialog
        theme: page.theme
        title: "确认切换内核版本"
        message: (page.launcherState.environment ? String(page.launcherState.environment.name || "当前环境") : "当前环境")
                 + " · " + (page.currentVersion ? String(page.currentVersion.name || "") : "当前版本")
                 + " → " + (page.selectedVersion ? String(page.selectedVersion.name || "") : "")
                 + "\n\n将自动检查依赖并仅安装或更新必要软件包。切换失败时会尝试恢复原版本。"
        confirmText: "确认切换"
        onConfirmed: {
            page.confirmSwitch = false
            page.switchKernel()
        }
        onClosed: page.confirmSwitch = false
    }

    Connections {
        target: page
        function onConfirmSwitchChanged() {
            if (page.confirmSwitch) {
                switchDialog.open()
            } else if (switchDialog.opened) {
                switchDialog.close()
            }
        }
    }
}
