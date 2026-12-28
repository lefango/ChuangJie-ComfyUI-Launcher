import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Item {
    id: page
    objectName: "logsPage"

    required property MockLauncher adapter
    required property Theme theme

    function timeLabel(timestamp) {
        return timestamp.length >= 19 ? timestamp.slice(11, 19) : timestamp
    }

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
                    color: theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 25
                    font.bold: true
                }

                Text {
                    text: "最新记录显示在顶部 · 时间为 UTC"
                    color: theme.textMuted
                    font.family: "Segoe UI"
                    font.pixelSize: 12
                }
            }

            Text {
                objectName: "logCount"
                text: logList.count + " 条"
                color: theme.textMuted
                font.family: "Segoe UI"
                font.pixelSize: 12
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: 13
            color: theme.panel
            border.color: theme.border
            border.width: 1

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 13
                spacing: 9

                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 26
                    spacing: 9

                    Text {
                        Layout.preferredWidth: 72
                        text: "时间 (UTC)"
                        color: theme.textFaint
                        font.family: "Segoe UI"
                        font.pixelSize: 11
                    }

                    Text {
                        Layout.preferredWidth: 54
                        text: "级别"
                        color: theme.textFaint
                        font.family: "Segoe UI"
                        font.pixelSize: 11
                    }

                    Text {
                        Layout.fillWidth: true
                        text: "消息"
                        color: theme.textFaint
                        font.family: "Segoe UI"
                        font.pixelSize: 11
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: theme.border
                }

                ListView {
                    id: logList
                    objectName: "logsList"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    model: adapter.logs
                    clip: true
                    spacing: 2
                    verticalLayoutDirection: ListView.BottomToTop

                    delegate: Item {
                        required property string timestamp
                        required property string level
                        required property string message
                        width: logList.width
                        height: messageText.implicitHeight + 13

                        RowLayout {
                            anchors.fill: parent
                            anchors.topMargin: 6
                            anchors.bottomMargin: 6
                            spacing: 9

                            Text {
                                Layout.preferredWidth: 72
                                text: page.timeLabel(timestamp)
                                color: theme.textFaint
                                font.family: "Cascadia Mono"
                                font.pixelSize: 10
                                verticalAlignment: Text.AlignTop
                            }

                            Text {
                                Layout.preferredWidth: 54
                                text: level
                                color: level === "ERROR" ? theme.danger
                                      : level === "WARN" ? theme.gold
                                      : theme.accent
                                font.family: "Cascadia Mono"
                                font.pixelSize: 10
                                font.bold: true
                                verticalAlignment: Text.AlignTop
                            }

                            Text {
                                id: messageText
                                Layout.fillWidth: true
                                text: message
                                color: theme.text
                                font.family: "Segoe UI"
                                font.pixelSize: 12
                                wrapMode: Text.WordWrap
                            }
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            color: theme.border
                            opacity: 0.55
                        }
                    }

                    ScrollBar.vertical: ScrollBar {
                        policy: ScrollBar.AsNeeded
                    }
                }
            }
        }
    }
}
