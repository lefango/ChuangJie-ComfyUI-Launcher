pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12
import QtQuick.Window 6.12

ScrollView {
    id: page
    objectName: "dashboardPage"

    required property LauncherAdapter adapter
    required property Theme theme
    property var canvasHost

    clip: true
    contentWidth: availableWidth
    ScrollBar.vertical.policy: ScrollBar.AsNeeded

    property bool hasProgress: Object.keys(page.adapter.progress).length > 0
    property string fileDropCommand: ""
    property var fileDropPayload: ({})

    function configureFileDrop(command, payload) {
        if (command !== "models.move" && command !== "tela.importAsset") {
            return false
        }

        var actionPayload = Object.assign({}, payload || ({}))
        if (actionPayload.profileId === undefined) {
            actionPayload.profileId = page.adapter.currentProfileId
        }
        fileDropCommand = command
        fileDropPayload = actionPayload
        return true
    }

    function cancelActiveProgress() {
        var payload = { "profileId": page.adapter.currentProfileId }
        if (page.adapter.progress.operation) {
            payload.operation = page.adapter.progress.operation
        }
        page.adapter.sendCommand("progress.cancel", payload)
    }

    function clearFileDropAction() {
        fileDropCommand = ""
        fileDropPayload = ({})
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
                    color: page.theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 25
                    font.bold: true
                }
                Text {
                    text: "查看服务状态、启动进度和最近输出"
                    color: page.theme.textMuted
                    font.family: "Segoe UI"
                    font.pixelSize: 12
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 176
            radius: 14
            color: page.theme.panel
            border.color: page.adapter.launchState === "Failed" ? page.theme.danger : page.theme.border
            border.width: page.adapter.launchState === "Failed" ? 2 : 1

            RowLayout {
                anchors.fill: parent
                anchors.margins: 19
                spacing: 18

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 7
                    Text {
                        text: "当前状态"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                    }
                    Text {
                        text: page.theme.stateLabel(page.adapter.launchState)
                        color: page.theme.stateColor(page.adapter.launchState)
                        font.family: "Segoe UI"
                        font.pixelSize: 30
                        font.bold: true
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.adapter.status
                        textFormat: Text.PlainText
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 13
                        wrapMode: Text.WordWrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                    }
                    Item { Layout.fillHeight: true }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Text {
                            text: "环境"
                            color: page.theme.textFaint
                            font.family: "Segoe UI"
                            font.pixelSize: 11
                        }
                        Text {
                            Layout.fillWidth: true
                            text: page.adapter.environmentName.length > 0 ? page.adapter.environmentName : "未选择"
                            textFormat: Text.PlainText
                            color: page.theme.textMuted
                            font.family: "Segoe UI"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                        Text {
                            visible: page.adapter.comfyAddress.length > 0
                            text: page.adapter.comfyAddress
                            textFormat: Text.PlainText
                            color: page.theme.accent
                            font.family: "Cascadia Mono"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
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
                        enabled: page.adapter.canStart
                        text: page.adapter.launchState === "Failed" ? "重新启动" : "启动 ComfyUI"
                        onClicked: page.adapter.sendCommand("launcher.start", {
                            "profileId": page.adapter.currentProfileId
                        })
                        padding: 0
                        background: Rectangle {
                            radius: 8
                            color: startButton.enabled ? page.theme.accent : page.theme.panelRaised
                            border.color: startButton.activeFocus ? page.theme.focusRing : "transparent"
                            border.width: startButton.activeFocus ? 2 : 0
                        }
                        contentItem: Text {
                            text: startButton.text
                            color: startButton.enabled ? page.theme.window : page.theme.textFaint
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
                        enabled: page.adapter.canStop
                        text: "停止服务"
                        onClicked: page.adapter.sendCommand("launcher.stop", {
                            "profileId": page.adapter.currentProfileId
                        })
                        padding: 0
                        background: Rectangle {
                            radius: 8
                            color: "transparent"
                            border.color: stopButton.activeFocus ? page.theme.focusRing
                                             : stopButton.enabled ? page.theme.gold : page.theme.border
                            border.width: stopButton.activeFocus ? 2 : 1
                        }
                        contentItem: Text {
                            text: stopButton.text
                            color: stopButton.enabled ? page.theme.gold : page.theme.textFaint
                            font.family: "Segoe UI"
                            font.pixelSize: 12
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    Button {
                        id: cancelButton
                        objectName: "cancelButton"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 34
                        visible: page.hasProgress && page.adapter.canCancel
                                 && page.adapter.progress.cancellable !== false
                        enabled: visible
                        text: "取消当前任务"
                        onClicked: page.cancelActiveProgress()
                        padding: 0
                        background: Rectangle {
                            radius: 8
                            color: cancelButton.activeFocus ? page.theme.dangerSoft : "transparent"
                            border.color: cancelButton.activeFocus ? page.theme.focusRing
                                             : cancelButton.enabled ? page.theme.danger : page.theme.border
                            border.width: cancelButton.activeFocus ? 2 : 1
                        }
                        contentItem: Text {
                            text: cancelButton.text
                            color: cancelButton.enabled ? page.theme.danger : page.theme.textFaint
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
            Layout.preferredHeight: page.hasProgress ? 124 : 74
            radius: 13
            color: page.theme.panelRaised
            border.color: page.theme.border
            border.width: 1
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 16
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: page.hasProgress
                              ? (page.adapter.progress.title || "当前任务")
                              : "当前没有进行中的任务"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 14
                        font.bold: true
                        elide: Text.ElideRight
                    }
                    Text {
                        visible: page.hasProgress && page.adapter.progress.percent !== undefined
                        text: Math.round(Number(page.adapter.progress.percent || 0)) + "%"
                        color: page.theme.stateColor(page.adapter.launchState)
                        font.family: "Cascadia Mono"
                        font.pixelSize: 14
                        font.bold: true
                    }
                }
                ProgressBar {
                    id: progressIndicator
                    objectName: "progressIndicator"
                    visible: page.hasProgress
                    Layout.fillWidth: true
                    Layout.preferredHeight: 10
                    from: 0
                    to: 100
                    value: Math.max(0, Math.min(100, Number(page.adapter.progress.percent || 0)))
                    background: Rectangle {
                        radius: 5
                        color: page.theme.border
                    }
                    contentItem: Item {
                        Rectangle {
                            width: progressIndicator.visualPosition * parent.width
                            height: parent.height
                            radius: 5
                            color: page.theme.stateColor(page.adapter.launchState)
                        }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: page.hasProgress ? (page.adapter.progress.detail || "") : "启动和安装任务的进度会显示在这里"
                    textFormat: Text.PlainText
                    color: page.theme.textMuted
                    font.family: "Segoe UI"
                    font.pixelSize: 11
                    elide: Text.ElideRight
                    visible: text.length > 0
                }
            }
        }

        Rectangle {
            id: errorBanner
            objectName: "errorBanner"
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? errorContent.implicitHeight + 24 : 0
            visible: page.adapter.errorText.length > 0
            radius: 10
            color: page.theme.dangerSoft
            border.color: page.theme.danger
            border.width: 1
            ColumnLayout {
                id: errorContent
                anchors.fill: parent
                anchors.margins: 12
                spacing: 4
                Text {
                    text: "操作失败"
                    color: page.theme.danger
                    font.family: "Segoe UI"
                    font.pixelSize: 13
                    font.bold: true
                }
                Text {
                    objectName: "errorText"
                    Layout.fillWidth: true
                    text: page.adapter.errorText
                    textFormat: Text.PlainText
                    color: page.theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 12
                    wrapMode: Text.WordWrap
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 170
            radius: 13
            color: page.theme.panel
            border.color: page.theme.border
            border.width: 1
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 15
                spacing: 9
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "最近日志"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 14
                        font.bold: true
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        text: "运行日志"
                        color: page.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 11
                    }
                }
                ListView {
                    id: recentLogs
                    objectName: "dashboardLogPreview"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    model: page.adapter.logs
                    clip: true
                    interactive: false
                    spacing: 3
                    onCountChanged: positionViewAtEnd()
                    delegate: Text {
                        required property string line
                        width: recentLogs.width
                        height: 22
                        text: line
                        textFormat: Text.PlainText
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 11
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }

        Rectangle {
            objectName: "comfyCanvasPanel"
            visible: page.adapter.running
                     && page.adapter.snapshot.launchDestination === "canvas"
                     && page.canvasHost !== null
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 440 : 0
            radius: 13
            color: page.theme.panel
            border.color: page.theme.border
            border.width: 1
            clip: true

            WindowContainer {
                anchors.fill: parent
                anchors.margins: 1
                window: page.canvasHost ? page.canvasHost.webWindow : null
            }
        }

        Rectangle {
            id: fileDropPanel
            visible: page.fileDropCommand.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 72 : 0
            radius: 10
            color: page.theme.accentSoft
            border.color: page.theme.borderStrong
            border.width: 1
            Text {
                anchors.centerIn: parent
                text: "将本地文件拖放到此处以继续当前操作"
                color: page.theme.text
                font.family: "Segoe UI"
                font.pixelSize: 12
            }
            Loader {
                anchors.fill: parent
                active: page.fileDropCommand.length > 0
                sourceComponent: DropArea {
                    objectName: "configuredFileDropArea"
                    onDropped: function(drop) {
                        if (drop.urls.length === 0) {
                            return
                        }

                        if (page.adapter.submitFiles(page.fileDropCommand, page.fileDropPayload, drop.urls)) {
                            drop.acceptProposedAction()
                        }
                    }
                }
            }
        }
    }
}




