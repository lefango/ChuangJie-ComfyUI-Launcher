pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Layouts 6.12

Rectangle {
    id: card

    property Theme theme
    property string title: ""
    property string description: ""
    default property alias content: body.data

    implicitHeight: body.implicitHeight + 32
    radius: 13
    color: theme ? theme.surface : "#181818"
    border.color: theme ? theme.border : "#333333"
    border.width: 1

    ColumnLayout {
        id: body
        anchors.fill: parent
        anchors.margins: 16
        spacing: 10

        Text {
            Layout.fillWidth: true
            visible: card.title.length > 0
            text: card.title
            textFormat: Text.PlainText
            color: card.theme ? card.theme.text : "#ffffff"
            font.family: "Segoe UI"
            font.pixelSize: 14
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }
        Text {
            Layout.fillWidth: true
            visible: card.description.length > 0
            text: card.description
            textFormat: Text.PlainText
            color: card.theme ? card.theme.textMuted : "#aaaaaa"
            font.family: "Segoe UI"
            font.pixelSize: 11
            wrapMode: Text.WordWrap
        }
    }
}
