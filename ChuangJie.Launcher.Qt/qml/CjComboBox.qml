pragma ComponentBehavior: Bound

import QtQuick 6.12
import QtQuick.Controls 6.12

ComboBox {
    id: box

    property Theme theme
    property bool compact: false

    implicitHeight: compact ? 32 : 38
    font.family: "Segoe UI"
    font.pixelSize: compact ? 11 : 12
    hoverEnabled: true
    Accessible.name: displayText

    contentItem: Text {
        text: box.displayText
        textFormat: Text.PlainText
        color: box.enabled ? (box.theme ? box.theme.text : "#ffffff")
                           : (box.theme ? box.theme.textFaint : "#777777")
        font: box.font
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        leftPadding: 10
        rightPadding: 28
    }

    indicator: Text {
        x: box.width - width - 10
        y: (box.height - height) / 2
        text: "⌄"
        color: box.theme ? box.theme.textMuted : "#aaaaaa"
        font.family: "Segoe UI Symbol"
        font.pixelSize: 13
    }

    background: Rectangle {
        radius: 8
        color: box.enabled ? (box.theme ? box.theme.field : "#1b1b1b")
                           : (box.theme ? box.theme.panelRaised : "#222222")
        border.color: box.activeFocus ? (box.theme ? box.theme.focusRing : "#88aaff")
                      : box.hovered ? (box.theme ? box.theme.borderStrong : "#666666")
                      : (box.theme ? box.theme.border : "#444444")
        border.width: box.activeFocus ? 2 : 1
    }

    delegate: ItemDelegate {
        id: option

        required property var modelData
        required property int index
        width: box.width
        height: 34
        highlighted: box.highlightedIndex === index
        hoverEnabled: true
        text: String(modelData ?? "")
        background: Rectangle {
            color: option.highlighted ? (box.theme ? box.theme.hover : "#333333") : "transparent"
        }
        contentItem: Text {
            text: option.text
            textFormat: Text.PlainText
            color: box.theme ? box.theme.text : "#ffffff"
            font: box.font
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            leftPadding: 10
            rightPadding: 10
        }
    }

    popup: Popup {
        y: box.height + 4
        width: box.width
        implicitHeight: Math.min(contentItem.implicitHeight + 10, 320)
        padding: 5
        background: Rectangle {
            radius: 9
            color: box.theme ? box.theme.surface : "#222222"
            border.color: box.theme ? box.theme.borderStrong : "#555555"
            border.width: 1
        }
        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: box.popup.visible ? box.delegateModel : null
            currentIndex: box.highlightedIndex
            boundsBehavior: Flickable.StopAtBounds
            ScrollIndicator.vertical: ScrollIndicator {}
        }
    }
}
