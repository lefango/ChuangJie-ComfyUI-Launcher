pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Item {
    id: page
    objectName: "logsPage"

    required property LauncherAdapter adapter
    required property Theme theme

    ColumnLayout {
        anchors.fill: parent
        spacing: 13

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 52
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: "运行日志"
                    color: page.theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 25
                    font.bold: true
                }
                Text {
                    text: "最新记录显示在底部"
                    color: page.theme.textMuted
                    font.family: "Segoe UI"
                    font.pixelSize: 12
                }
            }
            Text {
                objectName: "logCount"
                text: logView.count + " 条"
                color: page.theme.textMuted
                font.family: "Segoe UI"
                font.pixelSize: 12
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: 13
            color: page.theme.panel
            border.color: page.theme.border
            border.width: 1

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 13
                spacing: 9

                Text {
                    Layout.fillWidth: true
                    text: "输出"
                    color: page.theme.textFaint
                    font.family: "Segoe UI"
                    font.pixelSize: 11
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: page.theme.border
                }
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    ListView {
                        id: logView
                        objectName: "logView"
                        anchors.fill: parent
                        model: page.adapter.logs
                        clip: true
                        spacing: 2
                        boundsBehavior: Flickable.StopAtBounds
                        onCountChanged: positionViewAtEnd()

                        delegate: Text {
                            required property string line
                            width: logView.width
                            height: Math.max(26, implicitHeight + 10)
                            text: line
                            textFormat: Text.PlainText
                            color: page.theme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            padding: 6
                            verticalAlignment: Text.AlignVCenter
                        }

                        ScrollBar.vertical: ScrollBar {
                            policy: ScrollBar.AsNeeded
                        }
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: logView.count === 0
                        text: "启动器输出会显示在这里"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 13
                    }
                }
            }
        }
    }
}



