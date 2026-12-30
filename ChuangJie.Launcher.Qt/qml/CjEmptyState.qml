import QtQuick 6.12
import QtQuick.Layouts 6.12

Item {
    id: root

    property Theme theme
    property string glyph: "◇"
    property string title: ""
    property string detail: ""
    property string actionText: ""
    signal action()

    implicitHeight: 190

    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - 40, 440)
        spacing: 8

        Text {
            Layout.alignment: Qt.AlignHCenter
            text: root.glyph
            color: root.theme ? root.theme.textFaint : "#888888"
            font.family: "Segoe UI Symbol"
            font.pixelSize: 30
        }
        Text {
            Layout.fillWidth: true
            text: root.title
            textFormat: Text.PlainText
            color: root.theme ? root.theme.text : "#ffffff"
            font.family: "Segoe UI"
            font.pixelSize: 14
            font.weight: Font.DemiBold
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
        }
        Text {
            visible: root.detail.length > 0
            Layout.fillWidth: true
            text: root.detail
            textFormat: Text.PlainText
            color: root.theme ? root.theme.textMuted : "#aaaaaa"
            font.family: "Segoe UI"
            font.pixelSize: 11
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
        }
        CjButton {
            visible: root.actionText.length > 0
            Layout.alignment: Qt.AlignHCenter
            theme: root.theme
            text: root.actionText
            compact: true
            onClicked: root.action()
        }
    }
}
