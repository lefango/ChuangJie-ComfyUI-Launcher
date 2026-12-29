import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

ScrollView {
    id: page
    objectName: "settingsPage"

    required property LauncherAdapter adapter
    required property Theme theme

    clip: true
    contentWidth: availableWidth
    ScrollBar.vertical.policy: ScrollBar.AsNeeded

    ColumnLayout {
        width: page.availableWidth
        spacing: 14

        ColumnLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 52
            spacing: 2
            Text {
                text: "设置"
                color: page.theme.text
                font.family: "Segoe UI"
                font.pixelSize: 25
                font.bold: true
            }
            Text {
                text: "外观与当前启动器状态"
                color: page.theme.textMuted
                font.family: "Segoe UI"
                font.pixelSize: 12
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 112
            radius: 13
            color: page.theme.panel
            border.color: page.theme.border
            border.width: 1
            RowLayout {
                anchors.fill: parent
                anchors.margins: 17
                spacing: 18
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 5
                    Text {
                        text: "外观"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 15
                        font.bold: true
                    }
                    Text {
                        text: "切换浅色或深色主题"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                }
                Button {
                    id: themeToggle
                    objectName: "settingsThemeToggle"
                    Layout.preferredWidth: 120
                    Layout.preferredHeight: 38
                    text: page.theme.dark ? "切换到浅色" : "切换到深色"
                    onClicked: page.adapter.sendCommand("settings.setTheme", {
                        "theme": page.theme.dark ? "light" : "gold"
                    })
                    background: Rectangle {
                        radius: 8
                        color: page.theme.accentSoft
                        border.color: themeToggle.activeFocus ? page.theme.focusRing : page.theme.borderStrong
                        border.width: themeToggle.activeFocus ? 2 : 1
                    }
                    contentItem: Text {
                        text: themeToggle.text
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 148
            radius: 13
            color: page.theme.panel
            border.color: page.theme.border
            border.width: 1
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 17
                spacing: 10
                Text {
                    text: "当前环境"
                    color: page.theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 15
                    font.bold: true
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: page.theme.border
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 16
                    rowSpacing: 8
                    Text {
                        text: "名称"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.adapter.environmentName.length > 0 ? page.adapter.environmentName : "未选择"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                    }
                    Text {
                        text: "环境标识"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.adapter.currentProfileId.length > 0 ? page.adapter.currentProfileId : "无"
                        color: page.theme.text
                        font.family: "Cascadia Mono"
                        font.pixelSize: 11
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                    }
                    Text {
                        text: "服务地址"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.adapter.comfyAddress.length > 0 ? page.adapter.comfyAddress : "未运行"
                        color: page.theme.text
                        font.family: "Cascadia Mono"
                        font.pixelSize: 11
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 206
            radius: 13
            color: page.theme.panel
            border.color: page.theme.border
            border.width: 1
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 15
                spacing: 10
                Text {
                    text: "状态快照"
                    color: page.theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 15
                    font.bold: true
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
                    columns: 2
                    columnSpacing: 16
                    rowSpacing: 9
                    Text {
                    Text {
                        text: "状态摘要"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.adapter.snapshot.status || page.adapter.status
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                    }
                        text: "启动状态"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.adapter.launchState
                        textFormat: Text.PlainText
                        color: page.theme.stateColor(page.adapter.launchState)
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        text: "服务"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.adapter.running ? "正在运行" : "已停止"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        text: "活动任务"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.adapter.taskBusy ? "处理中" : "无"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        text: "当前主题"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.adapter.theme
                        textFormat: Text.PlainText
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                }
            }
        }
    }
}



