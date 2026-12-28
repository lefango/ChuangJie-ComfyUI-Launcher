import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

ScrollView {
    id: page
    objectName: "dashboardPage"

    required property MockLauncher adapter
    required property Theme theme

    clip: true
    contentWidth: availableWidth
    ScrollBar.vertical.policy: ScrollBar.AsNeeded

    function timeLabel(timestamp) {
        return timestamp.length >= 19 ? timestamp.slice(11, 19) : timestamp
    }

    ColumnLayout {
        width: page.availableWidth
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 52
            spacing: 12

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                Text {
                    text: "启动台"
                    color: theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 25
                    font.bold: true
                }

                Text {
                    text: "查看服务状态、启动进度和最近输出"
                    color: theme.textMuted
                    font.family: "Segoe UI"
                    font.pixelSize: 12
                }
            }

        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 178
            radius: 14
            color: theme.panel
            border.color: adapter.state === MockLauncher.Failed ? theme.danger : theme.border
            border.width: adapter.state === MockLauncher.Failed ? 2 : 1

            RowLayout {
                anchors.fill: parent
                anchors.margins: 19
                spacing: 18

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 6

                    Text {
                        text: "当前状态"
                        color: theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }

                    Text {
                        text: theme.stateLabel(adapter.state)
                        color: theme.stateColor(adapter.state)
                        font.family: "Segoe UI"
                        font.pixelSize: 30
                        font.bold: true
                    }

                    Text {
                        Layout.fillWidth: true
                        text: theme.stateDescription(adapter.state)
                        color: theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 13
                        wrapMode: Text.WordWrap
                    }

                    Item { Layout.fillHeight: true }

                    Text {
                        Layout.fillWidth: true
                        text: adapter.environmentName
                        color: theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                }

                ColumnLayout {
                    Layout.preferredWidth: 172
                    Layout.fillHeight: true
                    spacing: 7

                    Button {
                        id: startButton
                        objectName: "startButton"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 38
                        enabled: adapter.canStart
                        text: adapter.state === MockLauncher.Failed ? "再次启动" : "启动 ComfyUI"
                        onClicked: adapter.start()
                        padding: 0

                        background: Rectangle {
                            radius: 8
                            color: startButton.enabled ? theme.accent : theme.panelRaised
                            border.color: startButton.activeFocus ? theme.focusRing : "transparent"
                            border.width: startButton.activeFocus ? 2 : 0
                        }

                        contentItem: Text {
                            text: startButton.text
                            color: startButton.enabled ? theme.window : theme.textFaint
                            font.family: "Segoe UI"
                            font.pixelSize: 13
                            font.bold: true
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    Button {
                        id: stopButton
                        objectName: "stopButton"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 34
                        enabled: adapter.canStop
                        text: "停止"
                        onClicked: adapter.stop()
                        padding: 0

                        background: Rectangle {
                            radius: 8
                            color: "transparent"
                            border.color: stopButton.activeFocus
                                         ? theme.focusRing
                                         : stopButton.enabled ? theme.gold : theme.border
                            border.width: stopButton.activeFocus ? 2 : 1
                        }

                        contentItem: Text {
                            text: stopButton.text
                            color: stopButton.enabled ? theme.gold : theme.textFaint
                            font.family: "Segoe UI"
                            font.pixelSize: 12
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    Button {
                        id: failNextStartButton
                        objectName: "failNextStartButton"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 34
                        enabled: adapter.canStart
                        text: "模拟故障启动"
                        onClicked: adapter.failNextStart()
                        padding: 0

                        background: Rectangle {
                            radius: 8
                            color: failNextStartButton.activeFocus ? theme.dangerSoft : "transparent"
                            border.color: failNextStartButton.activeFocus
                                         ? theme.focusRing
                                         : failNextStartButton.enabled ? theme.danger : theme.border
                            border.width: failNextStartButton.activeFocus ? 2 : 1
                        }

                        contentItem: Text {
                            text: failNextStartButton.text
                            color: failNextStartButton.enabled ? theme.danger : theme.textFaint
                            font.family: "Segoe UI"
                            font.pixelSize: 12
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 112
            radius: 13
            color: theme.panelRaised
            border.color: theme.border
            border.width: 1

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 16
                spacing: 9

                RowLayout {
                    Layout.fillWidth: true

                    Text {
                        text: "启动进度"
                        color: theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 14
                        font.bold: true
                    }

                    Item { Layout.fillWidth: true }

                    Text {
                        objectName: "progressPercent"
                        text: adapter.progress + "%"
                        color: theme.stateColor(adapter.state)
                        font.family: "Cascadia Mono"
                        font.pixelSize: 14
                        font.bold: true
                    }
                }

                ProgressBar {
                    id: progressIndicator
                    objectName: "progressIndicator"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 10
                    from: 0
                    to: 100
                    value: adapter.progress

                    background: Rectangle {
                        radius: 5
                        color: theme.border
                    }

                    contentItem: Item {
                        Rectangle {
                            width: progressIndicator.visualPosition * parent.width
                            height: parent.height
                            radius: 5
                            color: theme.stateColor(adapter.state)
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true

                    Text {
                        Layout.fillWidth: true
                        text: adapter.phase
                        color: theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }

                    Text {
                        text: "模拟运行"
                        color: theme.textFaint
                        font.family: "Segoe UI"
                        font.pixelSize: 10
                    }
                }
            }
        }

        Rectangle {
            id: errorBanner
            objectName: "errorBanner"
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? errorContent.implicitHeight + 24 : 0
            visible: adapter.state === MockLauncher.Failed || adapter.errorText.length > 0
            radius: 10
            color: theme.dangerSoft
            border.color: theme.danger
            border.width: 1

            ColumnLayout {
                id: errorContent
                anchors.fill: parent
                anchors.margins: 12
                spacing: 4

                Text {
                    text: "启动失败"
                    color: theme.danger
                    font.family: "Segoe UI"
                    font.pixelSize: 13
                    font.bold: true
                }

                Text {
                    objectName: "errorText"
                    Layout.fillWidth: true
                    text: adapter.errorText
                    color: theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 12
                    wrapMode: Text.WordWrap
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 166
            radius: 13
            color: theme.panel
            border.color: theme.border
            border.width: 1

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 15
                spacing: 9

                RowLayout {
                    Layout.fillWidth: true

                    Text {
                        text: "最近日志"
                        color: theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 14
                        font.bold: true
                    }

                    Item { Layout.fillWidth: true }

                    Text {
                        text: "运行日志"
                        color: theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 11
                    }
                }

                ListView {
                    id: recentLogs
                    objectName: "dashboardLogPreview"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    model: adapter.logs
                    clip: true
                    interactive: false
                    spacing: 3
                    verticalLayoutDirection: ListView.BottomToTop

                    delegate: RowLayout {
                        required property string timestamp
                        required property string level
                        required property string message
                        width: recentLogs.width
                        height: 22
                        spacing: 9

                        Text {
                            Layout.preferredWidth: 64
                            text: page.timeLabel(timestamp)
                            color: theme.textFaint
                            font.family: "Cascadia Mono"
                            font.pixelSize: 10
                        }

                        Text {
                            Layout.preferredWidth: 42
                            text: level
                            color: level === "ERROR" ? theme.danger
                                  : level === "WARN" ? theme.gold
                                  : theme.accent
                            font.family: "Cascadia Mono"
                            font.pixelSize: 10
                            font.bold: true
                        }

                        Text {
                            Layout.fillWidth: true
                            text: message
                            color: theme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }
    }
}
