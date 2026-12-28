import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

ScrollView {
    id: page
    objectName: "settingsPage"

    required property MockLauncher adapter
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
                color: theme.text
                font.family: "Segoe UI"
                font.pixelSize: 25
                font.bold: true
            }

            Text {
                text: "调整原型外观并查看当前演示环境"
                color: theme.textMuted
                font.family: "Segoe UI"
                font.pixelSize: 12
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 120
            radius: 13
            color: theme.panel
            border.color: theme.border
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
                        color: theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 15
                        font.bold: true
                    }

                    Text {
                        text: "切换浅色或深色主题"
                        color: theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                }

                Button {
                    id: themeButton
                    objectName: "settingsThemeToggle"
                    checkable: true
                    checked: theme.dark
                    text: theme.dark ? "深色主题" : "浅色主题"
                    onToggled: theme.dark = checked
                    padding: 0
                    Layout.preferredWidth: 120
                    Layout.preferredHeight: 38

                    background: Rectangle {
                        radius: 8
                        color: theme.accentSoft
                        border.color: themeButton.activeFocus ? theme.focusRing : theme.borderStrong
                        border.width: themeButton.activeFocus ? 2 : 1
                    }

                    contentItem: Text {
                        text: themeButton.text
                        color: theme.text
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
            Layout.preferredHeight: 184
            radius: 13
            color: theme.panel
            border.color: theme.border
            border.width: 1

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 17
                spacing: 11

                Text {
                    text: "演示环境"
                    color: theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 15
                    font.bold: true
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: theme.border
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12

                    Text {
                        Layout.preferredWidth: 116
                        text: "环境名称"
                        color: theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }

                    Text {
                        Layout.fillWidth: true
                        text: adapter.environmentName
                        color: theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 13
                        elide: Text.ElideRight
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12

                    Text {
                        Layout.preferredWidth: 116
                        text: "模拟端点"
                        color: theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }

                    Text {
                        Layout.fillWidth: true
                        text: adapter.endpoint
                        color: theme.gold
                        font.family: "Cascadia Mono"
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }

            }
        }
    }
}
