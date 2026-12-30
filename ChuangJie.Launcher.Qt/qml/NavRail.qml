pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Rectangle {
    id: rail
    objectName: "navigationRail"

    required property Theme theme
    required property string environmentName
    required property string backendLabel
    property string currentPage: "home"
    property bool expanded: true
    property string appVersion: "C++23"
    signal navigate(string page)

    color: rail.theme.window
    border.color: rail.theme.border
    border.width: 0

    readonly property color inactiveText: Qt.lighter(rail.theme.textMuted, 1.08)

    ListModel {
        id: navItems
        ListElement { route: "home"; label: "启动台"; glyph: "⌂" }
        ListElement { route: "canvas"; label: "工作画布"; glyph: "◫" }
        ListElement { route: "agents"; label: "智能体"; glyph: "✦" }
        ListElement { route: "models"; label: "模型管理"; glyph: "▣" }
        ListElement { route: "materials"; label: "素材管理"; glyph: "▧" }
        ListElement { route: "plugins"; label: "插件管理"; glyph: "⬡" }
        ListElement { route: "versions"; label: "环境管理"; glyph: "◫" }
        ListElement { route: "console"; label: "控制台"; glyph: "≡" }
        ListElement { route: "settings"; label: "设置"; glyph: "⚙" }
    }

    Rectangle {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 1
        color: rail.theme.border
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(84, Math.min(120, rail.height * 0.12))

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: rail.expanded ? Math.max(20, Math.min(34, rail.width * 0.14)) : 14
                anchors.rightMargin: rail.expanded ? 12 : 0
                spacing: 13

                Image {
                    Layout.preferredWidth: 43
                    Layout.preferredHeight: 43
                    Layout.alignment: Qt.AlignVCenter
                    source: "qrc:/qt/qml/ChuangJie/Launcher/chuangjie.svg"
                    sourceSize.width: 86
                    sourceSize.height: 86
                    fillMode: Image.PreserveAspectFit
                    visible: rail.expanded
                }
                Rectangle {
                    visible: !rail.expanded
                    Layout.preferredWidth: 40
                    Layout.preferredHeight: 40
                    radius: 11
                    color: rail.theme.accentSoft
                    Text {
                        anchors.centerIn: parent
                        text: "创"
                        color: rail.theme.accent
                        font.family: "Segoe UI"
                        font.pixelSize: 20
                        font.bold: true
                    }
                }

                ColumnLayout {
                    visible: rail.expanded
                    Layout.fillWidth: true
                    spacing: 0
                    Text {
                        Layout.fillWidth: true
                        text: "创界"
                        color: rail.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 23
                        font.weight: Font.Bold
                        elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "ComfyUI 启动器"
                        color: rail.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }
            }
        }

        Flickable {
            id: navFlick
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: navColumn.implicitHeight + 12
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: navColumn
                x: 13
                y: 6
                width: navFlick.width - 26
                spacing: 6

                Repeater {
                    model: navItems
                    delegate: Item {
                        id: navDelegate
                        required property string route
                        required property string label
                        required property string glyph
                        readonly property string compatibilityName: route === "home"
                                                                   ? "navdashboard"
                                                                   : route === "console" ? "navlogs"
                                                                   : route === "settings" ? "navsettings"
                                                                   : "nav" + route
                        width: navColumn.width
                        height: route === "models"
                                ? Math.max(43, Math.min(54, rail.height * 0.0555)) + 34
                                : Math.max(43, Math.min(54, rail.height * 0.0555))

                        Rectangle {
                            visible: navDelegate.route === "models"
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.topMargin: 8
                            height: 1
                            color: rail.theme.border
                        }

                        Button {
                            id: navSurface
                            objectName: navDelegate.compatibilityName
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: Math.max(43, Math.min(54, rail.height * 0.0555))
                            padding: 0
                            text: navDelegate.label
                            onClicked: rail.navigate(navDelegate.route)
                            background: Rectangle {
                                radius: 11
                                border.width: navSurface.visualFocus ? 2 : 0
                                border.color: rail.theme.focusRing
                                color: rail.currentPage === navDelegate.route
                                       ? rail.theme.accentSoft
                                       : navSurface.hovered ? rail.theme.field : "transparent"

                                Rectangle {
                                    visible: rail.currentPage === navDelegate.route
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 3
                                    height: parent.height * 0.42
                                    radius: 2
                                    color: rail.theme.accent
                                }
                            }
                            contentItem: Item {
                                Row {
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: parent.left
                                    anchors.leftMargin: rail.expanded
                                                      ? Math.max(16, Math.min(26, rail.width * 0.1))
                                                      : Math.round((parent.width - 19) / 2)
                                    spacing: 15

                                    Text {
                                        width: 20
                                        height: 22
                                        text: navDelegate.glyph
                                        color: rail.currentPage === navDelegate.route
                                               ? rail.theme.accent : rail.inactiveText
                                        font.family: "Segoe UI Symbol"
                                        font.pixelSize: 18
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    Text {
                                        visible: rail.expanded
                                        text: navDelegate.label
                                        color: rail.currentPage === navDelegate.route
                                               ? rail.theme.accent
                                               : navSurface.hovered ? rail.theme.text : rail.inactiveText
                                        font.family: "Segoe UI"
                                        font.pixelSize: 15
                                        font.weight: rail.currentPage === navDelegate.route
                                                     ? Font.DemiBold : Font.Normal
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            Layout.leftMargin: rail.expanded ? 25 : 12
            Layout.rightMargin: rail.expanded ? 25 : 12
            color: rail.theme.border
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: rail.expanded ? 72 : 62
            Layout.leftMargin: rail.expanded ? 25 : 0
            Layout.rightMargin: rail.expanded ? 25 : 0
            Layout.topMargin: 10
            Layout.bottomMargin: 12
            spacing: 2

            Text {
                Layout.alignment: rail.expanded ? Qt.AlignLeft : Qt.AlignHCenter
                text: rail.expanded ? "v" + rail.appVersion : "v"
                color: rail.theme.textMuted
                font.family: "Segoe UI"
                font.pixelSize: rail.expanded ? 12 : 11
            }
            Text {
                visible: rail.expanded
                Layout.fillWidth: true
                text: rail.environmentName.length > 0 ? rail.environmentName : "未选择环境"
                color: rail.theme.text
                font.family: "Segoe UI"
                font.pixelSize: 12
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Text {
                visible: rail.expanded
                Layout.fillWidth: true
                text: rail.backendLabel
                color: rail.theme.accent
                font.family: "Segoe UI"
                font.pixelSize: 10
                elide: Text.ElideRight
            }
        }
    }
}
