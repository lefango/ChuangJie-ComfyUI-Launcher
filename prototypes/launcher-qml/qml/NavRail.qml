import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Rectangle {
    id: rail
    objectName: "navigationRail"

    required property Theme theme
    required property string environmentName
    property string currentPage: "dashboard"
    signal navigate(string page)

    color: theme.sidebar
    border.color: theme.border
    border.width: 1
    radius: 14

    ListModel {
        id: navItems
        ListElement { page: "dashboard"; label: "启动台"; glyph: "▣" }
        ListElement { page: "logs"; label: "运行日志"; glyph: "≡" }
        ListElement { page: "settings"; label: "设置"; glyph: "⚙" }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 50
            spacing: 10

            Rectangle {
                Layout.preferredWidth: 36
                Layout.preferredHeight: 36
                radius: 10
                color: theme.accent

                Text {
                    anchors.centerIn: parent
                    text: "创"
                    color: theme.window
                    font.family: "Segoe UI"
                    font.pixelSize: 19
                    font.bold: true
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1

                Text {
                    Layout.fillWidth: true
                    text: "创界"
                    color: theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 18
                    font.bold: true
                }

                Text {
                    Layout.fillWidth: true
                    text: "ComfyUI 启动器"
                    color: theme.textMuted
                    font.family: "Segoe UI"
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }
            }
        }

        Item { Layout.preferredHeight: 22 }

        Text {
            Layout.fillWidth: true
            text: "工作区"
            color: theme.textFaint
            font.family: "Segoe UI"
            font.pixelSize: 11
        }

        Item { Layout.preferredHeight: 8 }

        Repeater {
            model: navItems

            delegate: Button {
                id: navButton
                required property string page
                required property string label
                required property string glyph

                objectName: "nav" + page
                Layout.fillWidth: true
                Layout.preferredHeight: 42
                Layout.bottomMargin: 5
                checkable: true
                checked: rail.currentPage === page
                text: label
                onClicked: rail.navigate(page)
                padding: 0

                background: Rectangle {
                    radius: 9
                    color: navButton.checked ? theme.accentSoft : "transparent"
                    border.color: navButton.activeFocus
                                    ? theme.focusRing
                                    : navButton.checked ? theme.borderStrong : "transparent"
                    border.width: navButton.activeFocus || navButton.checked ? 1 : 0
                }

                contentItem: RowLayout {
                    spacing: 10
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: 11
                    anchors.rightMargin: 10

                    Text {
                        Layout.preferredWidth: 21
                        text: navButton.glyph
                        color: navButton.checked ? theme.accent : theme.textFaint
                        font.family: "Segoe UI Symbol"
                        font.pixelSize: 16
                        horizontalAlignment: Text.AlignHCenter
                    }

                    Text {
                        Layout.fillWidth: true
                        text: navButton.label
                        color: navButton.checked ? theme.text : theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 14
                        verticalAlignment: Text.AlignVCenter
                    }

                    Text {
                        visible: navButton.checked
                        text: "›"
                        color: theme.gold
                        font.family: "Segoe UI"
                        font.pixelSize: 18
                    }
                }
            }
        }

        Item { Layout.fillHeight: true }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 86
            radius: 10
            color: theme.panelRaised
            border.color: theme.border
            border.width: 1

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 11
                spacing: 4

                Text {
                    text: "当前环境"
                    color: theme.textFaint
                    font.family: "Segoe UI"
                    font.pixelSize: 11
                }

                Text {
                    Layout.fillWidth: true
                    text: rail.environmentName
                    color: theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 13
                    font.bold: true
                    elide: Text.ElideRight
                }

                Text {
                    text: "原型模拟"
                    color: theme.gold
                    font.family: "Segoe UI"
                    font.pixelSize: 10
                }
            }
        }
    }
}
