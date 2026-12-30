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

    function setLaunchFlag(name, value) {
        const payload = {
            "scope": "launch",
            "name": name,
            "value": value
        }
        if (launcherState.currentProfileId) payload.profileId = launcherState.currentProfileId
        return adapter.sendCommand("settings.setValue", payload)
    }
    function refreshPatches() {
        if (launcherState.environment && launcherState.currentProfileId)
            adapter.sendCommand("patches.refresh", { "profileId": launcherState.currentProfileId })
    }

    onActiveChanged: if (active && ready) refreshPatches()
    Component.onCompleted: if (active && ready) refreshPatches()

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
                            enabled: page.ready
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
                            enabled: page.ready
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
                        text: "安装内核依赖"
                        enabled: page.ready
                        onClicked: page.adapter.sendCommand("packages.installCore")
                    }
                    CjButton {
                        theme: page.theme
                        text: "更新依赖补丁"
                        enabled: page.ready
                        onClicked: page.adapter.sendCommand("patches.update", {
                            "profileId": page.launcherState.currentProfileId
                        })
                    }
                    CjButton {
                        theme: page.theme
                        text: "刷新兼容状态"
                        enabled: page.ready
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
                    text: page.launcherState.taskBusy ? "当前有维护任务正在执行。"
                          : page.launcherState.running ? "ComfyUI 正在运行，请停止后再应用需要重启的修改。"
                          : page.launcherState.environment ? "当前环境就绪，可应用兼容性开关。"
                          : "请先添加或选择 ComfyUI 环境。"
                    color: page.theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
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
