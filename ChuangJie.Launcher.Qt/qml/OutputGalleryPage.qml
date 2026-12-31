pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12
import QtQuick.Dialogs 6.12

Item {
    id: page
    objectName: "outputGalleryPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string currentRoute: "material-output"
    property bool active: false
    property bool initialized: false
    signal navigate(string route)
    signal notify(string message)

    property string requestId: ""
    property bool loading: false
    property string error: ""
    property var images: []
    property int total: 0
    property string rootPath: "materials/output_images"
    property var selected: null
    property string localPreviewUrl: ""
    property string localPreviewError: ""
    readonly property var mediaResolver: adapter.mediaBridge
    readonly property bool selectedIsVideo: {
        if (!selected) return false
        if (localPreviewUrl.length > 0) return isVideoPath(localPreviewUrl)
        return isVideoItem(selected)
    }
    readonly property string selectedPreviewUrl: localPreviewUrl.length > 0
                                                  ? localPreviewUrl
                                                  : itemPreviewUrl(selected)

    function nextRequestId(prefix) {
        return prefix + "-" + Date.now() + "-" + Math.floor(Math.random() * 1000000000)
    }
    function finishOutputRequest() {
        outputRequestTimeout.stop()
        requestId = ""
        loading = false
    }
    function handleOutputRequestTimeout() {
        if (!loading || requestId.length === 0) return
        finishOutputRequest()
        error = "输出媒体读取超时，请重试。"
    }
    function isListValue(value) {
        if (Array.isArray(value)) return true
        if (!value || typeof value !== "object") return false
        const length = value.length
        return typeof length === "number" && Number.isFinite(length)
                && length >= 0 && Math.floor(length) === length
    }
    function requestOutputs() {
        if (loading) return
        loading = true
        error = ""
        requestId = nextRequestId("output")
        outputRequestTimeout.restart()
        if (!adapter.sendCommand("output.request", {
                "requestId": requestId,
                "operation": "list"
            })) {
            finishOutputRequest()
            error = "未能提交输出媒体读取请求。"
        }
    }
    function formatSize(size) {
        const value = Number(size) || 0
        if (value >= 1024 * 1024) return (value / 1024 / 1024).toFixed(1) + " MB"
        return Math.max(1, Math.round(value / 1024)) + " KB"
    }
    function formatUpdatedAt(value) {
        if (!value) return "—"
        const date = new Date(String(value))
        if (Number.isNaN(date.getTime())) return String(value)
        const pad = function(number) { return String(number).padStart(2, "0") }
        return date.getFullYear() + "-" + pad(date.getMonth() + 1) + "-" + pad(date.getDate())
                + " " + pad(date.getHours()) + ":" + pad(date.getMinutes())
    }
    function relativeFolder(item) {
        const path = String(item && item.relativePath ? item.relativePath : "")
        const slash = path.lastIndexOf("/")
        return slash > 0 ? path.slice(0, slash) : ""
    }
    function resolvedMediaUrl(url) {
        if (!url || !mediaResolver || !mediaResolver.resolveUrl) return ""
        const resolved = mediaResolver.resolveUrl(String(url))
        return resolved ? String(resolved) : ""
    }
    function itemPreviewUrl(item) {
        if (!item) return ""
        return resolvedMediaUrl(String(item.url || ""))
    }
    function isVideoPath(value) {
        return /\.(mp4|webm|mov|m4v|mkv|avi)([?#].*)?$/i.test(String(value || ""))
    }
    function isVideoItem(item) {
        if (!item) return false
        if (String(item.kind || "") === "video") return true
        if (/^video\//i.test(String(item.mimeType || ""))) return true
        return isVideoPath(String(item.url || "")) || isVideoPath(String(item.relativePath || ""))
    }
    function previewItem(item) {
        selected = item
        localPreviewError = ""
        if (localPreviewUrl.length > 0) {
            localPreviewUrl = ""
        }
    }
    function closePreview() {
        selected = null
        localPreviewUrl = ""
        localPreviewError = ""
    }

    onActiveChanged: if (initialized && active) requestOutputs()
    Component.onCompleted: {
        initialized = true
        if (active) requestOutputs()
    }
    Component.onDestruction: outputRequestTimeout.stop()

    Timer {
        id: outputRequestTimeout
        interval: 5000
        repeat: false
        onTriggered: page.handleOutputRequestTimeout()
    }

    Connections {
        target: page.adapter
        function onClosingChanged() {
            if (page.adapter.closing) outputRequestTimeout.stop()
        }
        function onEventReceived(event) {
            const type = String(event.type || "")
            const eventRequestId = String(event.requestId || "")
            if (type === "toast") {
                if (page.requestId.length > 0 && eventRequestId === page.requestId) {
                    page.finishOutputRequest()
                    page.error = String(event.message || "当前宿主未实现输出媒体读取。")
                }
                return
            }
            if (type !== "output.result") return
            if (page.requestId.length === 0 || eventRequestId !== page.requestId) return
            page.finishOutputRequest()
            if (event.ok !== true) {
                page.error = String(event.error || "输出媒体读取失败，请重试。")
                return
            }
            if (!page.isListValue(event.images)) {
                page.error = "输出媒体列表格式无效，已保留现有列表，请重试。"
                return
            }
            page.images = page.launcherState.asList(event.images)
            const totalValue = Number(event.total)
            page.total = Number.isFinite(totalValue) && totalValue >= 0
                    ? Math.floor(totalValue) : page.images.length
            if (typeof event.rootPath === "string" && event.rootPath.trim().length > 0)
                page.rootPath = event.rootPath.trim()
            page.error = ""
        }
    }

    ScrollView {
        id: pageScroll
        anchors.fill: parent
        clip: true
        contentWidth: pageScroll.availableWidth
        ScrollBar.vertical.policy: ScrollBar.AsNeeded

        ColumnLayout {
            width: pageScroll.availableWidth
            spacing: 14

            CjSectionTabs {
                Layout.preferredWidth: 240
                theme: page.theme
                items: page.launcherState.materialTabs
                current: "material-output"
                onSelected: function(id) { page.navigate(id) }
            }

            CjPageHeader {
                Layout.fillWidth: true
                theme: page.theme
                eyebrow: "素材管理"
                title: "输出媒体"
                description: "ComfyUI 与 Tela 生成的图片和视频保存在这里；列表只读，不改写原始文件。"
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        Layout.fillWidth: true
                        text: page.rootPath
                        color: page.theme.textMuted
                        font.family: "Cascadia Mono"
                        font.pixelSize: 10
                        elide: Text.ElideMiddle
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: page.loading ? "正在刷新…" : "刷新"
                        enabled: !page.loading
                        onClicked: page.requestOutputs()
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "图片目录"
                        onClicked: page.adapter.sendCommand("folder.open", { "folder": "output" })
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "Tela 视频目录"
                        onClicked: page.adapter.sendCommand("folder.open", { "folder": "outputMedia" })
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "素材管理"
                        onClicked: page.navigate("materials")
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: page.error.length > 0
                Layout.preferredHeight: visible ? errorContent.implicitHeight + 22 : 0
                radius: 10
                color: page.theme.dangerSoft
                border.color: page.theme.danger
                border.width: 1

                ColumnLayout {
                    id: errorContent
                    anchors.fill: parent
                    anchors.margins: 11
                    spacing: 8
                    Text {
                        id: errorText
                        Layout.fillWidth: true
                        text: page.error
                        color: page.theme.danger
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                    RowLayout {
                        spacing: 8
                        CjButton {
                            theme: page.theme
                            compact: true
                            text: "重试"
                            enabled: !page.loading
                            onClicked: page.requestOutputs()
                        }
                    }
                }
            }

            CjEmptyState {
                Layout.fillWidth: true
                Layout.preferredHeight: 230
                visible: page.images.length === 0 && !page.loading && page.error.length === 0
                theme: page.theme
                glyph: "▧"
                title: "还没有输出媒体"
                detail: "生成的 ComfyUI 图片和 Tela 视频会出现在这里。"
                actionText: "刷新"
                onAction: page.requestOutputs()
            }

            Text {
                Layout.fillWidth: true
                visible: page.loading && page.images.length === 0
                text: "正在读取输出媒体…"
                color: page.theme.textMuted
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                topPadding: 50
                bottomPadding: 50
            }

            GridLayout {
                Layout.fillWidth: true
                visible: page.images.length > 0
                columns: pageScroll.availableWidth >= 1060 ? 4 : 3
                columnSpacing: 12
                rowSpacing: 12

                Repeater {
                    model: page.images
                    delegate: Rectangle {
                        id: mediaCard
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.preferredHeight: 214
                        radius: 11
                        color: page.theme.surface
                        border.color: page.theme.border
                        border.width: 1

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 9
                            spacing: 6

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 142
                                radius: 8
                                color: page.theme.panelRaised
                                border.color: page.theme.border
                                border.width: 1
                                clip: true

                                Image {
                                    id: thumb
                                    anchors.fill: parent
                                    anchors.margins: 1
                                    source: page.isVideoItem(mediaCard.modelData) ? ""
                                            : page.itemPreviewUrl(mediaCard.modelData)
                                    visible: source.toString().length > 0 && status !== Image.Error
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                    cache: false
                                }
                                Text {
                                    anchors.centerIn: parent
                                    visible: !page.isVideoItem(mediaCard.modelData)
                                             && (thumb.status === Image.Error || page.itemPreviewUrl(mediaCard.modelData).length === 0)
                                    width: parent.width - 20
                                    text: page.itemPreviewUrl(mediaCard.modelData).length === 0
                                          ? (String(mediaCard.modelData.url || "").length === 0
                                             ? "无可用预览地址"
                                             : "媒体桥未能解析该输出路径。\n可通过“图片目录”用本机查看。")
                                          : "图片无法解码。\n可通过“图片目录”用本机查看。"
                                    color: page.theme.textMuted
                                    font.pixelSize: 10
                                    wrapMode: Text.WordWrap
                                    horizontalAlignment: Text.AlignHCenter
                                }
                                ColumnLayout {
                                    anchors.centerIn: parent
                                    visible: page.isVideoItem(mediaCard.modelData)
                                    spacing: 4
                                    Text {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: "▶"
                                        color: page.theme.accent
                                        font.pixelSize: 26
                                    }
                                    Text {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: "视频输出"
                                        color: page.theme.text
                                        font.pixelSize: 11
                                    }
                                    Text {
                                        Layout.alignment: Qt.AlignHCenter
                                        visible: page.itemPreviewUrl(mediaCard.modelData).length === 0
                                        text: "媒体桥未解析"
                                        color: page.theme.textMuted
                                        font.pixelSize: 10
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: page.previewItem(mediaCard.modelData)
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                text: String(mediaCard.modelData.name || "")
                                color: page.theme.text
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: page.relativeFolder(mediaCard.modelData).length > 0
                                text: page.relativeFolder(mediaCard.modelData)
                                color: page.theme.textFaint
                                font.pixelSize: 10
                                elide: Text.ElideMiddle
                            }
                            Text {
                                Layout.fillWidth: true
                                text: page.formatUpdatedAt(mediaCard.modelData.updatedAt)
                                      + " · " + page.formatSize(mediaCard.modelData.size)
                                color: page.theme.textMuted
                                font.pixelSize: 10
                                elide: Text.ElideRight
                            }
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: previewDialog
        objectName: "outputPreviewDialog"
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: Math.min(820, Overlay.overlay ? Overlay.overlay.width - 64 : 820)
        height: Math.min(660, Overlay.overlay ? Overlay.overlay.height - 64 : 660)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 16
        visible: page.selected !== null
        title: page.selected ? String(page.selected.name || "输出媒体") : "输出媒体预览"

        onClosed: page.closePreview()

        background: Rectangle {
            radius: 14
            color: page.theme.surface
            border.color: page.theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 10

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        Layout.fillWidth: true
                        text: page.selected ? String(page.selected.name || "输出媒体") : ""
                        color: page.theme.text
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.selected ? String(page.selected.relativePath || "") : ""
                        color: page.theme.textMuted
                        font.family: "Cascadia Mono"
                        font.pixelSize: 10
                        elide: Text.ElideMiddle
                    }
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "选择本地预览副本"
                    onClicked: localPreviewDialog.open()
                }
                CjButton {
                    visible: page.selected !== null && page.selectedPreviewUrl.length > 0
                    theme: page.theme
                    compact: true
                    text: "系统打开"
                    onClicked: Qt.openUrlExternally(page.selectedPreviewUrl)
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "关闭"
                    onClicked: previewDialog.close()
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: 10
                color: page.theme.panelRaised
                border.color: page.theme.border
                border.width: 1
                clip: true

                Image {
                    id: previewImage
                    anchors.fill: parent
                    anchors.margins: 8
                    visible: page.selected !== null && !page.selectedIsVideo
                             && (page.localPreviewUrl.length > 0
                                 || page.itemPreviewUrl(page.selected).length > 0)
                    source: visible ? (page.localPreviewUrl.length > 0 ? page.localPreviewUrl
                                                                      : page.itemPreviewUrl(page.selected))
                                    : ""
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    onStatusChanged: {
                        if (status === Image.Error) {
                            page.localPreviewError = page.localPreviewUrl.length > 0
                                    ? "本地图片无法解码。"
                                    : "媒体桥解析/解码失败。"
                        } else if ((status === Image.Loading || status === Image.Ready)
                                   && !page.selectedIsVideo) {
                            page.localPreviewError = ""
                        }
                    }
                }

                Text {
                    anchors.centerIn: parent
                    width: parent.width - 64
                    visible: page.selected !== null && !page.selectedIsVideo
                             && page.localPreviewUrl.length === 0
                             && page.itemPreviewUrl(page.selected).length === 0
                    text: "该输出通过受限虚拟地址 " + String(page.selected ? page.selected.url || "" : "")
                          + " 提供，当前媒体桥未能解析。\n可点击“选择本地预览副本”从输出目录选择文件即时预览，或点击“图片目录”在本机打开。"
                    color: page.theme.textMuted
                    font.pixelSize: 12
                    lineHeight: 1.45
                    wrapMode: Text.WordWrap
                    horizontalAlignment: Text.AlignHCenter
                }

                Text {
                    anchors.centerIn: parent
                    width: parent.width - 64
                    visible: page.selected !== null && page.selectedIsVideo
                             && page.selectedPreviewUrl.length === 0
                    text: "Tela 视频输出："
                          + String(page.selected ? page.selected.name || "" : "")
                          + "\n当前媒体桥未能解析该成片地址。\n可点击“Tela 视频目录”用系统播放器查看原视频。"
                    color: page.theme.textMuted
                    font.pixelSize: 12
                    lineHeight: 1.45
                    wrapMode: Text.WordWrap
                    horizontalAlignment: Text.AlignHCenter
                }

                CjVideoPreview {
                    objectName: "outputVideoPreview"
                    anchors.fill: parent
                    anchors.margins: 8
                    visible: page.selected !== null && page.selectedIsVideo
                             && page.selectedPreviewUrl.length > 0
                    active: visible && page.active && previewDialog.visible
                    theme: page.theme
                    source: page.selectedPreviewUrl
                    autoPlay: true
                    emptyTitle: "视频尚未加载"
                    onPlaybackFailedOccurred: (message) => {
                        page.localPreviewError = message
                    }
                }

                Text {
                    anchors.bottom: parent.bottom
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottomMargin: 12
                    visible: page.localPreviewError.length > 0
                    text: page.localPreviewError
                    color: page.theme.danger
                    font.pixelSize: 11
                }
            }

            Text {
                Layout.fillWidth: true
                text: page.selected
                      ? page.formatUpdatedAt(page.selected.updatedAt) + " · " + page.formatSize(page.selected.size)
                        + (page.selected.mimeType ? " · " + String(page.selected.mimeType) : "")
                      : ""
                color: page.theme.textMuted
                font.pixelSize: 11
            }
        }
    }

    FileDialog {
        id: localPreviewDialog
        title: "选择本地预览副本"
        fileMode: FileDialog.OpenFile
        nameFilters: [
            "图片与视频 (*.png *.jpg *.jpeg *.webp *.gif *.bmp *.avif *.mp4 *.webm *.mov *.m4v *.mkv *.avi)",
            "图片 (*.png *.jpg *.jpeg *.webp *.gif *.bmp *.avif)",
            "视频 (*.mp4 *.webm *.mov *.m4v *.mkv *.avi)",
            "所有文件 (*)"
        ]
        onAccepted: {
            page.localPreviewUrl = String(selectedFile)
            page.localPreviewError = ""
        }
    }
}
