import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Dialog {
    id: dialog

    property Theme theme
    property string message: ""
    property string confirmText: "确认"
    property string cancelText: "取消"
    property bool destructive: false
    signal confirmed()

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    anchors.centerIn: Overlay.overlay
    width: Math.min(520, Overlay.overlay ? Overlay.overlay.width - 48 : 520)
    padding: 20

    background: Rectangle {
        radius: 14
        color: dialog.theme ? dialog.theme.surface : "#181818"
        border.color: dialog.theme ? dialog.theme.borderStrong : "#555555"
        border.width: 1
    }

    contentItem: ColumnLayout {
        spacing: 14

        Text {
            Layout.fillWidth: true
            text: dialog.title
            textFormat: Text.PlainText
            color: dialog.theme ? dialog.theme.text : "#ffffff"
            font.family: "Segoe UI"
            font.pixelSize: 17
            font.weight: Font.DemiBold
            wrapMode: Text.WordWrap
        }
        Text {
            Layout.fillWidth: true
            text: dialog.message
            textFormat: Text.PlainText
            color: dialog.theme ? dialog.theme.textMuted : "#aaaaaa"
            font.family: "Segoe UI"
            font.pixelSize: 12
            lineHeight: 1.45
            wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 4
            spacing: 8
            Item { Layout.fillWidth: true }
            CjButton {
                theme: dialog.theme
                text: dialog.cancelText
                onClicked: dialog.reject()
            }
            CjButton {
                theme: dialog.theme
                tone: "primary"
                destructive: dialog.destructive
                text: dialog.confirmText
                onClicked: {
                    dialog.accept()
                    dialog.confirmed()
                }
            }
        }
    }
}
