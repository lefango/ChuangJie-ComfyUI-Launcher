import QtQuick 6.12

Item {
    id: root

    property Theme theme
    property string title: ""
    property string description: ""
    property string eyebrow: ""
    property bool scenery: false
    property string glyph: ""
    property int titlePixelSize: 25
    default property alias actions: actionRow.data

    implicitHeight: scenery ? 114 : 54

    Rectangle {
        anchors.fill: parent
        visible: root.scenery && root.theme !== null
        color: root.theme ? root.theme.surface : "transparent"
        radius: 15
        clip: true

        Image {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Math.min(parent.width, parent.height * 2.75)
            source: root.scenery && root.theme ? root.theme.scenerySource : ""
            fillMode: Image.PreserveAspectCrop
            horizontalAlignment: Image.AlignRight
            asynchronous: true
        }

        Rectangle {
            anchors.fill: parent
            radius: 15
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.12; color: root.theme ? root.theme.surface : "transparent" }
                GradientStop {
                    position: 0.53
                    color: root.theme ? Qt.alpha(root.theme.surface, 0.72) : "transparent"
                }
                GradientStop { position: 1.0; color: "transparent" }
            }
            border.width: 1
            border.color: root.theme ? root.theme.border : "transparent"
        }
    }

    Rectangle {
        id: glyphBackground
        visible: root.glyph.length > 0
        width: visible ? 36 : 0
        height: 36
        anchors.left: parent.left
        anchors.leftMargin: root.scenery ? 26 : 0
        anchors.verticalCenter: parent.verticalCenter
        radius: 10
        color: root.theme ? root.theme.field : "transparent"
        border.color: root.theme ? root.theme.border : "transparent"

        Text {
            anchors.centerIn: parent
            text: root.glyph
            color: root.theme ? root.theme.accent : "#ffffff"
            font.family: "Segoe UI Symbol"
            font.pixelSize: 16
        }
    }

    Column {
        anchors.left: glyphBackground.right
        anchors.leftMargin: glyphBackground.visible ? 14 : 0
        anchors.right: actionRow.left
        anchors.rightMargin: 14
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2

        Text {
            visible: root.eyebrow.length > 0
            text: root.eyebrow
            color: root.theme ? root.theme.textFaint : "#888888"
            font.family: "Segoe UI"
            font.pixelSize: 10
            font.letterSpacing: 0.7
        }
        Text {
            width: parent.width
            text: root.title
            textFormat: Text.PlainText
            color: root.theme ? root.theme.text : "#ffffff"
            font.family: "Segoe UI"
            font.pixelSize: root.titlePixelSize
            font.weight: Font.Bold
            elide: Text.ElideRight
        }
        Text {
            visible: root.description.length > 0
            width: parent.width
            text: root.description
            textFormat: Text.PlainText
            color: root.theme ? root.theme.textMuted : "#aaaaaa"
            font.family: "Segoe UI"
            font.pixelSize: 12
            elide: Text.ElideRight
        }
    }

    Row {
        id: actionRow
        anchors.right: parent.right
        anchors.rightMargin: root.scenery ? 24 : 0
        anchors.verticalCenter: parent.verticalCenter
        spacing: 8
    }
}
