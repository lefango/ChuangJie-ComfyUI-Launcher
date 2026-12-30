pragma ComponentBehavior: Bound
import QtQuick 6.12

Rectangle {
    id: button
    objectName: "windowControlButton"

    required property Theme theme
    property string glyph: ""
    property string label: ""
    property bool dangerHover: false
    signal clicked()

    width: 38
    height: 32
    radius: 6
    color: mouse.containsMouse || activeFocus
           ? (button.dangerHover ? "#c33a4c" : button.theme.hover)
           : "transparent"

    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: button.label
    Accessible.onPressAction: button.clicked()
    Keys.onReturnPressed: button.clicked()
    Keys.onSpacePressed: button.clicked()

    Text {
        anchors.centerIn: parent
        text: button.glyph
        color: (mouse.containsMouse || button.activeFocus) && button.dangerHover ? "#ffffff" : button.theme.textMuted
        font.family: "Segoe UI Symbol"
        font.pixelSize: button.glyph === "×" ? 20 : 15
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: button.clicked()
    }
}
