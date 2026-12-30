pragma ComponentBehavior: Bound

import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Rectangle {
    id: root

    property Theme theme
    property var items: []
    property string current: ""
    signal selected(string id)

    implicitHeight: 40
    radius: 10
    color: theme ? theme.surface : "#181818"
    border.color: theme ? theme.border : "#333333"
    border.width: 1

    RowLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        Repeater {
            model: root.items
            delegate: Button {
                id: tab
                required property var modelData
                readonly property string itemId: String(modelData.id || modelData.key || "")
                readonly property string itemLabel: String(modelData.label || modelData.name || "")
                readonly property bool active: root.current === itemId
                Layout.fillWidth: true
                Layout.fillHeight: true
                padding: 0
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus
                onClicked: root.selected(itemId)
                background: Rectangle {
                    radius: 7
                    color: tab.active ? (root.theme ? root.theme.accentSoft : "#332b1c")
                                      : tab.hovered ? (root.theme ? root.theme.hover : "#252525")
                                      : "transparent"
                    border.color: tab.active ? (root.theme ? root.theme.borderStrong : "#776644") : "transparent"
                    border.width: tab.active ? 1 : 0
                }
                contentItem: Text {
                    text: tab.itemLabel
                    textFormat: Text.PlainText
                    color: tab.active ? (root.theme ? root.theme.text : "#ffffff")
                                      : (root.theme ? root.theme.textMuted : "#aaaaaa")
                    font.family: "Segoe UI"
                    font.pixelSize: 12
                    font.weight: tab.active ? Font.DemiBold : Font.Normal
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
            }
        }
    }
}
