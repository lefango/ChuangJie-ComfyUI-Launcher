pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Dialogs 6.12
import QtQuick.Layouts 6.12

Item {
    id: page
    objectName: "logsPage"

    required property LauncherAdapter adapter
    required property Theme theme
    property bool active: true
    property string currentRoute: "console"
    signal navigate(string route)
    signal notify(string message)

    readonly property bool canStop: adapter.running
                                   || adapter.launchState === "Starting"
                                   || adapter.launchState === "Stopping"
    readonly property bool canCancel: adapter.taskBusy

    function copyVisibleLogs() {
        if (logView.count === 0) return
        const lines = []
        for (let index = 0; index < logView.count; ++index)
            lines.push(String(adapter.logs.data(adapter.logs.index(index, 0), Qt.DisplayRole) || ""))
        clipboardText.text = lines.join("\n")
        clipboardText.selectAll()
        clipboardText.copy()
        clipboardText.deselect()
        page.notify("已复制当前日志。")
    }

    function clearLocalLogs() {
        adapter.sendCommand("console.clear")
    }

    FileDialog {
        id: saveLogDialog
        title: "保存运行日志"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "log"
        nameFilters: ["日志文件 (*.log)"]
        onAccepted: page.adapter.sendCommand("console.save", { "destination": selectedFile })
    }

    Rectangle {
        anchors.fill: parent
        color: page.theme.panel
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: 22
        anchors.rightMargin: 22
        anchors.topMargin: 14
        anchors.bottomMargin: 18
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            spacing: 12

            Row {
                spacing: 9
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "≡"
                    color: page.theme.accent
                    font.family: "Segoe UI Symbol"
                    font.pixelSize: 19
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "运行日志"
                    color: page.theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 18
                    font.weight: Font.DemiBold
                }
            }

            Item { Layout.fillWidth: true }

            CjButton {
                objectName: "clearLog"
                Layout.preferredHeight: 34
                Layout.preferredWidth: 104
                theme: page.theme
                text: "清空显示"
                onClicked: page.clearLocalLogs()
            }

            Rectangle {
                objectName: "copyLog"
                Layout.preferredHeight: 34
                Layout.preferredWidth: 104
                radius: 9
                color: copyMouse.containsMouse ? page.theme.hover : page.theme.surface
                border.color: page.theme.border
                border.width: 1
                Text {
                    anchors.centerIn: parent
                    text: "复制日志"
                    color: page.theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 13
                }
                MouseArea {
                    id: copyMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.copyVisibleLogs()
                }
            }

            CjButton {
                objectName: "saveLog"
                Layout.preferredHeight: 34
                Layout.preferredWidth: 104
                theme: page.theme
                text: "保存日志"
                onClicked: saveLogDialog.open()
            }

            Rectangle {
                objectName: "cancelLogTask"
                Layout.preferredHeight: 34
                Layout.preferredWidth: 116
                radius: 9
                enabled: page.canCancel
                opacity: enabled ? 1 : 0.48
                color: cancelMouse.containsMouse && enabled ? page.theme.hover : page.theme.surface
                border.color: page.theme.border
                border.width: 1
                Text {
                    anchors.centerIn: parent
                    text: "取消当前任务"
                    color: page.theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 13
                }
                MouseArea {
                    id: cancelMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: page.adapter.sendCommand("console.cancel")
                }
            }

            Rectangle {
                objectName: "stopLogService"
                Layout.preferredHeight: 34
                Layout.preferredWidth: 116
                radius: 9
                enabled: page.canStop
                opacity: enabled ? 1 : 0.48
                color: stopMouse.containsMouse && enabled ? page.theme.dangerSoft : page.theme.surface
                border.color: enabled ? page.theme.danger : page.theme.border
                border.width: 1
                Text {
                    anchors.centerIn: parent
                    text: "终止 ComfyUI"
                    color: enabled ? page.theme.danger : page.theme.textMuted
                    font.family: "Segoe UI"
                    font.pixelSize: 13
                }
                MouseArea {
                    id: stopMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: page.adapter.sendCommand("console.stop", {
                        "profileId": page.adapter.currentProfileId
                    })
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: 15
            color: page.theme.surface
            border.color: page.theme.border
            border.width: 1
            clip: true

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 16
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "输出"
                        color: page.theme.textFaint
                        font.family: "Segoe UI"
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                    }
                    Item { Layout.fillWidth: true }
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
                        ScrollBar.vertical: ScrollBar {
                            policy: ScrollBar.AsNeeded
                            contentItem: Rectangle {
                                implicitWidth: 7
                                radius: 4
                                color: page.theme.borderStrong
                            }
                            background: Item {}
                        }
                        onCountChanged: Qt.callLater(positionViewAtEnd)

                        delegate: Rectangle {
                            id: logRow
                            required property string line
                            width: logView.width
                            height: Math.max(28, logText.implicitHeight + 12)
                            radius: 6
                            color: logRowMouse.containsMouse ? page.theme.field : "transparent"

                            Rectangle {
                                anchors.left: parent.left
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                width: 2
                                color: logRow.line.indexOf("ERROR") === 0 ? page.theme.danger
                                       : logRow.line.indexOf("INFO") === 0 ? page.theme.accent
                                       : "transparent"
                            }
                            Text {
                                id: logText
                                anchors.left: parent.left
                                anchors.leftMargin: 12
                                anchors.right: parent.right
                                anchors.rightMargin: 12
                                anchors.verticalCenter: parent.verticalCenter
                                text: logRow.line
                                textFormat: Text.PlainText
                                color: logRow.line.indexOf("ERROR") === 0
                                       ? page.theme.danger : page.theme.text
                                font.family: "Cascadia Mono"
                                font.pixelSize: 12
                                lineHeight: 1.35
                                wrapMode: Text.Wrap
                                elide: Text.ElideNone
                            }
                            MouseArea {
                                id: logRowMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                acceptedButtons: Qt.NoButton
                            }
                        }
                    }

                    Column {
                        anchors.centerIn: parent
                        visible: logView.count === 0
                        spacing: 8
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: "≡"
                            color: page.theme.textFaint
                            font.family: "Segoe UI Symbol"
                            font.pixelSize: 28
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: "等待新的运行日志…"
                            color: page.theme.textMuted
                            font.family: "Segoe UI"
                            font.pixelSize: 13
                        }
                    }
                }
            }
        }
    }

    TextEdit {
        id: clipboardText
        visible: false
        width: 1
        height: 1
    }
}
