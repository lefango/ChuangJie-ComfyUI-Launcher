pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12
import QtMultimedia 6.12

Item {
    id: root
    objectName: "cjVideoPreview"

    required property Theme theme
    property url source
    property bool active: true
    property bool autoPlay: true
    property bool muted: false
    property bool showControls: true
    property bool compact: false
    property string emptyTitle: "没有可播放的视频"
    property string emptyDetail: "可从输出目录选择本地视频副本。"

    readonly property bool hasSource: String(source).length > 0
    readonly property bool playing: player.playbackState === MediaPlayer.PlayingState
    property bool playbackFailed: false
    property string playbackError: ""
    property bool mutedState: false

    signal playbackFailedOccurred(string message)

    function formatTime(milliseconds) {
        const total = Math.max(0, Math.floor(Number(milliseconds) / 1000))
        const minutes = Math.floor(total / 60)
        const seconds = total % 60
        return String(minutes).padStart(2, "0") + ":" + String(seconds).padStart(2, "0")
    }
    function togglePlayback() {
        if (!root.hasSource || root.playbackFailed) return
        if (player.playbackState === MediaPlayer.PlayingState) {
            player.pause()
            return
        }
        if (player.duration > 0 && player.position >= player.duration - 50)
            player.position = 0
        player.play()
    }
    function reportFailure(message) {
        const text = String(message || "视频无法播放。")
        if (root.playbackFailed && root.playbackError === text) return
        root.playbackFailed = true
        root.playbackError = text
        player.stop()
        root.playbackFailedOccurred(text)
    }
    function retryPlayback() {
        root.playbackFailed = false
        root.playbackError = ""
        player.stop()
        player.position = 0
    }

    onActiveChanged: {
        if (!active) {
            player.stop()
            return
        }
        if (hasSource && !playbackFailed && autoPlay) player.play()
    }
    onMutedChanged: mutedState = muted
    Component.onCompleted: mutedState = muted
    onSourceChanged: {
        playbackFailed = false
        playbackError = ""
        player.stop()
        player.position = 0
    }

    AudioOutput {
        id: audioSink
        muted: root.mutedState
    }

    MediaPlayer {
        id: player
        audioOutput: audioSink
        videoOutput: mediaSurface
        source: root.playbackFailed ? "" : root.source
        autoPlay: root.active && root.autoPlay && root.hasSource && !root.playbackFailed
        loops: 1

        onErrorChanged: {
            if (player.error !== MediaPlayer.NoError)
                root.reportFailure(String(player.errorString || "视频解码失败。"))
        }
        onMediaStatusChanged: {
            if (player.mediaStatus === MediaPlayer.InvalidMedia)
                root.reportFailure(String(player.errorString || "视频格式不受支持。"))
        }
    }

    VideoOutput {
        id: mediaSurface
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: root.showControls && controls.visible ? controls.top : parent.bottom
        visible: root.hasSource && !root.playbackFailed
        fillMode: VideoOutput.PreserveAspectFit
        endOfStreamPolicy: VideoOutput.KeepLastFrame
    }

    MouseArea {
        anchors.fill: mediaSurface
        enabled: mediaSurface.visible && !root.playbackFailed
        cursorShape: Qt.PointingHandCursor
        onClicked: root.togglePlayback()
    }

    Rectangle {
        id: controls
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: root.compact ? 38 : 44
        visible: root.showControls && root.hasSource && !root.playbackFailed
        color: Qt.rgba(0.04, 0.05, 0.07, 0.90)

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 7
            anchors.rightMargin: 9
            spacing: 6

            ToolButton {
                id: playButton
                Layout.preferredWidth: 30
                Layout.preferredHeight: 30
                text: root.playing ? "Ⅱ" : "▶"
                Accessible.name: root.playing ? "暂停视频" : "播放视频"
                onClicked: root.togglePlayback()
                contentItem: Text {
                    text: playButton.text
                    color: root.theme.text
                    font.pixelSize: root.compact ? 13 : 15
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: 6
                    color: playButton.hovered ? root.theme.hover : "transparent"
                }
            }

            ToolButton {
                id: stopButton
                Layout.preferredWidth: 28
                Layout.preferredHeight: 28
                text: "■"
                Accessible.name: "停止视频"
                onClicked: {
                    player.stop()
                    player.position = 0
                }
                contentItem: Text {
                    text: stopButton.text
                    color: root.theme.textMuted
                    font.pixelSize: 12
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: 6
                    color: stopButton.hovered ? root.theme.hover : "transparent"
                }
            }

            Slider {
                id: positionSlider
                Layout.fillWidth: true
                Layout.minimumWidth: 70
                from: 0
                to: Math.max(1, player.duration)
                value: player.position
                enabled: player.seekable && player.duration > 0
                onMoved: player.position = Math.round(value)
                background: Rectangle {
                    x: positionSlider.leftPadding
                    y: positionSlider.topPadding + positionSlider.availableHeight / 2 - height / 2
                    width: positionSlider.availableWidth
                    height: 4
                    radius: 2
                    color: root.theme.border
                    Rectangle {
                        width: positionSlider.visualPosition * parent.width
                        height: parent.height
                        radius: 2
                        color: root.theme.accent
                    }
                }
                handle: Rectangle {
                    x: positionSlider.leftPadding + positionSlider.visualPosition
                       * (positionSlider.availableWidth - width)
                    y: positionSlider.topPadding + positionSlider.availableHeight / 2 - height / 2
                    width: 10
                    height: 10
                    radius: 5
                    color: root.theme.accent
                    visible: positionSlider.enabled
                }
            }

            Text {
                Layout.preferredWidth: 82
                text: root.formatTime(player.position) + " / " + root.formatTime(player.duration)
                color: root.theme.textMuted
                font.family: "Cascadia Mono"
                font.pixelSize: 10
                horizontalAlignment: Text.AlignRight
            }

            ToolButton {
                id: muteButton
                Layout.preferredWidth: 28
                Layout.preferredHeight: 28
                text: root.mutedState ? "🔇" : "🔊"
                Accessible.name: root.mutedState ? "取消静音" : "静音"
                onClicked: root.mutedState = !root.mutedState
                contentItem: Text {
                    text: muteButton.text
                    color: root.theme.textMuted
                    font.pixelSize: 12
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: 6
                    color: muteButton.hovered ? root.theme.hover : "transparent"
                }
            }
        }
    }

    ColumnLayout {
        anchors.centerIn: parent
        width: Math.max(120, parent.width - 48)
        visible: !root.hasSource || root.playbackFailed
        spacing: 8

        Text {
            Layout.alignment: Qt.AlignHCenter
            text: root.playbackFailed ? "视频无法内嵌播放" : root.emptyTitle
            color: root.theme.text
            font.pixelSize: root.compact ? 12 : 14
            font.weight: Font.DemiBold
            horizontalAlignment: Text.AlignHCenter
        }
        Text {
            Layout.fillWidth: true
            text: root.playbackFailed ? root.playbackError : root.emptyDetail
            color: root.theme.textMuted
            font.pixelSize: 10
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
        }
        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 7
            CjButton {
                theme: root.theme
                compact: true
                text: "重试"
                visible: root.playbackFailed
                onClicked: root.retryPlayback()
            }
            CjButton {
                theme: root.theme
                compact: true
                text: "系统播放器"
                visible: root.hasSource
                onClicked: Qt.openUrlExternally(root.source)
            }
        }
    }
}
