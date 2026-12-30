import QtQuick 6.12
import QtQuick.Controls 6.12

Switch {
    id: control

    property Theme theme
    property string accessibleLabel: ""

    implicitWidth: 42
    implicitHeight: 24
    padding: 0
    hoverEnabled: true
    Accessible.name: accessibleLabel

    indicator: Rectangle {
        x: 0
        y: 2
        width: 42
        height: 20
        radius: 10
        color: control.checked
               ? (control.enabled ? (control.theme ? control.theme.accent : "#ddbb77") : (control.theme ? control.theme.borderStrong : "#666666"))
               : (control.theme ? control.theme.border : "#555555")
        border.color: control.activeFocus ? (control.theme ? control.theme.focusRing : "#88aaff") : "transparent"
        border.width: control.activeFocus ? 2 : 0

        Rectangle {
            x: control.checked ? parent.width - width - 2 : 2
            y: 2
            width: 16
            height: 16
            radius: 8
            color: control.theme ? control.theme.surface : "#ffffff"
            Behavior on x { NumberAnimation { duration: 100; easing.type: Easing.OutCubic } }
        }
    }
}
