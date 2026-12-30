pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12

TextField {
    id: field

    property Theme theme
    property bool compact: false
    property bool multiline: false

    implicitHeight: compact ? 32 : 38
    leftPadding: 11
    rightPadding: 11
    topPadding: multiline ? 9 : 0
    bottomPadding: multiline ? 9 : 0
    selectByMouse: true
    color: theme ? theme.text : "#ffffff"
    placeholderTextColor: theme ? theme.textFaint : "#888888"
    selectionColor: theme ? theme.accentSoft : "#335577"
    selectedTextColor: theme ? theme.text : "#ffffff"
    font.family: "Segoe UI"
    font.pixelSize: compact ? 11 : 12
    wrapMode: multiline ? TextEdit.Wrap : TextInput.NoWrap

    background: Rectangle {
        radius: 8
        color: field.enabled ? (field.theme ? field.theme.field : "#1b1b1b") : (field.theme ? field.theme.panelRaised : "#222222")
        border.color: field.activeFocus ? (field.theme ? field.theme.focusRing : "#88aaff")
                      : field.hovered ? (field.theme ? field.theme.borderStrong : "#666666")
                      : (field.theme ? field.theme.border : "#444444")
        border.width: field.activeFocus ? 2 : 1
    }
}
