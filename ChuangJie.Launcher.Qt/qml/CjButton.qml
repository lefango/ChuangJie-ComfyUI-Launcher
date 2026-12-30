import QtQuick 6.12
import QtQuick.Controls 6.12

Button {
    id: control

    property Theme theme
    property string tone: "outline"
    property bool compact: false
    property bool destructive: false

    implicitHeight: compact ? 30 : 38
    implicitWidth: Math.max(compact ? 58 : 76, contentText.implicitWidth + (compact ? 22 : 30))
    padding: 0
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus

    readonly property bool filled: tone === "primary"
    readonly property bool quiet: tone === "ghost"
    readonly property color foreground: {
        if (!enabled) return theme ? theme.textFaint : "#777777"
        if (filled) return theme ? theme.accentText : "#ffffff"
        if (destructive) return theme ? theme.danger : "#c33"
        return theme ? theme.text : "#111111"
    }
    readonly property color fillColor: {
        if (!theme) return "transparent"
        if (filled) return enabled ? theme.accent : theme.panelRaised
        if (destructive) return hovered ? theme.dangerSoft : "transparent"
        if (quiet) return hovered ? theme.hover : "transparent"
        return hovered ? theme.hover : theme.panelRaised
    }
    readonly property color strokeColor: {
        if (!theme) return "transparent"
        if (activeFocus) return theme.focusRing
        if (filled) return "transparent"
        if (destructive) return hovered ? theme.danger : theme.border
        return hovered ? theme.borderStrong : theme.border
    }

    background: Rectangle {
        radius: control.compact ? 7 : 9
        color: control.fillColor
        border.color: control.strokeColor
        border.width: control.activeFocus ? 2 : 1
        Behavior on color { ColorAnimation { duration: 90 } }
    }

    contentItem: Text {
        id: contentText
        text: control.text
        textFormat: Text.PlainText
        color: control.foreground
        font.family: "Segoe UI"
        font.pixelSize: control.compact ? 11 : 12
        font.weight: control.filled ? Font.DemiBold : Font.Normal
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        leftPadding: control.compact ? 10 : 14
        rightPadding: control.compact ? 10 : 14
    }
}
