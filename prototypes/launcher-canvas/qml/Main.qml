import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12
import QtQuick.Window 6.12

ApplicationWindow {
    id: root
    objectName: "launcherCanvasHost"
    width: 1100
    height: 740
    minimumWidth: 760
    minimumHeight: 500
    visible: true
    color: "#17191e"
    title: "ComfyUI 原版画布测试壳"

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 10
            spacing: 8

            TextField {
                id: addressField
                Layout.fillWidth: true
                text: canvasHost.address
                selectByMouse: true
                onAccepted: canvasHost.setAddress(text)
            }

            Button {
                text: "应用地址"
                onClicked: canvasHost.setAddress(addressField.text)
            }

            Button {
                text: canvasHost.running ? "停止" : "运行"
                onClicked: canvasHost.setRunning(!canvasHost.running)
            }
        }

        Label {
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            Layout.bottomMargin: 8
            text: canvasHost.message
            color: "#c6cbd5"
            elide: Text.ElideRight
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.bottomMargin: 8
            color: "#20232a"
            clip: true

            WindowContainer {
                anchors.fill: parent
                window: canvasHost.webWindow
            }
        }
    }

    Connections {
        target: canvasHost
        function onExternalNavigationRequested(url) {
            if (openExternalNavigation)
                Qt.openUrlExternally(url)
        }
    }
}
