pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12
import QtQuick.Window 6.12
import QtQuick.Dialogs 6.12

Item {
    id: page
    objectName: "canvasPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string currentRoute: "canvas"
    property bool active: false
    property var canvasHost
    signal navigate(string route)
    signal notify(string message)

    property string tab: "tela"
    property string mode: "full-reference"
    property string prompt: ""
    property var selectedAssetIds: []
    property string firstFrameId: ""
    property string lastFrameId: ""
    property string duration: "5"
    property string resolution: "736×1024"
    property string customResolution: "1024×576"
    property string stage1Steps: "6"
    property string stage2Steps: "0"
    property string upscaler: ""
    property string model: ""
    property string sampler: "euler"
    property string audioMode: "generate"
    property bool advancedOpen: false
    property bool libraryOpen: false
    property string assetSearch: ""
    property bool updateOpen: false
    property string variant: "cu134"
    property string selectedVersion: ""
    property string dismissedJob: ""
    property string pendingFavorite: ""
    property var telaAssets: []
    property var telaModels: []
    property var telaState: ({})
    property string telaMessage: "Tela 尚未安装"
    property bool telaBusy: false
    property string jobId: ""
    property string jobStatus: "idle"
    property string jobMessage: ""
    property real jobProgress: 0
    property string previewUrl: ""
    property var output: null
    property bool telaSnapshotInitialized: false
    property string updateMessage: "尚未检查 Tela 版本"
    property bool updateBusy: false
    property real updatePercent: -1
    property string installedVersion: ""
    property string installedVariant: ""
    property bool installed: false
    property bool available: false
    property bool ready: false
    readonly property var mediaResolver: adapter.mediaBridge

    // Infinite canvas camera state.
    property real cameraX: 0
    property real cameraY: 0
    property real cameraZoom: 1
    property real dragStartX: 0
    property real dragStartY: 0
    property real dragOriginX: 0
    property real dragOriginY: 0
    property bool dragging: false

    readonly property var modes: [
        { "id": "full-reference", "label": "全参考", "detail": "图片、视频与音频" },
        { "id": "text-to-video", "label": "文生视频", "detail": "按提示词生成" },
        { "id": "first-last-frame", "label": "首尾帧", "detail": "指定关键帧" }
    ]
    readonly property var resolutions: ["736×1024", "1024×576", "1280×704", "1920×1088", "自定义"]
    readonly property var durations: [3, 5, 10, 15]
    readonly property var variants: [
        { "id": "cu134", "label": "cu134 · R580+" },
        { "id": "cu128", "label": "cu128 · R570+" }
    ]
    readonly property var chosenAssets: {
        const result = []
        for (let index = 0; index < selectedAssetIds.length; ++index) {
            for (let assetIndex = 0; assetIndex < telaAssets.length; ++assetIndex) {
                if (String(telaAssets[assetIndex].id || "") === String(selectedAssetIds[index])) {
                    result.push(telaAssets[assetIndex])
                    break
                }
            }
        }
        return result
    }
    readonly property var imageAssets: telaAssets.filter(function(asset) { return asset.kind === "image" })
    readonly property var displayAssets: {
        const term = assetSearch.trim().toLowerCase()
        if (!term) return telaAssets
        return telaAssets.filter(function(asset) {
            return String(asset.name || "").toLowerCase().indexOf(term) >= 0
        })
    }
    readonly property var packageVersions: {
        const all = launcherState.asList(telaState.assets)
        return all.filter(function(item) { return String(item.variant || "") === variant })
    }
    readonly property var selectedPackage: {
        for (let index = 0; index < packageVersions.length; ++index)
            if (String(packageVersions[index].version || "") === selectedVersion) return packageVersions[index]
        return null
    }
    readonly property var videoModels: telaModels.filter(function(item) { return item.isUpscaler !== true })
    readonly property var upscalers: telaModels.filter(function(item) { return item.isUpscaler === true })
    readonly property string videoModelId: {
        for (let index = 0; index < videoModels.length; ++index)
            if (String(videoModels[index].id || "") === model) return model
        const pattern = mode === "first-last-frame" ? /fl2va|fast|omni/i : /ref2va|omni/i
        for (let index = 0; index < videoModels.length; ++index)
            if (pattern.test(String(videoModels[index].id || ""))) return String(videoModels[index].id || "")
        return videoModels.length > 0 ? String(videoModels[0].id || "") : ""
    }
    readonly property string upscalerId: {
        for (let index = 0; index < upscalers.length; ++index)
            if (String(upscalers[index].id || "") === upscaler) return upscaler
        return upscalers.length > 0 ? String(upscalers[0].id || "") : ""
    }
    readonly property int firstSteps: Number(stage1Steps) || 0
    readonly property int secondSteps: Number(stage2Steps) || 0
    readonly property int totalSteps: firstSteps + secondSteps
    readonly property string jobKey: jobId + "/" + jobStatus + "/" + jobMessage
    readonly property bool showJob: jobStatus !== "idle" && (telaBusy || jobKey !== dismissedJob)
    readonly property var resultOutput: showJob && jobStatus === "completed" ? output : null
    readonly property string resolvedOutputUrl: resultOutput
                                                ? resolvedMediaUrl(String(resultOutput.url || "")) : ""
    readonly property bool favoriteSaved: {
        if (!resultOutput) return false
        for (let index = 0; index < telaAssets.length; ++index)
            if (String(telaAssets[index].favoriteOf || "") === String(resultOutput.name || "")) return true
        return false
    }
    readonly property bool favoriteBusy: !!resultOutput && pendingFavorite === String(resultOutput.name || "")
    readonly property bool comfyAddressValid: {
        const value = String(launcherState.comfyAddress || "")
        return launcherState.running && /^http:\/\/(127\.0\.0\.1|localhost)(:\d+)?(\/|$)/i.test(value)
    }
    readonly property string comfyMessage: canvasHost ? String(canvasHost.message || "") : ""
    readonly property bool comfyLoading: comfyAddressValid && !!canvasHost && canvasHost.running
                                         && comfyMessage.startsWith("正在连接 ")
    readonly property bool comfyPageVisible: comfyAddressValid && !!canvasHost && canvasHost.running
                                            && (comfyMessage === "ComfyUI 页面已加载。"
                                                || comfyMessage.startsWith("已拦截"))
    readonly property bool comfyStarting: launcherState.launchState === "Starting"
    readonly property bool canStartComfy: !!launcherState.environment && !launcherState.taskBusy && !launcherState.running
                                        && !comfyStarting && launcherState.launchState !== "Stopping"
    readonly property string customWidthText: String((resolution === "自定义" ? customResolution : resolution)).split(/[×xX]/)[0] || ""
    readonly property string customHeightText: String((resolution === "自定义" ? customResolution : resolution)).split(/[×xX]/)[1] || ""

    function selectTab(next) {
        if (next === "tela" || next === "comfy" || next === "infinite")
            tab = next
    }
    function toggleAsset(id) {
        const list = selectedAssetIds.slice()
        const index = list.indexOf(id)
        if (index >= 0) {
            list.splice(index, 1)
        } else {
            if (list.length >= 16) {
                notify("最多选择 16 个参考素材。")
                return
            }
            list.push(id)
        }
        selectedAssetIds = list
    }
    function importLocalFiles() {
        if (!adapter.submitFiles) {
            notify("当前宿主未提供本地文件选择通道。")
            return
        }
        telaImportDialog.open()
    }
    function resolvedMediaUrl(url) {
        if (!url || !mediaResolver || !mediaResolver.resolveUrl) return ""
        const resolved = mediaResolver.resolveUrl(String(url))
        return resolved ? String(resolved) : ""
    }
    function submitLocalFiles(urls) {
        const list = []
        if (urls) {
            for (let index = 0; index < urls.length; ++index)
                if (String(urls[index] || "").length > 0) list.push(String(urls[index]))
        }
        if (list.length === 0) {
            notify("未选择 Tela 素材文件。")
            return
        }
        if (adapter.submitFiles("tela.importAsset", {}, list))
            notify("正在导入 Tela 素材…")
        else
            notify("未能提交 Tela 素材导入。")
    }
    function startRender() {
        if (!installed) {
            updateOpen = true
            notify("请先选择安装 Tela 版本。")
            return
        }
        if (prompt.trim().length === 0) {
            notify("请先填写提示词。")
            return
        }
        if (!videoModelId) {
            notify("请先把 Tela 视频模型放到创界模型库。")
            return
        }
        if (mode === "first-last-frame" && firstFrameId.length === 0) {
            notify("首尾帧模式至少需要首帧。")
            return
        }
        if (!Number.isInteger(firstSteps) || firstSteps < 1 || firstSteps > 40
                || !Number.isInteger(secondSteps) || secondSteps < 0 || secondSteps > 20) {
            notify("一采步数可填 1 到 40，二采步数可填 0 到 20。")
            return
        }
        const width = Number(customWidthText)
        const height = Number(customHeightText)
        if (!width || !height || width % 32 !== 0 || height % 32 !== 0 || width < 32 || height < 32) {
            notify("输出宽和高都需要是 32 的正整数倍。")
            return
        }
        if (secondSteps && (!upscalerId || width < 64 || height < 64)) {
            notify("二采需要放大模型，宽和高至少 64。")
            return
        }
        const effectiveAudio = audioMode === "forced" && mode !== "full-reference" ? "generate" : audioMode
        if (effectiveAudio === "forced") {
            let audioCount = 0
            for (let index = 0; index < chosenAssets.length; ++index)
                if (chosenAssets[index].kind === "audio" || chosenAssets[index].kind === "video") audioCount += 1
            if (audioCount !== 1) {
                notify("保留参考音频需要一个音频文件或一个有声视频。")
                return
            }
        }
        dismissedJob = ""
        const payload = {
            "mode": mode,
            "prompt": prompt.trim(),
            "referenceAssetIds": mode === "full-reference" ? selectedAssetIds : [],
            "firstFrameId": mode === "first-last-frame" ? firstFrameId : null,
            "lastFrameId": mode === "first-last-frame" ? lastFrameId : null,
            "durationSeconds": Number(duration),
            "width": width,
            "height": height,
            "stage1Steps": firstSteps,
            "stage2Steps": secondSteps,
            "latentUpscaler": secondSteps ? upscalerId : "",
            "model": videoModelId,
            "sampler": sampler,
            "audioMode": effectiveAudio
        }
        jobId = ""
        if (!adapter.sendCommand("tela.render", payload))
            notify("未能提交 Tela 生成任务。")
    }
    function resetForm() {
        prompt = ""
        selectedAssetIds = []
        firstFrameId = ""
        lastFrameId = ""
        dismissedJob = jobKey
    }
    function setReferenceFromOutput() {
        if (!resultOutput) return
        const id = "output:" + String(resultOutput.name || "")
        const next = telaAssets.slice()
        let exists = false
        for (let index = 0; index < next.length; ++index)
            if (String(next[index].id || "") === id) exists = true
        if (!exists) next.push({ "id": id, "name": String(resultOutput.name || ""), "kind": "video", "meta": "输出视频 · MP4" })
        telaAssets = next
        if (selectedAssetIds.indexOf(id) < 0) toggleAsset(id)
        mode = "full-reference"
    }
    function favoriteOutput() {
        if (!resultOutput || favoriteSaved || favoriteBusy) return
        if (adapter.sendCommand("tela.favoriteOutput", { "name": String(resultOutput.name || "") }))
            pendingFavorite = String(resultOutput.name || "")
    }
    function toggleLibrary() {
        if (!libraryOpen) adapter.sendCommand("tela.assets")
        libraryOpen = !libraryOpen
    }
    function zoomAt(factor, anchorX, anchorY) {
        const nextZoom = Math.max(0.2, Math.min(4, cameraZoom * factor))
        const ratio = nextZoom / cameraZoom
        cameraX = anchorX - (anchorX - cameraX) * ratio
        cameraY = anchorY - (anchorY - cameraY) * ratio
        cameraZoom = nextZoom
    }
    function resetView() {
        cameraX = 0
        cameraY = 0
        cameraZoom = 1
    }

    function applyTelaSnapshot() {
        const snapshotTela = launcherState.tela && typeof launcherState.tela === "object"
                             ? launcherState.tela : ({})
        const hasTelaFields = Object.keys(snapshotTela).length > 0
        if (telaSnapshotInitialized && !hasTelaFields) return
        telaSnapshotInitialized = true
        const models = launcherState.asList(snapshotTela.models)
        const assets = launcherState.asList(snapshotTela.assets)
        telaState = Object.assign({}, page.telaState, snapshotTela, {
            "models": models.length > 0 ? models : launcherState.asList(page.telaState.models),
            "assets": assets.length > 0 ? assets : launcherState.asList(page.telaState.assets)
        })
        if (snapshotTela.installed !== undefined) installed = snapshotTela.installed === true
        if (snapshotTela.available !== undefined) available = snapshotTela.available === true
        if (snapshotTela.ready !== undefined) ready = snapshotTela.ready === true
        if (snapshotTela.version !== undefined) installedVersion = String(snapshotTela.version || "")
        if (snapshotTela.variant !== undefined) installedVariant = String(snapshotTela.variant || "")
        if (snapshotTela.message !== undefined)
            telaMessage = String(snapshotTela.message || (installed ? "Tela 已就绪" : "Tela 尚未安装"))
        if (snapshotTela.busy !== undefined) telaBusy = snapshotTela.busy === true
        if (snapshotTela.jobId !== undefined) jobId = snapshotTela.jobId ? String(snapshotTela.jobId) : ""
        if (snapshotTela.jobStatus !== undefined) jobStatus = String(snapshotTela.jobStatus || "idle")
        if (snapshotTela.jobMessage !== undefined) jobMessage = String(snapshotTela.jobMessage || "")
        if (snapshotTela.progress !== undefined) jobProgress = Number(snapshotTela.progress || 0)
        if (snapshotTela.previewUrl !== undefined) previewUrl = snapshotTela.previewUrl ? String(snapshotTela.previewUrl) : ""
        if (snapshotTela.output !== undefined)
            output = snapshotTela.output && typeof snapshotTela.output === "object" ? snapshotTela.output : null
        if (snapshotTela.updateMessage !== undefined)
            updateMessage = String(snapshotTela.updateMessage || "尚未检查 Tela 版本")
        if (snapshotTela.updateBusy !== undefined) updateBusy = snapshotTela.updateBusy === true
        if (snapshotTela.updatePercent !== undefined)
            updatePercent = snapshotTela.updatePercent !== null ? Number(snapshotTela.updatePercent) : -1
        if (models.length > 0) telaModels = models
        if (assets.length > 0) telaState = Object.assign({}, page.telaState, { "assets": assets })
    }
    function refreshTela() {
        adapter.sendCommand("tela.status")
        adapter.sendCommand("tela.models")
        adapter.sendCommand("tela.assets")
    }

    onActiveChanged: {
        if (active) {
            applyTelaSnapshot()
            if (tab === "tela") refreshTela()
        }
    }
    onTabChanged: if (active && tab === "tela") refreshTela()
    Component.onCompleted: {
        applyTelaSnapshot()
    }

    Connections {
        target: page.launcherState
        ignoreUnknownSignals: true
        function onTelaChanged() { page.applyTelaSnapshot() }
        function onSnapshotChanged() { page.applyTelaSnapshot() }
    }

    Connections {
        target: page.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            if (type === "canvas.select") {
                if (event.tab === "comfy") page.selectTab("comfy")
                else if (event.tab === "tela") page.selectTab("tela")
                else if (event.tab === "infinite") page.selectTab("infinite")
                return
            }
            if (type === "tela.status") {
                page.installed = event.installed === true
                page.available = event.available === true
                page.ready = event.ready === true
                page.installedVersion = String(event.version || "")
                page.installedVariant = String(event.variant || "")
                page.telaMessage = String(event.message || page.telaMessage)
                if (event.busy !== undefined) page.telaBusy = event.busy === true
                const assets = page.launcherState.asList(event.assets)
                if (assets.length > 0 || event.ok === true) {
                    page.telaState = Object.assign({}, page.telaState, {
                        "installed": page.installed,
                        "available": page.available,
                        "ready": page.ready,
                        "version": page.installedVersion,
                        "variant": page.installedVariant,
                        "message": page.telaMessage,
                        "busy": page.telaBusy,
                        "assets": assets
                    })
                }
                return
            }
            if (type === "tela.models.result") {
                if (event.ok === false) {
                    page.telaMessage = String(event.error || event.message || "Tela 模型查询失败。")
                    return
                }
                const models = page.launcherState.asList(event.models)
                if (models.length > 0 || event.ok === true) page.telaModels = models
                if (event.message) page.telaMessage = String(event.message)
                return
            }
            if (type === "tela.assets.result") {
                if (typeof event.favoriteName === "string"
                        && page.pendingFavorite === event.favoriteName) page.pendingFavorite = ""
                if (event.ok === false) {
                    page.pendingFavorite = ""
                    page.telaMessage = String(event.error || event.message || "Tela 素材查询失败。")
                    return
                }
                const next = page.launcherState.asList(event.assets)
                if (next.length > 0 || event.ok === true) {
                    page.telaAssets = next
                    const validIds = {}
                    for (let index = 0; index < next.length; ++index)
                        validIds[String(next[index].id || "")] = true
                    const imported = page.launcherState.asList(event.importedIds)
                    const selection = page.selectedAssetIds.slice()
                    for (let index = 0; index < imported.length; ++index)
                        if (selection.indexOf(imported[index]) < 0) selection.push(imported[index])
                    page.selectedAssetIds = selection.filter(function(id) { return validIds[id] === true }).slice(0, 16)
                    if (!validIds[page.firstFrameId]) page.firstFrameId = ""
                    if (!validIds[page.lastFrameId]) page.lastFrameId = ""
                }
                return
            }
            if (type === "tela.job") {
                const status = String(event.status || "idle")
                const starting = status === "submitting"
                page.jobId = typeof event.id === "string" ? event.id : ""
                page.jobStatus = status
                page.jobMessage = String(event.message || "")
                page.jobProgress = Number(event.progress || 0)
                page.telaBusy = ["submitting", "queued", "in_progress", "cancelling"].indexOf(status) >= 0
                if (starting) {
                    page.previewUrl = ""
                    page.output = null
                }
                return
            }
            if (type === "tela.preview") {
                if (String(event.jobId || "") === page.jobId
                        && typeof event.url === "string"
                        && event.url.indexOf("data:image/png;base64,") === 0)
                    page.previewUrl = event.url
                return
            }
            if (type === "tela.output") {
                if (typeof event.jobId === "string" && event.jobId === page.jobId
                        && typeof event.name === "string" && typeof event.url === "string"
                        && event.url.indexOf("https://outputs.launcher.local/") === 0)
                    page.output = { "jobId": event.jobId, "name": event.name, "url": event.url }
                return
            }
            if (type === "tela.update") {
                page.updateMessage = String(event.message || page.updateMessage)
                page.updateBusy = event.busy === true
                page.updatePercent = typeof event.percent === "number" ? event.percent : -1
                if (event.version !== undefined) page.installedVersion = String(event.version || "")
                if (event.variant !== undefined) page.installedVariant = String(event.variant || "")
                const assets = page.launcherState.asList(event.assets)
                if (assets.length > 0 || event.ok === true)
                    page.telaState = Object.assign({}, page.telaState, { "assets": assets })
                if (event.ok === false) {
                    page.updateBusy = false
                    page.updateMessage = String(event.error || event.message || page.updateMessage)
                }
                return
            }
            if (type === "toast" && String(event.command || "").indexOf("tela.") === 0
                    && String(event.severity || "") === "error") {
                page.updateBusy = false
                page.telaBusy = false
                page.pendingFavorite = ""
                page.updateMessage = String(event.message || page.updateMessage)
                page.telaMessage = String(event.message || "Tela 操作失败。")
                page.notify(page.telaMessage)
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            Layout.preferredHeight: 50
            color: "transparent"

            RowLayout {
                anchors.fill: parent
                anchors.topMargin: 4
                anchors.bottomMargin: 4
                spacing: 6

                Repeater {
                    model: [
                        { "id": "tela", "title": "Tela 视频", "detail": "参考生成" },
                        { "id": "comfy", "title": "ComfyUI", "detail": "原版画布" },
                        { "id": "infinite", "title": "无限画布", "detail": "空白画布" }
                    ]
                    delegate: Button {
                        id: tabButton
                        required property var modelData
                        Accessible.name: tabButton.modelData.id === "comfy"
                                         ? "ComfyUI 原版画布" : tabButton.modelData.title
                        readonly property bool selected: page.tab === modelData.id
                        Layout.preferredWidth: 146
                        Layout.fillHeight: true
                        padding: 0
                        hoverEnabled: true
                        focusPolicy: Qt.StrongFocus
                        onClicked: page.selectTab(modelData.id)
                        background: Rectangle {
                            radius: 8
                            color: tabButton.selected ? page.theme.accentSoft
                                   : tabButton.hovered ? page.theme.hover : "transparent"
                            border.color: tabButton.selected ? page.theme.borderStrong : "transparent"
                            border.width: tabButton.selected ? 1 : 0
                        }
                        contentItem: ColumnLayout {
                            spacing: 0
                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: tabButton.modelData.title
                                color: page.theme.text
                                font.family: "Segoe UI"
                                font.pixelSize: 12
                                font.weight: tabButton.selected ? Font.DemiBold : Font.Normal
                            }
                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: tabButton.modelData.detail
                                color: page.theme.textMuted
                                font.pixelSize: 10
                            }
                        }
                    }
                }
                Item { Layout.fillWidth: true }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 16
            clip: true

            // Tela surface
            Item {
                anchors.fill: parent
                visible: page.tab === "tela"

                ScrollView {
                    id: pageScroll
                    anchors.fill: parent
                    clip: true
                    contentWidth: pageScroll.availableWidth
                    ScrollBar.vertical.policy: ScrollBar.AsNeeded

                    ColumnLayout {

                        width: pageScroll.availableWidth
                        spacing: 12

                        CjCard {
                            Layout.fillWidth: true
                            theme: page.theme

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 12
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    Text {
                                        text: "Tela 视频 · MiniMax H3"
                                        color: page.theme.text
                                        font.pixelSize: 16
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: page.telaBusy ? "生成中 · " + page.jobMessage : page.telaMessage
                                        color: page.telaBusy ? page.theme.accent : page.theme.textMuted
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                }
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    text: "刷新状态"
                                    onClicked: page.refreshTela()
                                }
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    text: "版本管理" + (page.installedVersion.length > 0 ? " · " + page.installedVersion : "")
                                    onClicked: page.updateOpen = !page.updateOpen
                                }
                            }
                        }

                        CjCard {
                            Layout.fillWidth: true
                            visible: page.updateOpen
                            theme: page.theme
                            title: "Tela 版本管理"
                            description: page.installed
                                         ? [page.installedVersion, page.installedVariant].filter(Boolean).join(" · ")
                                         : "Tela 尚未安装"

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                CjComboBox {
                                    Layout.preferredWidth: 170
                                    theme: page.theme
                                    model: page.variants.map(function(item) { return item.label })
                                    currentIndex: page.variant === "cu128" ? 1 : 0
                                    enabled: !page.updateBusy
                                    onActivated: function(index) {
                                        page.variant = index === 1 ? "cu128" : "cu134"
                                        page.selectedVersion = ""
                                    }
                                }
                                CjComboBox {
                                    Layout.fillWidth: true
                                    theme: page.theme
                                    enabled: !page.updateBusy && page.packageVersions.length > 0
                                    model: page.packageVersions.map(function(item) {
                                        return String(item.version || "")
                                                + (item.local ? " · 已安装" : item.size ? " · " + Math.round(Number(item.size) / 1000000) + " MB" : "")
                                    })
                                    currentIndex: {
                                        for (let index = 0; index < page.packageVersions.length; ++index)
                                            if (String(page.packageVersions[index].version || "") === page.selectedVersion) return index
                                        return -1
                                    }
                                    onActivated: function(index) {
                                        if (index >= 0 && index < page.packageVersions.length)
                                            page.selectedVersion = String(page.packageVersions[index].version || "")
                                    }
                                }
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    text: "检查更新"
                                    enabled: !page.updateBusy
                                    onClicked: page.adapter.sendCommand("tela.checkUpdates")
                                }
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    tone: "primary"
                                    text: page.selectedPackage && page.selectedPackage.local ? "启用所选版本" : "选择并安装"
                                    enabled: !!page.selectedPackage && !page.updateBusy && !page.telaBusy
                                    onClicked: page.adapter.sendCommand("tela.installVersion", {
                                        "version": page.selectedVersion,
                                        "variant": page.variant
                                    })
                                }
                            }
                            Text {
                                Layout.fillWidth: true
                                text: page.updateMessage
                                      + (page.updatePercent >= 0 ? " " + Math.round(page.updatePercent) + "%" : "")
                                      + " · 安装时校验发布包 SHA-256，NVIDIA 驱动要求见 CUDA 选项。"
                                color: page.theme.textMuted
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                            }
                        }

                        CjSectionTabs {
                            Layout.fillWidth: true
                            theme: page.theme
                            items: page.modes
                            current: page.mode
                            onSelected: function(id) { page.mode = id }
                        }

                        GridLayout {
                            id: telaLayout
                            Layout.fillWidth: true
                            columns: pageScroll.availableWidth >= 862 ? 2 : 1
                            columnSpacing: 12
                            rowSpacing: 12

                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignTop
                                Layout.preferredWidth: 568
                                spacing: 12

                                CjCard {
                                    Layout.fillWidth: true
                                    theme: page.theme
                                    title: "提示词"
                                    description: "描述画面、镜头、动作、声音和对白；最多 20,000 字。"

                                    TextArea {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 112
                                        text: page.prompt
                                        placeholderText: "描述画面、镜头、动作、声音和对白…"
                                        placeholderTextColor: page.theme.textFaint
                                        color: page.theme.text
                                        selectionColor: page.theme.accentSoft
                                        selectedTextColor: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                        wrapMode: TextEdit.Wrap
                                        selectByMouse: true
                                        background: Rectangle {
                                            radius: 9
                                            color: page.theme.field
                                            border.color: page.theme.border
                                            border.width: 1
                                        }
                                        onTextChanged: if (text !== page.prompt) page.prompt = text.slice(0, 20000)
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Text {
                                            Layout.fillWidth: true
                                            text: page.prompt.length.toLocaleString() + " / 20,000"
                                            color: page.theme.textFaint
                                            font.pixelSize: 10
                                        }
                                        CjButton {
                                            theme: page.theme
                                            compact: true
                                            text: "清空"
                                            onClicked: page.prompt = ""
                                        }
                                    }
                                }

                                CjCard {
                                    Layout.fillWidth: true
                                    visible: page.mode !== "text-to-video"
                                    theme: page.theme
                                    title: page.mode === "full-reference" ? "参考素材" : "首尾帧"
                                    description: page.mode === "full-reference"
                                                 ? "按选择顺序传给 Tela，最多 16 个参考素材。"
                                                 : "至少选择一张首帧图片；尾帧可选。"

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        CjButton {
                                            theme: page.theme
                                            compact: true
                                            text: page.libraryOpen ? "关闭素材库" : "选择素材"
                                            onClicked: page.toggleLibrary()
                                        }
                                        CjButton {
                                            theme: page.theme
                                            compact: true
                                            text: "导入本地文件"
                                            enabled: !page.telaBusy && !page.updateBusy
                                            onClicked: page.importLocalFiles()
                                        }
                                        Item { Layout.fillWidth: true }
                                        Text {
                                            visible: page.mode === "full-reference"
                                            text: "已选 " + page.selectedAssetIds.length + " / 16"
                                            color: page.theme.textMuted
                                            font.pixelSize: 11
                                        }
                                    }

                                    Flow {
                                        Layout.fillWidth: true
                                        visible: page.mode === "full-reference"
                                        spacing: 7
                                        Repeater {
                                            model: page.chosenAssets
                                            delegate: Rectangle {
                                                id: chosenChip
                                                required property var modelData
                                                implicitWidth: chipRow.implicitWidth + 22
                                                implicitHeight: 34
                                                radius: 8
                                                color: page.theme.accentSoft
                                                border.color: page.theme.borderStrong
                                                border.width: 1
                                                RowLayout {
                                                    id: chipRow
                                                    anchors.centerIn: parent
                                                    spacing: 6
                                                    Text {
                                                        text: String(chosenChip.modelData.name || "")
                                                        color: page.theme.text
                                                        font.pixelSize: 11
                                                        Layout.maximumWidth: 190
                                                        elide: Text.ElideRight
                                                    }
                                                    CjButton {
                                                        theme: page.theme
                                                        compact: true
                                                        tone: "ghost"
                                                        text: "×"
                                                        implicitWidth: 24
                                                        onClicked: page.toggleAsset(String(chosenChip.modelData.id || ""))
                                                    }
                                                }
                                            }
                                        }
                                        Text {
                                            visible: page.chosenAssets.length === 0
                                            text: "从创界素材库选择，或导入本地图片、视频、音频。"
                                            color: page.theme.textMuted
                                            font.pixelSize: 11
                                        }
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        visible: page.mode === "first-last-frame"
                                        spacing: 12
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 4
                                            Text { text: "首帧"; color: page.theme.textMuted; font.pixelSize: 11 }
                                            CjComboBox {
                                                Layout.fillWidth: true
                                                theme: page.theme
                                                model: ["未选择"].concat(page.imageAssets.map(function(asset) { return String(asset.name || "") }))
                                                currentIndex: {
                                                    if (!page.firstFrameId) return 0
                                                    for (let index = 0; index < page.imageAssets.length; ++index)
                                                        if (String(page.imageAssets[index].id || "") === page.firstFrameId) return index + 1
                                                    return 0
                                                }
                                                onActivated: function(index) {
                                                    page.firstFrameId = index > 0 && index - 1 < page.imageAssets.length
                                                            ? String(page.imageAssets[index - 1].id || "") : ""
                                                }
                                            }
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 4
                                            Text { text: "尾帧"; color: page.theme.textMuted; font.pixelSize: 11 }
                                            CjComboBox {
                                                Layout.fillWidth: true
                                                theme: page.theme
                                                model: ["未选择"].concat(page.imageAssets.map(function(asset) { return String(asset.name || "") }))
                                                currentIndex: {
                                                    if (!page.lastFrameId) return 0
                                                    for (let index = 0; index < page.imageAssets.length; ++index)
                                                        if (String(page.imageAssets[index].id || "") === page.lastFrameId) return index + 1
                                                    return 0
                                                }
                                                onActivated: function(index) {
                                                    page.lastFrameId = index > 0 && index - 1 < page.imageAssets.length
                                                            ? String(page.imageAssets[index - 1].id || "") : ""
                                                }
                                            }
                                        }
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        visible: page.libraryOpen
                                        Layout.preferredHeight: visible ? libraryColumn.implicitHeight + 24 : 0
                                        radius: 10
                                        color: page.theme.panelRaised
                                        border.color: page.theme.border
                                        border.width: 1

                                        ColumnLayout {
                                            id: libraryColumn
                                            anchors.fill: parent
                                            anchors.margins: 12
                                            spacing: 8
                                            RowLayout {
                                                Layout.fillWidth: true
                                                spacing: 8
                                                Text {
                                                    text: "创界素材库"
                                                    color: page.theme.text
                                                    font.pixelSize: 12
                                                    font.weight: Font.DemiBold
                                                }
                                                CjTextField {
                                                    Layout.fillWidth: true
                                                    theme: page.theme
                                                    compact: true
                                                    text: page.assetSearch
                                                    placeholderText: "搜索素材名称"
                                                    onTextEdited: page.assetSearch = text
                                                }
                                            }
                                            Text {
                                                Layout.fillWidth: true
                                                visible: page.displayAssets.length === 0
                                                text: page.assetSearch ? "找不到匹配的素材。" : "素材库中暂无参考素材，可先导入本地文件。"
                                                color: page.theme.textMuted
                                                font.pixelSize: 11
                                                topPadding: 8
                                                bottomPadding: 8
                                            }
                                            GridLayout {
                                                Layout.fillWidth: true
                                                visible: page.displayAssets.length > 0
                                                columns: 3
                                                columnSpacing: 7
                                                rowSpacing: 7
                                                Repeater {
                                                    model: page.displayAssets
                                                    delegate: Button {
                                                        id: assetButton
                                                        required property var modelData
                                                        readonly property bool chosen: page.selectedAssetIds.indexOf(String(modelData.id || "")) >= 0
                                                        Layout.fillWidth: true
                                                        Layout.preferredHeight: 42
                                                        padding: 0
                                                        hoverEnabled: true
                                                        onClicked: {
                                                            if (page.mode === "full-reference") page.toggleAsset(String(modelData.id || ""))
                                                        }
                                                        background: Rectangle {
                                                            radius: 8
                                                            color: assetButton.chosen ? page.theme.accentSoft : page.theme.field
                                                            border.color: assetButton.chosen ? page.theme.accent : page.theme.border
                                                            border.width: 1
                                                        }
                                                        contentItem: Text {
                                                            text: (assetButton.chosen ? "✓ " : "") + String(assetButton.modelData.name || "")
                                                            color: page.theme.text
                                                            font.pixelSize: 11
                                                            elide: Text.ElideRight
                                                            leftPadding: 9
                                                            rightPadding: 9
                                                        }
                                                    }
                                                }
                                            }
                                            Text {
                                                Layout.fillWidth: true
                                                visible: page.mode === "first-last-frame"
                                                text: "首尾帧模式请在下方选择首帧与尾帧图片。"
                                                color: page.theme.textFaint
                                                font.pixelSize: 10
                                            }
                                        }
                                    }
                                }

                                CjCard {
                                    Layout.fillWidth: true
                                    theme: page.theme
                                    title: "一采 / 二采"
                                    description: "二采使用模型库中的 H3 潜空间放大模型。"

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 10
                                        ColumnLayout {
                                            spacing: 4
                                            Text { text: "一采步数（1–40）"; color: page.theme.textMuted; font.pixelSize: 11 }
                                            CjTextField {
                                                Layout.preferredWidth: 150
                                                theme: page.theme
                                                text: page.stage1Steps
                                                validator: IntValidator { bottom: 1; top: 40 }
                                                onTextEdited: page.stage1Steps = text
                                            }
                                        }
                                        ColumnLayout {
                                            spacing: 4
                                            Text { text: "二采步数（0–20）"; color: page.theme.textMuted; font.pixelSize: 11 }
                                            CjTextField {
                                                Layout.preferredWidth: 150
                                                theme: page.theme
                                                text: page.stage2Steps
                                                validator: IntValidator { bottom: 0; top: 20 }
                                                onTextEdited: page.stage2Steps = text
                                            }
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 4
                                            Text { text: "二采放大模型"; color: page.theme.textMuted; font.pixelSize: 11 }
                                            CjComboBox {
                                                Layout.fillWidth: true
                                                theme: page.theme
                                                enabled: page.secondSteps > 0 && page.upscalers.length > 0
                                                model: page.upscalers.length > 0
                                                       ? page.upscalers.map(function(item) { return String(item.name || item.id || "") })
                                                       : ["未找到放大模型"]
                                                currentIndex: {
                                                    for (let index = 0; index < page.upscalers.length; ++index)
                                                        if (String(page.upscalers[index].id || "") === page.upscalerId) return index
                                                    return 0
                                                }
                                                onActivated: function(index) {
                                                    if (index >= 0 && index < page.upscalers.length)
                                                        page.upscaler = String(page.upscalers[index].id || "")
                                                }
                                            }
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: "共 " + page.totalSteps + " 步 · 一采 " + page.firstSteps + " 步"
                                              + (page.secondSteps > 0 ? " · 二采 " + page.secondSteps + " 步" : " · 二采已关闭")
                                        color: page.theme.textMuted
                                        font.pixelSize: 11
                                    }
                                }

                                CjCard {
                                    Layout.fillWidth: true
                                    theme: page.theme
                                    title: "视频设置"

                                    GridLayout {
                                        Layout.fillWidth: true
                                        columns: 3
                                        columnSpacing: 10
                                        rowSpacing: 9

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 4
                                            Text { text: "时长"; color: page.theme.textMuted; font.pixelSize: 11 }
                                            CjComboBox {
                                                Layout.fillWidth: true
                                                theme: page.theme
                                                model: page.durations.map(function(item) { return String(item) + " 秒" })
                                                currentIndex: page.durations.indexOf(Number(page.duration))
                                                onActivated: function(index) {
                                                    if (index >= 0 && index < page.durations.length) page.duration = String(page.durations[index])
                                                }
                                            }
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 4
                                            Text { text: "输出分辨率"; color: page.theme.textMuted; font.pixelSize: 11 }
                                            CjComboBox {
                                                Layout.fillWidth: true
                                                theme: page.theme
                                                model: page.resolutions
                                                currentIndex: page.resolutions.indexOf(page.resolution)
                                                onActivated: function(index) {
                                                    if (index >= 0 && index < page.resolutions.length) page.resolution = page.resolutions[index]
                                                }
                                            }
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 4
                                            Text { text: "模型"; color: page.theme.textMuted; font.pixelSize: 11 }
                                            CjComboBox {
                                                Layout.fillWidth: true
                                                theme: page.theme
                                                model: page.videoModels.length > 0
                                                       ? page.videoModels.map(function(item) { return String(item.name || item.id || "") })
                                                       : ["未找到 Tela 视频模型"]
                                                currentIndex: {
                                                    for (let index = 0; index < page.videoModels.length; ++index)
                                                        if (String(page.videoModels[index].id || "") === page.videoModelId) return index
                                                    return 0
                                                }
                                                onActivated: function(index) {
                                                    if (index >= 0 && index < page.videoModels.length)
                                                        page.model = String(page.videoModels[index].id || "")
                                                }
                                            }
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            Layout.columnSpan: 3
                                            visible: page.resolution === "自定义"
                                            spacing: 4
                                            Text { text: "自定义宽高（32 的倍数）"; color: page.theme.textMuted; font.pixelSize: 11 }
                                            CjTextField {
                                                Layout.fillWidth: true
                                                theme: page.theme
                                                text: page.customResolution
                                                placeholderText: "1024×576"
                                                onTextEdited: page.customResolution = text
                                            }
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        visible: page.videoModels.length === 0
                                        text: "将 H3 视频权重放到模型库的 mods/diffusion_models 后刷新。"
                                        color: page.theme.textMuted
                                        font.pixelSize: 11
                                        wrapMode: Text.WordWrap
                                    }
                                }

                                CjButton {
                                    Layout.alignment: Qt.AlignLeft
                                    theme: page.theme
                                    compact: true
                                    tone: "ghost"
                                    text: page.advancedOpen ? "收起高级参数" : "展开高级参数"
                                    onClicked: page.advancedOpen = !page.advancedOpen
                                }

                                CjCard {
                                    Layout.fillWidth: true
                                    visible: page.advancedOpen
                                    theme: page.theme
                                    title: "高级参数"

                                    GridLayout {
                                        Layout.fillWidth: true
                                        columns: 2
                                        columnSpacing: 12

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 4
                                            Text { text: "采样器"; color: page.theme.textMuted; font.pixelSize: 11 }
                                            CjComboBox {
                                                Layout.fillWidth: true
                                                theme: page.theme
                                                model: ["euler", "lcm", "piflow"]
                                                currentIndex: ["euler", "lcm", "piflow"].indexOf(page.sampler)
                                                onActivated: function(index) {
                                                    const values = ["euler", "lcm", "piflow"]
                                                    if (index >= 0 && index < values.length) page.sampler = values[index]
                                                }
                                            }
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 4
                                            Text { text: "音频模式"; color: page.theme.textMuted; font.pixelSize: 11 }
                                            CjComboBox {
                                                Layout.fillWidth: true
                                                theme: page.theme
                                                model: {
                                                    const values = ["生成对白与声音"]
                                                    if (page.mode === "full-reference") values.push("保留参考音频")
                                                    values.push("不生成音频")
                                                    return values
                                                }
                                                currentIndex: page.audioMode === "forced" ? 1 : page.audioMode === "none" ? 2 : 0
                                                onActivated: function(index) {
                                                    if (page.mode === "full-reference") {
                                                        page.audioMode = index === 1 ? "forced" : index === 2 ? "none" : "generate"
                                                    } else {
                                                        page.audioMode = index === 1 ? "none" : "generate"
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    CjButton {
                                        theme: page.theme
                                        tone: "primary"
                                        text: page.telaBusy ? "正在生成…" : "生成 Tela 视频"
                                        enabled: !page.telaBusy && !page.updateBusy
                                        onClicked: page.startRender()
                                    }
                                    CjButton {
                                        theme: page.theme
                                        text: "重置"
                                        enabled: !page.telaBusy
                                        onClicked: page.resetForm()
                                    }
                                    Item { Layout.fillWidth: true }
                                    CjButton {
                                        theme: page.theme
                                        compact: true
                                        text: "打开输出媒体"
                                        onClicked: page.navigate("material-output")
                                    }
                                }
                            }

                            CjCard {
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignTop
                                Layout.preferredWidth: 340
                                Layout.maximumWidth: telaLayout.columns === 2 ? 440 : Number.POSITIVE_INFINITY
                                theme: page.theme
                                title: "实时预览"
                                description: page.showJob ? page.jobMessage : "生成后显示预览和成片。"

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 250
                                    clip: true
                                    radius: 10
                                    color: page.theme.panelRaised
                                    border.color: page.theme.border
                                    border.width: 1

                                    ColumnLayout {
                                        anchors.centerIn: parent
                                        width: Math.max(0, parent.width - 24)
                                        visible: (!page.resultOutput || page.resolvedOutputUrl.length === 0)
                                                 && !(page.telaBusy && page.previewUrl.length > 0)
                                        spacing: 6
                                        Text {
                                            Layout.alignment: Qt.AlignHCenter
                                            text: page.resultOutput ? String(page.resultOutput.name || "Tela 成片")
                                                  : page.telaBusy ? String(Math.round(page.jobProgress)) + "%"
                                                  : "等待生成"
                                            color: page.theme.text
                                            font.pixelSize: 15
                                            font.weight: Font.DemiBold
                                        }
                                        Text {
                                            Layout.alignment: Qt.AlignHCenter
                                            visible: !!page.resultOutput
                                            text: page.resultOutput ? String(page.resultOutput.url || "") : ""
                                            horizontalAlignment: Text.AlignHCenter
                                            color: page.theme.textMuted
                                            font.pixelSize: 10
                                            Layout.fillWidth: true
                                            elide: Text.ElideMiddle
                                        }
                                        Text {
                                            Layout.alignment: Qt.AlignHCenter
                                            visible: !!page.resultOutput && page.resolvedOutputUrl.length > 0
                                            text: "已解析本地成片：" + page.resolvedOutputUrl
                                            color: page.theme.textFaint
                                            font.pixelSize: 10
                                            wrapMode: Text.WordWrap
                                            Layout.fillWidth: true
                                            horizontalAlignment: Text.AlignHCenter
                                            elide: Text.ElideMiddle
                                        }
                                        Text {
                                            Layout.alignment: Qt.AlignHCenter
                                            visible: !!page.resultOutput && page.resolvedOutputUrl.length === 0
                                            text: "当前宿主媒体桥未能解析该成片地址，请检查输出目录映射或打开输出媒体。"
                                            color: page.theme.textFaint
                                            font.pixelSize: 10
                                            wrapMode: Text.WordWrap
                                            Layout.fillWidth: true
                                            horizontalAlignment: Text.AlignHCenter
                                        }
                                        CjButton {
                                            Layout.alignment: Qt.AlignHCenter
                                            visible: !!page.resultOutput && page.resolvedOutputUrl.length > 0
                                            theme: page.theme
                                            compact: true
                                            text: "用系统播放器打开成片"
                                            onClicked: Qt.openUrlExternally(page.resolvedOutputUrl)
                                        }
                                    }

                                    Image {
                                        objectName: "canvasTelaLivePreview"
                                        anchors.fill: parent
                                        anchors.margins: 8
                                        visible: page.telaBusy && page.previewUrl.length > 0 && !page.resultOutput
                                        source: visible ? page.previewUrl : ""
                                        fillMode: Image.PreserveAspectFit
                                        asynchronous: true
                                        cache: false
                                    }

                                    CjVideoPreview {
                                        objectName: "canvasTelaVideoPreview"
                                        anchors.fill: parent
                                        anchors.margins: 8
                                        visible: !!page.resultOutput && page.resolvedOutputUrl.length > 0
                                        active: visible && page.active && page.tab === "tela"
                                        theme: page.theme
                                        source: page.resolvedOutputUrl
                                        autoPlay: false
                                        emptyTitle: "Tela 成片尚未加载"
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    visible: page.telaBusy
                                    Layout.preferredHeight: 7
                                    radius: 4
                                    color: page.theme.border
                                    Rectangle {
                                        width: parent.width * Math.max(0, Math.min(1, page.jobProgress / 100))
                                        height: parent.height
                                        radius: 4
                                        color: page.theme.accent
                                    }
                                }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    visible: page.showJob
                                    Text {
                                        Layout.fillWidth: true
                                        text: (page.resultOutput ? String(page.resultOutput.name || "") : page.jobId || "Tela 任务")
                                              + " · " + page.jobMessage
                                        color: page.theme.textMuted
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                    Flow {
                                        Layout.fillWidth: true
                                        spacing: 6
                                        CjButton {
                                            visible: !!page.resultOutput
                                            theme: page.theme
                                            compact: true
                                            text: "用作参考"
                                            onClicked: page.setReferenceFromOutput()
                                        }
                                        CjButton {
                                            visible: !!page.resultOutput
                                            theme: page.theme
                                            compact: true
                                            text: page.favoriteSaved ? "已收藏" : page.favoriteBusy ? "收藏中…" : "收藏到素材库"
                                            enabled: !page.favoriteSaved && !page.favoriteBusy
                                            onClicked: page.favoriteOutput()
                                        }
                                        CjButton {
                                            visible: page.telaBusy
                                            theme: page.theme
                                            compact: true
                                            destructive: true
                                            text: "取消任务"
                                            enabled: page.jobStatus !== "cancelling"
                                            onClicked: page.adapter.sendCommand("tela.cancel", {"jobId": page.jobId})
                                        }
                                        CjButton {
                                            visible: page.showJob && !page.telaBusy
                                            theme: page.theme
                                            compact: true
                                            text: "清空任务"
                                            onClicked: page.dismissedJob = page.jobKey
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ComfyUI surface
            Item {
                anchors.fill: parent
                visible: page.tab === "comfy"

                ColumnLayout {
                    anchors.fill: parent
                    visible: page.comfyPageVisible
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            Layout.fillWidth: true
                            text: page.comfyMessage.startsWith("已拦截") ? page.comfyMessage : ""
                            color: page.theme.textMuted
                            elide: Text.ElideRight
                        }
                        CjButton {
                            theme: page.theme
                            compact: true
                            text: "用浏览器打开"
                            onClicked: page.adapter.sendCommand("launcher.openComfy")
                        }
                    }
                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true

                        WindowContainer {
                            anchors.fill: parent
                            window: page.canvasHost ? page.canvasHost.webWindow : null
                        }
                    }
                }

                CjEmptyState {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 40, 520)
                    visible: !page.comfyPageVisible
                    theme: page.theme
                    glyph: page.comfyStarting ? "◌" : "⌘"
                    title: page.comfyLoading ? "正在加载 ComfyUI 画布"
                           : page.comfyStarting ? "正在启动 ComfyUI"
                           : page.launcherState.running ? "无法在内置画布打开"
                           : "ComfyUI 尚未运行"
                    detail: page.launcherState.running
                            ? (page.comfyMessage || "当前地址无法在内置画布中加载。")
                            : page.launcherState.environment ? "启动后，原版 ComfyUI 界面会显示在这里。"
                            : "请先添加或创建 ComfyUI 环境，再启动画布。"
                    actionText: page.launcherState.running ? "用浏览器打开"
                                 : page.comfyStarting ? "正在启动"
                                 : page.launcherState.environment ? "启动 ComfyUI" : "配置环境"
                    onAction: {
                        if (page.launcherState.running) page.adapter.sendCommand("launcher.openComfy")
                        else if (!page.launcherState.environment) page.navigate("environment")
                        else if (page.canStartComfy) page.adapter.sendCommand("launcher.start")
                    }
                }
            }

            // Infinite canvas surface
            Item {
                id: infiniteViewport
                anchors.fill: parent
                visible: page.tab === "infinite"
                clip: true
                focus: true
                Accessible.role: Accessible.Pane
                Accessible.name: "无限画布，可拖动或滚轮缩放"

                Rectangle {
                    anchors.fill: parent
                    color: page.theme.background
                }

                Canvas {
                    id: gridCanvas
                    anchors.fill: parent
                    antialiasing: page.theme.isGold
                    readonly property color accent: page.theme.accent

                    function drawDotLayer(context, spacing, opacity) {
                        const offsetX = page.cameraX % spacing
                        const offsetY = page.cameraY % spacing
                        context.globalAlpha = opacity
                        context.beginPath()
                        for (let y = offsetY; y <= height + 1; y += spacing) {
                            for (let x = offsetX; x <= width + 1; x += spacing)
                                context.ellipse(x - 1, y - 1, 2, 2)
                        }
                        context.fill()
                    }

                    function drawDots(context) {
                        if (width < 36 || height < 36) return
                        context.beginPath()
                        context.roundedRect(0, 0, width, height, 18, 18)
                        context.fillStyle = page.theme.surface
                        context.fill()
                        context.clip()

                        const ink = context.createRadialGradient(width / 2, height / 2, 0,
                                                                 width / 2, height / 2, Math.max(width, height) * 0.6)
                        ink.addColorStop(0, Qt.alpha(page.theme.text, 0.27))
                        ink.addColorStop(1, Qt.alpha(page.theme.text, 0.10))
                        context.fillStyle = ink

                        // Fade between aligned scales so zooming out never crowds the dots together.
                        let spacing = 22 * page.cameraZoom
                        while (spacing < 14) spacing *= 2
                        while (spacing >= 28) spacing /= 2
                        const detail = Math.min(1, (spacing - 14) / 4)
                        if (detail < 1) drawDotLayer(context, spacing * 2, 1 - detail)
                        drawDotLayer(context, spacing, detail)
                    }

                    function drawGrid(context, spacing, lineWidth, opacity) {
                        const offsetX = ((page.cameraX % spacing) + spacing) % spacing
                        const offsetY = ((page.cameraY % spacing) + spacing) % spacing
                        context.fillStyle = Qt.rgba(accent.r, accent.g, accent.b, opacity)
                        for (let x = offsetX; x < width; x += spacing)
                            context.fillRect(x, 0, lineWidth, height)
                        for (let y = offsetY; y < height; y += spacing)
                            context.fillRect(0, y, width, lineWidth)
                    }

                    onPaint: {
                        const context = getContext("2d")
                        context.reset()
                        context.clearRect(0, 0, width, height)
                        if (page.theme.isGold) {
                            drawDots(context)
                            return
                        }
                        const spacing = 30 * page.cameraZoom
                        drawGrid(context, spacing, 0.7, 0.13)
                        drawGrid(context, spacing * 4, 0.8, 0.22)
                    }
                    onAvailableChanged: if (available && visible) requestPaint()
                    onVisibleChanged: if (visible) requestPaint()
                    onWidthChanged: if (visible) requestPaint()
                    onHeightChanged: if (visible) requestPaint()
                    onAccentChanged: if (visible) requestPaint()
                    Connections {
                        target: page
                        enabled: gridCanvas.visible
                        function onCameraXChanged() { gridCanvas.requestPaint() }
                        function onCameraYChanged() { gridCanvas.requestPaint() }
                        function onCameraZoomChanged() { gridCanvas.requestPaint() }
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton
                    hoverEnabled: true
                    cursorShape: page.dragging ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                    onPressed: function(mouse) {
                        page.dragging = true
                        page.dragStartX = mouse.x
                        page.dragStartY = mouse.y
                        page.dragOriginX = page.cameraX
                        page.dragOriginY = page.cameraY
                    }
                    onPositionChanged: function(mouse) {
                        if (!page.dragging) return
                        page.cameraX = page.dragOriginX + (mouse.x - page.dragStartX)
                        page.cameraY = page.dragOriginY + (mouse.y - page.dragStartY)
                    }
                    onReleased: page.dragging = false
                    onCanceled: page.dragging = false
                    onWheel: function(wheel) {
                        const motion = wheel.pixelDelta.y || wheel.angleDelta.y
                        const delta = Math.max(-180, Math.min(180, motion))
                        page.zoomAt(Math.exp(delta * 0.0015), wheel.x, wheel.y)
                    }
                }

                Rectangle {
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.rightMargin: 22
                    anchors.bottomMargin: 20
                    width: controls.implicitWidth + 18
                    height: 38
                    radius: page.theme.isGold ? 13 : 9
                    color: page.theme.isGold ? Qt.alpha(page.theme.surface, 0.84) : page.theme.surface
                    border.color: page.theme.isGold ? Qt.alpha(page.theme.highlight, 0.24) : page.theme.border
                    border.width: 1

                    RowLayout {
                        id: controls
                        anchors.centerIn: parent
                        spacing: 5
                        CjButton {
                            theme: page.theme
                            compact: true
                            tone: "ghost"
                            text: "−"
                            Layout.preferredWidth: page.theme.isGold ? 34 : implicitWidth
                            Accessible.name: "缩小"
                            onClicked: page.zoomAt(0.8, infiniteViewport.width / 2, infiniteViewport.height / 2)
                        }
                        Text {
                            Layout.preferredWidth: 52
                            text: Math.round(page.cameraZoom * 100) + "%"
                            color: page.theme.text
                            font.family: "Cascadia Mono"
                            font.pixelSize: 11
                            horizontalAlignment: Text.AlignHCenter
                        }
                        CjButton {
                            theme: page.theme
                            compact: true
                            tone: "ghost"
                            text: "+"
                            Layout.preferredWidth: page.theme.isGold ? 34 : implicitWidth
                            Accessible.name: "放大"
                            onClicked: page.zoomAt(1.25, infiniteViewport.width / 2, infiniteViewport.height / 2)
                        }
                        CjButton {
                            theme: page.theme
                            compact: true
                            text: "重置"
                            onClicked: page.resetView()
                        }
                    }
                }

                Rectangle {
                    visible: !page.theme.isGold
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.leftMargin: 20
                    anchors.topMargin: 16
                    width: gestureHint.implicitWidth + 18
                    height: gestureHint.implicitHeight + 12
                    radius: 7
                    color: page.theme.surface
                    border.color: page.theme.border

                    Text {
                        id: gestureHint
                        anchors.centerIn: parent
                        text: "左键拖动 · 滚轮缩放"
                        color: page.theme.textMuted
                        font.pixelSize: 11
                    }
                }
            }
        }
    }

    FileDialog {
        id: telaImportDialog
        title: "导入 Tela 参考素材"
        fileMode: FileDialog.OpenFiles
        nameFilters: [
            "图片/视频/音频 (*.png *.jpg *.jpeg *.webp *.gif *.bmp *.avif *.mp4 *.webm *.mov *.wav *.mp3 *.m4a *.flac)",
            "所有文件 (*)"
        ]
        onAccepted: page.submitLocalFiles(selectedFiles)
    }
}
