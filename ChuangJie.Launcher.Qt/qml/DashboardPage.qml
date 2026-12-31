pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Flickable {
    id: page
    objectName: "dashboardPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property bool active: true
    property string currentRoute: "home"
    signal navigate(string route)
    signal notify(string message)

    contentWidth: width
    contentHeight: contentColumn.implicitHeight + 38
    clip: true
    boundsBehavior: Flickable.StopAtBounds

    readonly property var snapshot: adapter.snapshot
    readonly property var environment: snapshot.environment && typeof snapshot.environment === "object"
                                        ? snapshot.environment : null
    readonly property var profiles: launcherState.profiles
    readonly property var settings: snapshot.settings && typeof snapshot.settings === "object"
                                    ? snapshot.settings : ({})
    readonly property var launch: snapshot.launch && typeof snapshot.launch === "object"
                                  ? snapshot.launch : ({})
    readonly property var plugins: launcherState.plugins
    readonly property var versions: launcherState.versions
    readonly property var componentPages: snapshot.componentPages && typeof snapshot.componentPages === "object"
                                           ? snapshot.componentPages : ({})
    readonly property bool hasProgress: Object.keys(adapter.progress).length > 0
    readonly property bool transitioning: adapter.launchState === "Starting" || adapter.launchState === "Stopping"
    readonly property bool startDisabled: !adapter.running
                                         && (transitioning || adapter.taskBusy || snapshot.switchingEnvironment === true)
    readonly property bool canvasDestination: String(settings.launchDestination || "canvas") !== "browser"
    readonly property string comfyVersion: {
        for (let index = 0; index < versions.length; ++index) {
            if (versions[index] && versions[index].isCurrent)
                return String(versions[index].name || versions[index].shortHash || "")
        }
        return ""
    }
    readonly property var pythonPage: componentPages.python || null
    readonly property var torchPage: componentPages.torch || null
    readonly property var detection: pythonPage && pythonPage.detection
                                      ? pythonPage.detection
                                      : torchPage && torchPage.detection ? torchPage.detection : null
    readonly property string pythonVersion: detection ? String(detection.pythonVersion || "") : ""
    readonly property string torchVersion: detection ? String(detection.torchVersion || "") : ""
    readonly property int enabledPluginCount: {
        if (launch.disableCustomNodes === true) return 0
        let count = 0
        for (let index = 0; index < plugins.length; ++index)
            if (plugins[index] && plugins[index].enabled) count += 1
        return count
    }
    readonly property string serviceText: {
        if (adapter.launchState === "Starting") return "启动中"
        if (adapter.launchState === "Stopping") return "停止中"
        if (adapter.running) return "运行中"
        if (snapshot.switchingEnvironment === true) return "切换中"
        return environment ? "环境就绪" : "待配置"
    }
    readonly property string actionText: {
        if (transitioning) return serviceText
        if (adapter.running) return "停止运行"
        return environment ? "一键启动" : "配置环境"
    }
    readonly property string deviceStyleKey: "chuangjie.deviceStatus.style"
    readonly property var deviceLocalStore: adapter.localStore
    readonly property var deviceStyles: [
        { "key": "minimal", "label": "极简四列" },
        { "key": "precision", "label": "精密标尺" },
        { "key": "bars", "label": "经典柱状" },
        { "key": "rings", "label": "柔光环盘" },
        { "key": "energy", "label": "能量刻度" }
    ]
    readonly property var deviceMetrics: {
        const status = deviceStatus && typeof deviceStatus === "object" ? deviceStatus : null
        const memory = status && status.memory && typeof status.memory === "object" ? status.memory : null
        const gpu = status && status.gpu && typeof status.gpu === "object" ? status.gpu : null
        const memoryPercent = devicePercent(memory ? memory.usedMiB : null, memory ? memory.totalMiB : null)
        const utilization = deviceNumber(gpu ? gpu.utilization : null)
        const vramPercent = devicePercent(gpu ? gpu.usedMiB : null, gpu ? gpu.totalMiB : null)
        const temperature = deviceNumber(gpu ? gpu.temperature : null)
        const temperatureScale = deviceStyle === "rings" ? 205 : 200
        return [
            {
                "label": "内存", "tone": "memory", "value": memoryPercent,
                "fill": memoryPercent === null ? 0 : memoryPercent,
                "detail": deviceGiB(memory ? memory.usedMiB : null),
                "state": memoryPercent === null ? "无数据" : memoryPercent >= 85 ? "偏高" : "平稳"
            },
            {
                "label": "GPU", "tone": "gpu", "value": utilization,
                "fill": utilization === null ? 0 : Math.max(0, Math.min(100, utilization)),
                "detail": utilization === null ? "—" : utilization > 0 ? "运行" : "待机",
                "state": utilization === null ? "无数据" : utilization >= 85 ? "偏高" : "平稳"
            },
            {
                "label": "显存", "tone": "vram", "value": vramPercent,
                "fill": vramPercent === null ? 0 : vramPercent,
                "detail": deviceGiB(gpu ? gpu.usedMiB : null),
                "state": vramPercent === null ? "无数据" : vramPercent >= 85 ? "偏高" : "平稳"
            },
            {
                "label": "温度", "tone": "temperature", "value": temperature,
                "fill": temperature === null ? 0
                        : Math.max(0, Math.min(100, temperature * 100 / temperatureScale)),
                "detail": temperature === null ? "—" : temperature >= 85 ? "偏高" : "正常",
                "state": temperature === null ? "无数据" : temperature >= 85 ? "偏高" : theme.isGold ? "平稳" : "正常"
            }
        ]
    }
    readonly property string deviceGpuName: {
        const gpu = deviceStatus && deviceStatus.gpu && typeof deviceStatus.gpu === "object"
                    ? deviceStatus.gpu : null
        if (gpu && String(gpu.name || "").length > 0)
            return String(gpu.name).replace(/^NVIDIA GeForce\s+/i, "")
        return deviceStatus !== null ? "GPU 数据不可用" : "正在读取设备…"
    }
    readonly property string deviceVramAmount: {
        const gpu = deviceStatus && deviceStatus.gpu && typeof deviceStatus.gpu === "object"
                    ? deviceStatus.gpu : null
        if (!gpu || deviceNumber(gpu.usedMiB) === null || deviceNumber(gpu.totalMiB) === null)
            return "—"
        return (gpu.usedMiB / 1024).toFixed(1) + " / " + deviceGiB(gpu.totalMiB)
    }

    property bool profileMenuOpen: false
    property bool deviceStyleMenuOpen: false
    property string fileDropCommand: ""
    property var fileDropPayload: ({})
    property bool fileDragActive: false
    property string deviceStyle: "rings"
    property var deviceStatus: null

    Component.onCompleted: {
        loadDeviceStyle()
        refreshDeviceStatus()
    }
    onActiveChanged: {
        if (active) refreshDeviceStatus()
    }

    function deviceNumber(value) {
        if (value === null || value === undefined || value === "") return null
        const number = Number(value)
        return Number.isFinite(number) ? number : null
    }

    function devicePercent(usedValue, totalValue) {
        const used = deviceNumber(usedValue)
        const total = deviceNumber(totalValue)
        if (used === null || total === null || total <= 0) return null
        return Math.max(0, Math.min(100, used * 100 / total))
    }

    function deviceGiB(mibValue) {
        const mib = deviceNumber(mibValue)
        return mib === null ? "—" : (mib / 1024).toFixed(1) + " GiB"
    }

    function deviceMetricTone(tone) {
        if (tone === "memory") return page.theme.highlight
        if (tone === "vram") return Qt.tint(theme.accent, Qt.alpha(theme.shade, theme.isGold ? 0.35 : 0.65))
        if (tone === "temperature") return Qt.tint(theme.highlight, Qt.alpha(theme.shade, 0.66))
        return page.theme.accent
    }

    function loadDeviceStyle() {
        const allowed = ["minimal", "precision", "bars", "rings", "energy"]
        let saved = null
        try {
            if (deviceLocalStore) saved = deviceLocalStore.read(deviceStyleKey)
        } catch (error) {
            saved = null
        }
        const candidate = saved === null || saved === undefined ? "" : String(saved)
        deviceStyle = allowed.indexOf(candidate) >= 0 ? candidate : "rings"
    }

    function setDeviceStyle(style) {
        const allowed = ["minimal", "precision", "bars", "rings", "energy"]
        if (allowed.indexOf(style) < 0) return
        deviceStyle = style
        deviceStyleMenuOpen = false
        try {
            if (deviceLocalStore && !deviceLocalStore.write(deviceStyleKey, style))
                page.notify("设备状态样式未能保存，本次会话仍然生效。")
        } catch (error) {
            page.notify("设备状态样式未能保存，本次会话仍然生效。")
        }
    }

    function refreshDeviceStatus() {
        if (!page.active) return
        page.adapter.sendCommand("device.status", {})
    }

    function configureFileDrop(command, payload) {
        if (command !== "models.move" && command !== "tela.importAsset") return false
        const actionPayload = Object.assign({}, payload || ({}))
        if (actionPayload.profileId === undefined)
            actionPayload.profileId = page.adapter.currentProfileId
        fileDropCommand = command
        fileDropPayload = actionPayload
        return true
    }

    function clearFileDropAction() {
        fileDropCommand = ""
        fileDropPayload = ({})
    }

    function cancelActiveProgress() {
        const payload = { "profileId": page.adapter.currentProfileId }
        if (page.adapter.progress.operation)
            payload.operation = page.adapter.progress.operation
        page.adapter.sendCommand("progress.cancel", payload)
    }

    function launchAction() {
        if (adapter.running) {
            adapter.sendCommand("launcher.stop", { "profileId": adapter.currentProfileId })
            return
        }
        if (environment)
            adapter.sendCommand("launcher.start", { "profileId": adapter.currentProfileId })
        else
            navigate("environment")
    }

    function openAfterLaunch() {
        if (canvasDestination)
            navigate("canvas")
        else
            adapter.sendCommand("launcher.openComfy")
    }

    function chooseDestination(key) {
        adapter.sendCommand("settings.setValue", {
            "scope": "app", "name": "launchDestination", "value": key
        })
    }

    function selectProfile(id) {
        profileMenuOpen = false
        if (id !== adapter.currentProfileId)
            adapter.sendCommand("environment.select", { "id": id })
    }

    Timer {
        id: deviceStatusTimer
        interval: 4000
        repeat: true
        running: page.active
        onTriggered: page.refreshDeviceStatus()
    }

    Connections {
        target: page.adapter
        function onEventReceived(event) {
            if (!page.active || !event || String(event.type || "") !== "deviceStatus")
                return
            const status = event.status
            page.deviceStatus = status && typeof status === "object" ? status : null
        }
    }

    component GlassSheen: Rectangle {
        id: sheen
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.0; color: "#e6fffbed" }
            GradientStop { position: 0.06; color: "#54fff8e6" }
            GradientStop { position: 0.38; color: "#06ffffff" }
            GradientStop { position: 0.56; color: "#00ffffff" }
            GradientStop { position: 0.84; color: "#1891570e" }
            GradientStop { position: 0.96; color: "#35ffdf99" }
            GradientStop { position: 1.0; color: "#99fff5d6" }
        }
        Rectangle {
            anchors.fill: parent
            radius: sheen.radius
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: "#70fffbe9" }
                GradientStop { position: 0.055; color: "#17ffffff" }
                GradientStop { position: 0.28; color: "#00ffffff" }
                GradientStop { position: 0.93; color: "#00ffffff" }
                GradientStop { position: 1.0; color: "#63fff8e6" }
            }
        }
        Behavior on opacity { NumberAnimation { duration: 140 } }
    }

    component FolderIcon: Canvas {
        required property Theme theme
        required property string folder
        property real opening: 0
        width: 48
        height: 36
        antialiasing: true
        Behavior on opening { NumberAnimation { duration: 300; easing.type: Easing.OutCubic } }
        onOpeningChanged: requestPaint()
        onVisibleChanged: if (visible) requestPaint()

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            ctx.fillStyle = String(theme.shade)
            ctx.beginPath()
            ctx.roundedRect(1, 1, 18, 13, 5, 5)
            ctx.fill()
            ctx.beginPath()
            ctx.roundedRect(1, 5, 40, 30, 5, 5)
            ctx.fill()

            // Hinge the front at the bottom edge, revealing the sheet as it opens.
            ctx.fillStyle = String(theme.highlight)
            ctx.beginPath()
            ctx.roundedRect(4, 7, 34, 22, 3, 3)
            ctx.fill()
            const tilt = (5 + 8 * opening) * Math.PI / 180
            ctx.setTransform(1, 0, -Math.tan(tilt), 1 - 0.1 * opening, 2, 35)
            const front = ctx.createLinearGradient(2, -27, 35, 0)
            front.addColorStop(0, String(theme.highlight))
            front.addColorStop(0.54, String(theme.accent))
            front.addColorStop(1, String(Qt.tint(theme.accent, Qt.alpha(theme.shade, 0.65))))
            ctx.fillStyle = front
            ctx.beginPath()
            ctx.roundedRect(0, -27, 40, 27, 5, 5)
            ctx.fill()
            const rim = ctx.createLinearGradient(0, -27, 0, 0)
            rim.addColorStop(0, "rgba(255,255,255,0.90)")
            rim.addColorStop(0.55, "rgba(255,255,255,0.08)")
            rim.addColorStop(1, "rgba(255,240,190,0.62)")
            ctx.strokeStyle = rim
            ctx.stroke()

            ctx.resetTransform()
            ctx.translate(23 + 2 * opening, 21.5 + 1.5 * opening)
            ctx.strokeStyle = String(Qt.tint(theme.accentText, Qt.alpha(theme.accent, 0.36)))
            ctx.lineWidth = 1.6
            ctx.lineJoin = "round"
            ctx.lineCap = "round"
            const directional = folder === "input" || folder === "output"
            ctx.beginPath()
            ctx.moveTo(-7, directional ? -2 : 4)
            ctx.lineTo(-7, -4)
            ctx.quadraticCurveTo(-7, -6, -5, -6)
            ctx.lineTo(-2, -6)
            ctx.lineTo(0, -4)
            ctx.lineTo(5, -4)
            ctx.quadraticCurveTo(7, -4, 7, -2)
            ctx.lineTo(7, 4)
            ctx.quadraticCurveTo(7, 6, 5, 6)
            ctx.lineTo(-5, 6)
            ctx.quadraticCurveTo(-7, 6, -7, 4)
            if (folder === "custom_nodes") {
                ctx.moveTo(0, -1.5)
                ctx.lineTo(0, 3.5)
                ctx.moveTo(-2.5, 1)
                ctx.lineTo(2.5, 1)
            } else if (directional) {
                const tip = folder === "input" ? 1 : -8
                const base = folder === "input" ? -2 : -5
                ctx.moveTo(-8, 1)
                ctx.lineTo(1, 1)
                ctx.moveTo(base, -2)
                ctx.lineTo(tip, 1)
                ctx.lineTo(base, 4)
            }
            ctx.stroke()
        }
    }

    ColumnLayout {
        id: contentColumn
        width: Math.min(page.width, 1790)
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: 4
        spacing: 16

        Rectangle {
            id: launchScene
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            Layout.preferredHeight: {
                const sceneHeight = Math.min(410, page.height * 0.49)
                if (!page.theme.isGold) return Math.max(248, sceneHeight)
                // Leave room for both status cards and the complete row of folders.
                const available = page.height - devicePanel.panelHeight - folderSection.implicitHeight
                                  - contentColumn.spacing * 2 - 14
                return Math.max(212, Math.min(sceneHeight, available))
            }
            radius: 19
            color: page.theme.window
            border.color: page.theme.borderStrong
            border.width: 1
            clip: true

            Image {
                anchors.fill: parent
                anchors.margins: -8
                source: page.theme.scenerySource
                sourceSize.width: Math.max(1280, page.width)
                sourceSize.height: 720
                fillMode: Image.PreserveAspectCrop
                horizontalAlignment: Image.AlignRight
                verticalAlignment: Image.AlignVCenter
                opacity: 0.92
            }
            Rectangle {
                anchors.fill: parent
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop {
                        position: 0.0
                        color: page.theme.window
                    }
                    GradientStop {
                        position: 0.52
                        color: "#00000000"
                    }
                }
            }

            ColumnLayout {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: Math.max(30, Math.min(72, page.width * 0.044))
                anchors.rightMargin: 28
                spacing: 0

                RowLayout {
                    spacing: 16
                    Text {
                        text: "ComfyUI"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: Math.max(48, Math.min(82, page.height * 0.085))
                        font.weight: Font.DemiBold
                    }
                    Rectangle {
                        visible: page.comfyVersion.length > 0
                        Layout.alignment: Qt.AlignVCenter
                        Layout.topMargin: 16
                        Layout.preferredHeight: 28
                        Layout.preferredWidth: comfyVersionText.implicitWidth + 20
                        radius: 7
                        color: page.theme.accentSoft
                        border.color: page.theme.borderStrong
                        border.width: 1
                        Text {
                            id: comfyVersionText
                            anchors.centerIn: parent
                            text: page.comfyVersion
                            color: page.theme.accent
                            font.family: "Cascadia Mono"
                            font.pixelSize: 12
                        }
                    }
                }

                RowLayout {
                    Layout.topMargin: 12
                    Layout.bottomMargin: 22
                    spacing: 14

                    Row {
                        spacing: 9
                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 8
                            height: 8
                            radius: 4
                            color: page.environment && !page.transitioning
                                   ? page.theme.success : page.theme.accent
                        }
                        Text {
                            text: page.serviceText
                            color: page.theme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 14
                        }
                    }
                    Rectangle {
                        Layout.preferredWidth: 1
                        Layout.preferredHeight: 18
                        color: page.theme.borderStrong
                    }
                    Rectangle {
                        id: profileSelector
                        Layout.preferredHeight: 30
                        Layout.preferredWidth: Math.min(320, profileText.implicitWidth + 34)
                        radius: 8
                        color: profileMouse.containsMouse ? page.theme.hover : "transparent"
                        border.color: page.profileMenuOpen ? page.theme.accent : page.theme.border
                        border.width: 1
                        enabled: page.profiles.length > 0 && !page.adapter.running && !page.adapter.taskBusy
                                 && !page.transitioning && page.snapshot.switchingEnvironment !== true

                        Row {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.leftMargin: 10
                            spacing: 7
                            Text {
                                id: profileText
                                text: page.environment && page.environment.name
                                      ? String(page.environment.name) : "尚未配置运行环境"
                                textFormat: Text.PlainText
                                color: page.environment ? page.theme.text : page.theme.textMuted
                                font.family: "Segoe UI"
                                font.pixelSize: 13
                                elide: Text.ElideRight
                                width: Math.min(implicitWidth, 260)
                            }
                            Text {
                                text: page.profileMenuOpen ? "⌃" : "⌄"
                                color: page.theme.textMuted
                                font.family: "Segoe UI Symbol"
                                font.pixelSize: 12
                            }
                        }
                        MouseArea {
                            id: profileMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            enabled: page.profiles.length > 0 && !page.adapter.running && !page.adapter.taskBusy
                                     && !page.transitioning && page.snapshot.switchingEnvironment !== true
                            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onClicked: page.profileMenuOpen = !page.profileMenuOpen
                        }
                    }
                }


                RowLayout {
                    spacing: 12

                    Button {
                        id: startButton
                        objectName: "startButton"
                        readonly property bool glass: page.theme.isGold && !page.adapter.running
                        Layout.preferredWidth: Math.max(168, Math.min(210, page.width * 0.165))
                        Layout.preferredHeight: Math.max(46, Math.min(58, page.height * 0.059))
                        enabled: !page.startDisabled
                        opacity: enabled ? 1 : 0.48
                        text: page.actionText
                        onClicked: page.launchAction()
                        padding: 0
                        background: Rectangle {
                            radius: startButton.glass ? height / 2 : 12
                            color: page.adapter.running ? page.theme.danger : page.theme.accent
                            border.color: startButton.visualFocus || startButton.hovered
                                          ? page.theme.highlight : "transparent"
                            border.width: startButton.visualFocus ? 2 : (startButton.hovered ? 1 : 0)
                            GlassSheen {
                                visible: startButton.glass
                                radius: height / 2
                                opacity: startButton.down ? 0.24 : startButton.hovered ? 1 : 0.74
                            }
                        }

                        contentItem: Item {
                            Row {
                                x: page.theme.isGold ? Math.round((parent.width - width) / 2) : 0
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 10
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: page.transitioning ? "◌" : page.adapter.running ? "■" : "▶"
                                    color: page.adapter.running ? "#ffffff" : page.theme.accentText
                                    font.family: "Segoe UI Symbol"
                                    font.pixelSize: 17
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: page.actionText
                                    color: page.adapter.running ? "#ffffff" : page.theme.accentText
                                    font.family: "Segoe UI"
                                    font.pixelSize: 17
                                    font.weight: Font.Bold
                                }
                            }
                        }
                    }

                    Rectangle {
                        visible: page.adapter.launchState === "Starting"
                        Layout.preferredHeight: 44
                        Layout.preferredWidth: stopStartRow.implicitWidth + 34
                        radius: 11
                        color: page.theme.surface
                        border.color: page.theme.border
                        border.width: 1
                        Row {
                            id: stopStartRow
                            anchors.centerIn: parent
                            spacing: 7
                            Text {
                                text: "■"
                                color: page.theme.textMuted
                                font.family: "Segoe UI Symbol"
                                font.pixelSize: 13
                            }
                            Text {
                                text: "取消启动"
                                color: page.theme.text
                                font.family: "Segoe UI"
                                font.pixelSize: 14
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: page.adapter.sendCommand("launcher.stop", {
                                "profileId": page.adapter.currentProfileId
                            })
                        }
                    }

                    Rectangle {
                        visible: page.adapter.launchState !== "Starting" && page.adapter.running
                        Layout.preferredHeight: 44
                        Layout.preferredWidth: openRow.implicitWidth + 38
                        radius: 11
                        color: page.theme.surface
                        border.color: page.theme.border
                        border.width: 1
                        Row {
                            id: openRow
                            anchors.centerIn: parent
                            spacing: 7
                            Text {
                                text: page.canvasDestination ? "进入画布" : "打开浏览器"
                                color: page.theme.text
                                font.family: "Segoe UI"
                                font.pixelSize: 14
                            }
                            Text {
                                text: "↗"
                                color: page.theme.textMuted
                                font.family: "Segoe UI Symbol"
                                font.pixelSize: 15
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: page.openAfterLaunch()
                        }
                    }

                    Rectangle {
                        visible: page.adapter.launchState !== "Starting" && !page.adapter.running
                        Layout.preferredHeight: 44
                        Layout.preferredWidth: 214
                        radius: 12
                        color: page.theme.surface
                        border.color: page.theme.border
                        border.width: 1

                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: 4
                            spacing: 2
                            Repeater {
                                model: [
                                    { "key": "canvas", "label": "画布", "glyph": "◫" },
                                    { "key": "browser", "label": "浏览器", "glyph": "◎" }
                                ]
                                delegate: Rectangle {
                                    id: destinationItem
                                    required property var modelData
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    radius: 8
                                    color: page.canvasDestination === (modelData.key === "canvas")
                                           ? page.theme.accentSoft : "transparent"
                                    Row {
                                        anchors.centerIn: parent
                                        spacing: 6
                                        Text {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: destinationItem.modelData.glyph
                                            color: page.canvasDestination === (destinationItem.modelData.key === "canvas")
                                                   ? page.theme.accent : page.theme.textMuted
                                            font.family: "Segoe UI Symbol"
                                            font.pixelSize: 14
                                        }
                                        Text {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: destinationItem.modelData.label
                                            color: page.canvasDestination === (destinationItem.modelData.key === "canvas")
                                                   ? page.theme.accent : page.theme.textMuted
                                            font.family: "Segoe UI"
                                            font.pixelSize: 13
                                        }
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        enabled: !!page.environment && !page.transitioning
                                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                        onClicked: page.chooseDestination(destinationItem.modelData.key)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            spacing: 16

            Rectangle {
                id: devicePanel
                objectName: "deviceStatusPanel"
                readonly property bool gold: page.theme.isGold
                readonly property color track: gold ? Qt.tint(page.theme.surface, Qt.alpha(page.theme.text, 0.12))
                                                    : page.theme.border
                readonly property int sideInset: gold ? Math.max(19, Math.min(32, (contentColumn.width - 44) * 0.022)) : 18
                readonly property int verticalInset: !gold ? 18 : Window.height <= 800 ? 15 : Math.min(28, Window.height * 0.025)
                readonly property int headerGap: gold ? Math.max(14, Math.min(30, Window.height * 0.028)) : 8
                readonly property int labelGap: gold ? Math.max(8, Math.min(16, Window.height * 0.012)) : 6
                readonly property int dialSize: Math.min(Window.height * 0.128, 144)
                readonly property int panelHeight: gold ? verticalInset * 2 + 26 + headerGap + dialSize + labelGap + 42 : 206
                Layout.fillWidth: true
                Layout.preferredWidth: gold && contentColumn.width - 44 <= 875 ? 122 : 142
                Layout.preferredHeight: panelHeight
                radius: 16
                color: page.theme.surface
                border.color: page.theme.border
                border.width: 1
                clip: true

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: devicePanel.sideInset
                    anchors.rightMargin: devicePanel.sideInset
                    anchors.topMargin: devicePanel.verticalInset
                    anchors.bottomMargin: devicePanel.verticalInset
                    spacing: devicePanel.headerGap

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: devicePanel.gold ? 26 : 24
                        spacing: devicePanel.gold ? 10 : 8

                        Canvas {
                            visible: devicePanel.gold
                            Layout.preferredWidth: 19
                            Layout.preferredHeight: 19
                            antialiasing: true
                            onVisibleChanged: if (visible) requestPaint()
                            onPaint: {
                                const ctx = getContext("2d")
                                ctx.reset()
                                ctx.strokeStyle = String(page.theme.accent)
                                ctx.lineWidth = 1.7
                                ctx.lineCap = "round"
                                ctx.lineJoin = "round"
                                ctx.beginPath()
                                ctx.moveTo(1.5, 9.5)
                                ctx.lineTo(5.2, 9.5)
                                ctx.lineTo(8.1, 2)
                                ctx.lineTo(11.6, 17)
                                ctx.lineTo(14.1, 9.5)
                                ctx.lineTo(17.5, 9.5)
                                ctx.stroke()
                            }
                        }
                        Text {
                            visible: !devicePanel.gold
                            text: "∿"
                            color: page.theme.accent
                            font.family: "Segoe UI Symbol"
                            font.pixelSize: 21
                            font.weight: Font.DemiBold
                        }
                        Text {
                            text: "设备状态"
                            color: page.theme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 17
                            font.weight: Font.DemiBold
                        }
                        Item { Layout.fillWidth: true }
                        Text {
                            Layout.maximumWidth: Math.max(80, devicePanel.width * 0.38)
                            text: page.deviceGpuName
                            color: page.theme.textMuted
                            font.family: "Segoe UI"
                            font.pixelSize: devicePanel.gold ? 13 : 12
                            elide: Text.ElideRight
                            horizontalAlignment: Text.AlignRight
                        }
                        Rectangle {
                            id: deviceStyleButton
                            objectName: "deviceStyleButton"
                            activeFocusOnTab: devicePanel.gold
                            Accessible.role: Accessible.Button
                            Accessible.name: "设备状态样式"
                            Accessible.onPressAction: page.deviceStyleMenuOpen = !page.deviceStyleMenuOpen
                            Keys.onReturnPressed: page.deviceStyleMenuOpen = !page.deviceStyleMenuOpen
                            Keys.onSpacePressed: page.deviceStyleMenuOpen = !page.deviceStyleMenuOpen
                            readonly property color stroke: devicePanel.gold && (deviceStyleMouse.containsMouse || page.deviceStyleMenuOpen)
                                                            ? page.theme.accent : page.theme.textMuted
                            Layout.preferredWidth: devicePanel.gold ? 26 : 28
                            Layout.preferredHeight: 26
                            radius: 6
                            color: deviceStyleMouse.containsMouse || page.deviceStyleMenuOpen || activeFocus
                                   ? page.theme.hover : "transparent"

                            Column {
                                anchors.centerIn: parent
                                spacing: 3
                                Repeater {
                                    model: [0, 1, 2]
                                    delegate: Item {
                                        id: menuDot
                                        required property int modelData
                                        width: 14
                                        height: 2
                                        Rectangle {
                                            anchors.fill: parent
                                            radius: 1
                                            color: deviceStyleButton.stroke
                                        }
                                        Rectangle {
                                            x: devicePanel.gold ? (menuDot.modelData === 1 ? 8 : 2)
                                                                : menuDot.modelData === 0 ? 3 : menuDot.modelData === 1 ? 9 : 6
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: devicePanel.gold ? 5 : 4
                                            height: width
                                            radius: width / 2
                                            color: devicePanel.gold ? page.theme.surface : page.theme.accent
                                            border.width: devicePanel.gold ? 1 : 0
                                            border.color: deviceStyleButton.stroke
                                        }
                                    }
                                }
                            }
                            MouseArea {
                                id: deviceStyleMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: page.deviceStyleMenuOpen = !page.deviceStyleMenuOpen
                            }
                        }
                    }

                    Item {
                        id: metricArea
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        Connections {
                            target: page
                            function onDeviceStyleChanged() {
                                if (devicePanel.gold && metricArea.visible) revealMetrics.restart()
                            }
                        }
                        ParallelAnimation {
                            id: revealMetrics
                            NumberAnimation { target: metricArea; property: "opacity"; from: 0; to: 1; duration: 300; easing.type: Easing.OutCubic }
                            NumberAnimation { target: metricOffset; property: "y"; from: 6; to: 0; duration: 300; easing.type: Easing.OutCubic }
                        }
                        transform: Translate { id: metricOffset }

                        Row {
                            id: ringRow
                            anchors.fill: parent
                            visible: page.deviceStyle === "rings"
                            spacing: devicePanel.gold ? width * (width <= 370 ? 0.014 : 0.02) : 8

                            Repeater {
                                model: page.deviceMetrics.length
                                delegate: Item {
                                    id: ringMetric
                                    required property int index
                                    readonly property var modelData: page.deviceMetrics[index]
                                    readonly property real ringSize: devicePanel.gold
                                        ? Math.min(width, devicePanel.dialSize, height - devicePanel.labelGap - 41)
                                        : Math.min(width - 4, height - 46, 98)
                                    width: (ringRow.width - ringRow.spacing * 3) / 4
                                    height: parent.height

                                    Canvas {
                                        id: metricRing
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        y: devicePanel.gold ? Math.max(0, (parent.height - height - devicePanel.labelGap - 41) / 2) : 0
                                        width: ringMetric.ringSize
                                        height: width
                                        antialiasing: devicePanel.gold
                                        property real fill: Math.max(0, Math.min(100, Number(ringMetric.modelData.fill || 0)))
                                        property color tone: page.deviceMetricTone(ringMetric.modelData.tone)
                                        Behavior on fill {
                                            enabled: devicePanel.gold && metricRing.visible
                                            NumberAnimation { duration: 430; easing.type: Easing.OutCubic }
                                        }
                                        onFillChanged: requestPaint()
                                        onToneChanged: requestPaint()
                                        onWidthChanged: requestPaint()
                                        onPaint: {
                                            const ctx = getContext("2d")
                                            ctx.clearRect(0, 0, width, height)
                                            if (width <= 0 || height <= 0) return
                                            const center = width / 2
                                            const gold = devicePanel.gold
                                            const unit = width / 220
                                            const tickCount = gold ? 64 : 36
                                            const outerRadius = gold ? 106.5 * unit : width * 0.46
                                            const innerRadius = outerRadius - (gold ? 5 * unit : 3)
                                            ctx.save()
                                            ctx.strokeStyle = String(page.theme.textMuted)
                                            ctx.globalAlpha = gold ? 0.45 : 0.48
                                            ctx.lineWidth = gold ? 2 * unit : Math.max(1.2, width * 0.018)
                                            if (gold) ctx.lineCap = "butt"
                                            for (let tick = 0; tick < tickCount; ++tick) {
                                                const angle = tick * Math.PI * 2 / tickCount - Math.PI / 2
                                                ctx.beginPath()
                                                ctx.moveTo(center + Math.cos(angle) * outerRadius,
                                                           center + Math.sin(angle) * outerRadius)
                                                ctx.lineTo(center + Math.cos(angle) * innerRadius,
                                                           center + Math.sin(angle) * innerRadius)
                                                ctx.stroke()
                                            }
                                            ctx.restore()
                                            const radius = gold ? 86 * unit : width * 0.36
                                            ctx.beginPath()
                                            ctx.arc(center, center, radius, 0, Math.PI * 2)
                                            ctx.strokeStyle = String(gold ? devicePanel.track : page.theme.borderStrong)
                                            ctx.globalAlpha = gold ? 1 : 0.42
                                            ctx.lineWidth = gold ? 12 * unit : Math.max(5, width * 0.085)
                                            ctx.lineCap = "round"
                                            ctx.stroke()
                                            if (fill > 0) {
                                                ctx.beginPath()
                                                ctx.arc(center, center, radius, -Math.PI / 2,
                                                        -Math.PI / 2 + Math.PI * 2 * fill / 100)
                                                ctx.strokeStyle = String(metricRing.tone)
                                                if (gold) {
                                                    ctx.save()
                                                    ctx.globalAlpha = 0.09
                                                    ctx.lineWidth = 24 * unit
                                                    ctx.stroke()
                                                    ctx.globalAlpha = 0.16
                                                    ctx.lineWidth = 17 * unit
                                                    ctx.stroke()
                                                    ctx.restore()
                                                }
                                                ctx.globalAlpha = 1
                                                ctx.stroke()
                                            }
                                        }
                                    }

                                    Row {
                                        anchors.centerIn: metricRing
                                        spacing: 1
                                        Text {
                                            id: ringValue
                                            text: ringMetric.modelData.value === null
                                                  ? "—" : String(Math.round(Number(ringMetric.modelData.value)))
                                            color: page.theme.text
                                            font.family: "Segoe UI"
                                            font.pixelSize: devicePanel.gold ? Math.max(15, Math.min(36, metricArea.width * 0.047, Window.height * 0.033))
                                                                             : Math.max(16, Math.min(25, metricRing.width * 0.25))
                                            font.weight: Font.Bold
                                        }
                                        Text {
                                            visible: ringMetric.modelData.value !== null
                                            anchors.baseline: devicePanel.gold ? ringValue.baseline : parent.bottom
                                            text: ringMetric.modelData.tone === "temperature" ? "°C" : "%"
                                            color: page.theme.textMuted
                                            font.family: "Segoe UI"
                                            font.pixelSize: devicePanel.gold ? ringValue.font.pixelSize * 0.52 : Math.max(9, Math.min(12, metricRing.width * 0.12))
                                            font.weight: Font.DemiBold
                                        }
                                    }
                                    Column {
                                        anchors.top: metricRing.bottom
                                        anchors.topMargin: devicePanel.labelGap
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        spacing: devicePanel.gold ? 4 : 2
                                        Text {
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            text: ringMetric.modelData.label
                                            color: page.theme.text
                                            font.family: "Segoe UI"
                                            font.pixelSize: 14
                                            font.weight: Font.Medium
                                        }
                                        Text {
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            text: ringMetric.modelData.detail
                                            color: page.theme.textMuted
                                            font.family: "Segoe UI"
                                            font.pixelSize: 12
                                        }
                                    }
                                }
                            }
                        }

                        Row {
                            anchors.fill: parent
                            visible: page.deviceStyle === "minimal"
                            spacing: 0

                            Repeater {
                                model: page.deviceMetrics.length
                                delegate: Item {
                                    id: minimalMetric
                                    required property int index
                                    readonly property var modelData: page.deviceMetrics[index]
                                    width: parent.width / 4
                                    height: parent.height

                                    Rectangle {
                                        visible: !devicePanel.gold && minimalMetric.x > 0
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.bottom: parent.bottom
                                        width: 1
                                        color: page.theme.border
                                    }
                                    Canvas {
                                        visible: devicePanel.gold && minimalMetric.index > 0
                                        width: 1
                                        height: parent.height
                                        onVisibleChanged: if (visible) requestPaint()
                                        onPaint: {
                                            const ctx = getContext("2d")
                                            ctx.reset()
                                            ctx.fillStyle = String(page.theme.border)
                                            for (let y = 0; y < height; y += 6)
                                                ctx.fillRect(0, y, 1, 3)
                                        }
                                    }
                                    Column {
                                        anchors.fill: parent
                                        anchors.leftMargin: devicePanel.gold ? metricArea.width * 0.02 : 10
                                        anchors.rightMargin: anchors.leftMargin
                                        anchors.topMargin: devicePanel.gold ? Math.min(minimalMetric.height * 0.08, metricArea.width * 0.02) : 3
                                        anchors.bottomMargin: anchors.topMargin
                                        spacing: devicePanel.gold ? Math.max(0, (height - minimalLabel.height - minimalReading.height
                                                                               - minimalState.height - minimalTrack.height) / 3) : 5
                                        Text {
                                            id: minimalLabel
                                            text: minimalMetric.modelData.label
                                            color: devicePanel.gold ? page.theme.text : page.theme.textMuted
                                            font.family: "Segoe UI"
                                            font.pixelSize: devicePanel.gold ? 14 : 13
                                        }
                                        Row {
                                            id: minimalReading
                                            spacing: 2
                                            Text {
                                                id: minimalValue
                                                text: minimalMetric.modelData.value === null
                                                      ? "—" : String(Math.round(Number(minimalMetric.modelData.value)))
                                                color: page.theme.text
                                                font.family: "Segoe UI"
                                                font.pixelSize: devicePanel.gold ? Math.max(20, Math.min(42, metricArea.width * 0.06,
                                                                                                    minimalMetric.height * 0.27)) : 32
                                                font.weight: Font.Bold
                                            }
                                            Text {
                                                visible: minimalMetric.modelData.value !== null
                                                anchors.baseline: devicePanel.gold ? minimalValue.baseline : parent.bottom
                                                text: minimalMetric.modelData.tone === "temperature" ? (devicePanel.gold ? "°" : "°C") : "%"
                                                color: page.theme.textMuted
                                                font.family: "Segoe UI"
                                                font.pixelSize: devicePanel.gold ? minimalValue.font.pixelSize * 0.52 : 12
                                                font.weight: Font.DemiBold
                                            }
                                        }
                                        Item { visible: !devicePanel.gold; width: 1; height: Math.max(2, parent.height - 76) }
                                        Text {
                                            id: minimalState
                                            text: minimalMetric.modelData.state
                                            color: page.theme.textMuted
                                            font.family: "Segoe UI"
                                            font.pixelSize: devicePanel.gold ? Math.max(10, Math.min(14, metricArea.width * 0.027)) : 12
                                        }
                                        Rectangle {
                                            id: minimalTrack
                                            width: parent.width
                                            height: devicePanel.gold ? Math.max(4, Math.min(11, metricArea.width * 0.0125)) : 7
                                            radius: devicePanel.gold ? height / 2 : 4
                                            color: devicePanel.track
                                            Rectangle {
                                                width: parent.width * Math.max(0, Math.min(100,
                                                       Number(minimalMetric.modelData.fill || 0))) / 100
                                                height: parent.height
                                                radius: parent.radius
                                                color: page.deviceMetricTone(minimalMetric.modelData.tone)
                                                Behavior on width {
                                                    enabled: devicePanel.gold && minimalMetric.visible
                                                    NumberAnimation { duration: 380; easing.type: Easing.OutCubic }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        Grid {
                            id: precisionGrid
                            anchors.fill: parent
                            visible: page.deviceStyle === "precision"
                            columns: 2
                            columnSpacing: devicePanel.gold ? width * 0.05 : 22
                            rowSpacing: devicePanel.gold ? Math.max(10, Math.min(22, width * 0.018)) : 8

                            Repeater {
                                model: page.deviceMetrics.length
                                delegate: Item {
                                    id: precisionMetric
                                    required property int index
                                    readonly property var modelData: page.deviceMetrics[index]
                                    readonly property color tone: page.deviceMetricTone(modelData.tone)
                                    readonly property int target: Math.round(
                                        Math.max(0, Math.min(100, Number(modelData.fill || 0))) / 100 * 16)
                                    width: (precisionGrid.width - precisionGrid.columnSpacing) / 2
                                    height: (precisionGrid.height - precisionGrid.rowSpacing) / 2

                                    RowLayout {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        height: 20
                                        Text {
                                            text: precisionMetric.modelData.label
                                            color: page.theme.text
                                            font.family: "Segoe UI"
                                            font.pixelSize: devicePanel.gold ? 14 : 13
                                            font.weight: Font.Medium
                                        }
                                        Item { Layout.fillWidth: true }
                                        Text {
                                            text: precisionMetric.modelData.detail
                                            color: page.theme.textMuted
                                            font.family: "Segoe UI"
                                            font.pixelSize: devicePanel.gold ? 12 : 11
                                        }
                                    }

                                    Item {
                                        id: ruler
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.leftMargin: devicePanel.gold ? parent.width * 0.13 : 0
                                        anchors.rightMargin: anchors.leftMargin
                                        anchors.top: parent.top
                                        anchors.topMargin: 24
                                        anchors.bottom: parent.bottom
                                        readonly property real tickWidth: devicePanel.gold ? Math.max(2, Math.min(5, metricArea.width * 0.0053))
                                                                                            : (width - 16) / 17
                                        property real pointerX: {
                                            if (!devicePanel.gold) return precisionMetric.target / 16 * width
                                            if (precisionMetric.modelData.value === null) return width / 2
                                            return tickWidth / 2 + precisionMetric.target / 16 * (width - tickWidth)
                                        }
                                        Behavior on pointerX {
                                            enabled: devicePanel.gold && precisionMetric.visible
                                            NumberAnimation { duration: 380; easing.type: Easing.OutCubic }
                                        }

                                        Row {
                                            id: precisionTicks
                                            anchors.left: parent.left
                                            anchors.right: parent.right
                                            anchors.bottom: parent.bottom
                                            anchors.bottomMargin: 4
                                            height: parent.height - (devicePanel.gold ? 4 : 24)
                                            spacing: devicePanel.gold ? (width - 17 * ruler.tickWidth) / 16 : 1

                                            Repeater {
                                                model: 17
                                                delegate: Rectangle {
                                                    required property int index
                                                    width: ruler.tickWidth
                                                    height: precisionTicks.height
                                                            * (14 + Math.min(index, 16 - index) * 5) / 100
                                                    anchors.bottom: precisionTicks.bottom
                                                    radius: devicePanel.gold ? width / 2 : 2
                                                    color: Math.abs(index - precisionMetric.target) <= 1
                                                           && precisionMetric.modelData.value !== null
                                                           ? precisionMetric.tone : devicePanel.track
                                                }
                                            }
                                        }
                                        Rectangle {
                                            visible: !devicePanel.gold || precisionMetric.modelData.value !== null
                                            x: ruler.pointerX - (devicePanel.gold ? width / 2 : 0)
                                            anchors.top: parent.top
                                            anchors.bottom: parent.bottom
                                            width: devicePanel.gold ? Math.max(1, Math.min(5, metricArea.width * 0.005)) : 1
                                            radius: devicePanel.gold ? width / 2 : 0
                                            color: precisionMetric.modelData.value === null ? page.theme.borderStrong : precisionMetric.tone
                                        }
                                        Rectangle {
                                            x: devicePanel.gold ? ruler.pointerX - width / 2
                                                               : Math.max(0, Math.min(parent.width - width, ruler.pointerX - width / 2))
                                            y: 0
                                            width: precisionReading.implicitWidth + (devicePanel.gold ? precisionReading.font.pixelSize * 1.16 : 12)
                                            height: devicePanel.gold ? precisionReading.implicitHeight + 3 : 21
                                            radius: devicePanel.gold ? height / 2 : 11
                                            color: precisionMetric.modelData.value === null
                                                   ? (devicePanel.gold ? devicePanel.track : page.theme.field) : precisionMetric.tone
                                            Text {
                                                id: precisionReading
                                                anchors.centerIn: parent
                                                text: precisionMetric.modelData.value === null
                                                      ? "—"
                                                      : String(Math.round(Number(precisionMetric.modelData.value)))
                                                        + (precisionMetric.modelData.tone === "temperature" ? (devicePanel.gold ? "°" : "°C") : "%")
                                                color: precisionMetric.modelData.value === null
                                                       ? page.theme.textMuted : page.theme.accentText
                                                font.family: "Segoe UI"
                                                font.pixelSize: devicePanel.gold ? Math.max(9, Math.min(23, metricArea.width * 0.028,
                                                                                                   precisionMetric.height * 0.25)) : 11
                                                font.weight: Font.Bold
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        ColumnLayout {
                            anchors.fill: parent
                            visible: page.deviceStyle === "bars"
                            spacing: devicePanel.gold ? 10 : 5

                            Text {
                                Layout.fillWidth: true
                                text: "显存 " + page.deviceVramAmount
                                color: page.theme.text
                                font.family: "Segoe UI"
                                font.pixelSize: devicePanel.gold ? Math.max(18, Math.min(30, metricArea.width * 0.04)) : 19
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            RowLayout {
                                id: capacityChart
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                spacing: devicePanel.gold ? metricArea.width * 0.015 : 7
                                readonly property var heights: [22, 31, 35, 49, 59, 68, 78, 90, 100]
                                readonly property int litCount: {
                                    const metric = page.deviceMetrics[2]
                                    return metric && metric.value !== null
                                           ? Math.round(Number(metric.value) / 100 * heights.length) : 0
                                }

                                Repeater {
                                    model: capacityChart.heights
                                    delegate: Item {
                                        id: capacityBar
                                        required property int index
                                        required property var modelData
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true

                                        Rectangle {
                                            anchors.left: parent.left
                                            anchors.right: parent.right
                                            anchors.bottom: parent.bottom
                                            height: capacityBar.height * Number(capacityBar.modelData) / 100
                                            radius: devicePanel.gold ? 6 : 5
                                            color: capacityBar.index < capacityChart.litCount
                                                   ? page.theme.highlight : devicePanel.track
                                            Rectangle {
                                                visible: devicePanel.gold && capacityBar.index < capacityChart.litCount
                                                anchors.fill: parent
                                                radius: parent.radius
                                                gradient: Gradient {
                                                    GradientStop { position: 0; color: page.theme.highlight }
                                                    GradientStop { position: 1; color: page.theme.accent }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "显存占用数据"
                                    color: page.theme.textMuted
                                    font.family: "Segoe UI"
                                    font.pixelSize: devicePanel.gold ? 14 : 12
                                }
                                Item { Layout.fillWidth: true }
                                Text {
                                    text: page.deviceMetrics[2].value === null
                                          ? "—" : Math.round(Number(page.deviceMetrics[2].value)) + "%"
                                    color: page.theme.accent
                                    font.family: "Segoe UI"
                                    font.pixelSize: 14
                                    font.weight: Font.DemiBold
                                }
                            }
                        }

                        ColumnLayout {
                            id: energyRows
                            anchors.fill: parent
                            visible: page.deviceStyle === "energy"
                            spacing: devicePanel.gold ? Math.min(height * 0.06, width * 0.016) : 6
                            readonly property real rowHeight: (height - 3 * spacing) / 4
                            readonly property int arrowHeight: Math.max(2, Math.min(9, width * 0.0095, rowHeight * 0.20))

                            Repeater {
                                model: page.deviceMetrics.length
                                delegate: RowLayout {
                                    id: energyMetric
                                    required property int index
                                    readonly property var modelData: page.deviceMetrics[index]
                                    readonly property color tone: page.deviceMetricTone(modelData.tone)
                                    readonly property int activeCells: Number(modelData.fill || 0) > 0
                                                                    ? Math.max(1, Math.round(Number(modelData.fill || 0) / 10))
                                                                    : 0
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    spacing: devicePanel.gold ? metricArea.width * 0.026 : 8

                                    Text {
                                        Layout.preferredWidth: devicePanel.gold ? Math.max(32, metricArea.width * 0.10) : 32
                                        text: energyMetric.modelData.label
                                        color: devicePanel.gold ? page.theme.text : page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: devicePanel.gold ? 14 : 12
                                    }
                                    Rectangle {
                                        id: energyTrack
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: devicePanel.gold ? Math.max(13, Math.min(27, metricArea.width * 0.03,
                                                                                                       energyRows.rowHeight - 2 * energyRows.arrowHeight - 4)) : 17
                                        radius: height / 2
                                        color: devicePanel.gold ? "#1d1f25" : "transparent"
                                        border.width: devicePanel.gold ? 1 : 0
                                        border.color: page.theme.border

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.margins: devicePanel.gold ? Math.min(parent.height * 0.28, metricArea.width * 0.007 + 1) : 0
                                            spacing: devicePanel.gold ? metricArea.width * 0.0065 : 3

                                            Repeater {
                                                model: 10
                                                delegate: Rectangle {
                                                    required property int index
                                                    readonly property bool leading: index === energyMetric.activeCells - 1
                                                    Layout.fillWidth: true
                                                    Layout.fillHeight: true
                                                    radius: devicePanel.gold ? height / 2 : 4
                                                    color: {
                                                        if (index >= energyMetric.activeCells) return devicePanel.track
                                                        if (leading || !devicePanel.gold) return energyMetric.tone
                                                        return Qt.tint(devicePanel.track, Qt.alpha(energyMetric.tone, 0.62))
                                                    }
                                                    border.color: leading ? page.theme.highlight : "transparent"
                                                    border.width: devicePanel.gold ? 0 : 1
                                                }
                                            }
                                        }
                                        Canvas {
                                            visible: devicePanel.gold && energyMetric.modelData.value !== null
                                            readonly property color tone: energyMetric.tone
                                            width: 2 * energyRows.arrowHeight
                                            height: energyTrack.height + width + 4
                                            anchors.verticalCenter: parent.verticalCenter
                                            x: parent.width * Math.max(3, Math.min(97, energyMetric.modelData.fill)) / 100 - width / 2
                                            Behavior on x {
                                                enabled: devicePanel.gold && energyMetric.visible
                                                NumberAnimation { duration: 380; easing.type: Easing.OutCubic }
                                            }
                                            onVisibleChanged: if (visible) requestPaint()
                                            onToneChanged: requestPaint()
                                            onPaint: {
                                                const ctx = getContext("2d")
                                                ctx.reset()
                                                ctx.fillStyle = String(tone)
                                                ctx.beginPath()
                                                ctx.moveTo(0, 0)
                                                ctx.lineTo(width, 0)
                                                ctx.lineTo(width / 2, width / 2)
                                                ctx.moveTo(0, height)
                                                ctx.lineTo(width, height)
                                                ctx.lineTo(width / 2, height - width / 2)
                                                ctx.fill()
                                            }
                                        }
                                    }
                                    Text {
                                        Layout.preferredWidth: devicePanel.gold ? Math.max(46, metricArea.width * 0.10) : 46
                                        horizontalAlignment: Text.AlignRight
                                        text: energyMetric.modelData.value === null
                                              ? "—" : String(Math.round(Number(energyMetric.modelData.value)))
                                                + (energyMetric.modelData.tone === "temperature" ? "°C" : "%")
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: devicePanel.gold ? Math.max(12, Math.min(19, metricArea.width * 0.03)) : 13
                                        font.weight: Font.Bold
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredWidth: 100
                Layout.preferredHeight: devicePanel.panelHeight
                radius: 16
                color: page.theme.surface
                border.color: page.theme.border
                border.width: 1

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 18
                    spacing: 10

                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: "▤"
                            color: page.theme.accent
                            font.family: "Segoe UI Symbol"
                            font.pixelSize: 17
                        }
                        Text {
                            text: "当前环境"
                            color: page.theme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 17
                            font.weight: Font.DemiBold
                        }
                        Item { Layout.fillWidth: true }
                        Item {
                            Layout.preferredWidth: 88
                            Layout.preferredHeight: 26
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: "管理环境 ›"
                                color: page.theme.textMuted
                                font.family: "Segoe UI"
                                font.pixelSize: 12
                            }
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: page.navigate("versions")
                            }
                        }
                    }

                    GridLayout {
                        Layout.fillWidth: true
                        columns: 2
                        columnSpacing: 14
                        rowSpacing: 9
                        Text { text: "Python"; color: page.theme.textMuted; font.pixelSize: 13; font.family: "Segoe UI" }
                        Text {
                            Layout.fillWidth: true
                            text: page.pythonVersion.length > 0 ? page.pythonVersion : "—"
                            color: page.theme.text
                            font.pixelSize: 13
                            font.family: "Segoe UI"
                            horizontalAlignment: Text.AlignRight
                        }
                        Text { text: "PyTorch"; color: page.theme.textMuted; font.pixelSize: 13; font.family: "Segoe UI" }
                        Text {
                            Layout.fillWidth: true
                            text: page.torchVersion.length > 0 ? page.torchVersion : "—"
                            color: page.theme.text
                            font.pixelSize: 13
                            font.family: "Segoe UI"
                            horizontalAlignment: Text.AlignRight
                        }
                        Text { text: "ComfyUI"; color: page.theme.textMuted; font.pixelSize: 13; font.family: "Segoe UI" }
                        Text {
                            Layout.fillWidth: true
                            text: page.comfyVersion.length > 0 ? page.comfyVersion : "—"
                            color: page.theme.text
                            font.pixelSize: 13
                            font.family: "Segoe UI"
                            horizontalAlignment: Text.AlignRight
                        }
                    }

                    Item { Layout.fillHeight: true }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: page.theme.border
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: "已启用插件"
                            color: page.theme.textMuted
                            font.family: "Segoe UI"
                            font.pixelSize: 12
                        }
                        Item { Layout.fillWidth: true }
                        Text {
                            text: page.environment
                                  ? page.enabledPluginCount + " / " + page.plugins.length : "—"
                            color: page.theme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                        }
                        Text {
                            text: "运行端口"
                            color: page.theme.textMuted
                            font.family: "Segoe UI"
                            font.pixelSize: 12
                        }
                        Text {
                            text: page.environment
                                  ? String(page.launch.port || "—") : "—"
                            color: page.theme.text
                            font.family: "Cascadia Mono"
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                        }
                    }
                }
            }
        }

        ColumnLayout {
            id: folderSection
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            spacing: 12

            Row {
                spacing: 9
                Text {
                    text: "▤"
                    color: page.theme.accent
                    font.family: "Segoe UI Symbol"
                    font.pixelSize: 17
                }
                Text {
                    text: "常用文件夹"
                    color: page.theme.text
                    font.family: "Segoe UI"
                    font.pixelSize: 17
                    font.weight: Font.DemiBold
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 14
                Repeater {
                    model: [
                        { "folder": "root", "label": "根目录", "glyph": "▤" },
                        { "folder": "custom_nodes", "label": "自定义节点", "glyph": "＋" },
                        { "folder": "input", "label": "输入图片", "glyph": "▣" },
                        { "folder": "output", "label": "输出图片", "glyph": "▧" }
                    ]
                    delegate: Rectangle {
                        id: folderCard
                        required property var modelData
                        objectName: "folder_" + modelData.folder
                        Layout.fillWidth: true
                        Layout.preferredHeight: page.theme.isGold ? Math.max(70, Math.min(84, page.height * 0.1)) : 84
                        radius: 14
                        color: folderMouse.containsMouse ? page.theme.field : page.theme.surface
                        border.color: folderMouse.containsMouse ? page.theme.borderStrong : page.theme.border
                        border.width: 1
                        enabled: !!page.environment
                        opacity: enabled ? 1 : 0.48

                        GlassSheen {
                            visible: page.theme.isGold
                            radius: folderCard.radius
                            opacity: folderMouse.pressed ? 0.1 : folderMouse.containsMouse ? 0.32 : 0.19
                        }
                        Row {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.leftMargin: 18
                            spacing: page.theme.isGold ? 10 : 13
                            FolderIcon {
                                visible: page.theme.isGold
                                theme: page.theme
                                folder: folderCard.modelData.folder
                                opening: visible && folderMouse.containsMouse && !folderMouse.pressed ? 1 : 0
                            }
                            Rectangle {
                                visible: !page.theme.isGold
                                width: 38
                                height: 30
                                radius: 7
                                color: page.theme.accentSoft
                                Text {
                                    anchors.centerIn: parent
                                    text: folderCard.modelData.glyph
                                    color: page.theme.accent
                                    font.family: "Segoe UI Symbol"
                                    font.pixelSize: 17
                                }
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: folderCard.modelData.label
                                color: page.theme.text
                                font.family: "Segoe UI"
                                font.pixelSize: 15
                                font.weight: Font.Medium
                            }
                        }
                        Text {
                            anchors.right: parent.right
                            anchors.rightMargin: 17
                            anchors.verticalCenter: parent.verticalCenter
                            text: "↗"
                            color: folderMouse.containsMouse ? page.theme.accent : page.theme.textMuted
                            font.family: "Segoe UI Symbol"
                            font.pixelSize: 16
                            transform: Translate {
                                x: page.theme.isGold && folderMouse.containsMouse ? 2 : 0
                                y: -x
                                Behavior on x { NumberAnimation { duration: 250; easing.type: Easing.OutCubic } }
                            }
                        }
                        MouseArea {
                            id: folderMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onClicked: page.adapter.sendCommand("folder.open", {
                                "folder": folderCard.modelData.folder
                            })
                        }
                    }
                }
            }
        }

        Rectangle {
            id: errorBanner
            objectName: "errorBanner"
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            Layout.preferredHeight: visible ? errorContent.implicitHeight + 24 : 0
            visible: page.adapter.errorText.length > 0
            radius: 12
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
                    font.weight: Font.DemiBold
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
            id: progressPanel
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            Layout.preferredHeight: page.hasProgress ? 108 : 62
            radius: 13
            color: page.theme.surface
            border.color: page.hasProgress ? page.theme.borderStrong : page.theme.border
            border.width: 1
            visible: page.hasProgress || page.adapter.logs.rowCount() > 0 || page.adapter.errorText.length > 0

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 15
                spacing: 7
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: page.hasProgress
                              ? String(page.adapter.progress.title || "当前任务")
                              : "最近日志"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Text {
                        visible: page.hasProgress && page.adapter.progress.percent !== undefined
                        text: Math.round(Number(page.adapter.progress.percent || 0)) + "%"
                        color: page.theme.accent
                        font.family: "Cascadia Mono"
                        font.pixelSize: 14
                        font.weight: Font.Bold
                    }
                }
                ProgressBar {
                    id: progressIndicator
                    objectName: "progressIndicator"
                    visible: page.hasProgress
                    Layout.fillWidth: true
                    Layout.preferredHeight: 8
                    from: 0
                    to: 100
                    value: Math.max(0, Math.min(100, Number(page.adapter.progress.percent || 0)))
                    background: Rectangle { radius: 4; color: page.theme.border }
                    contentItem: Item {
                        Rectangle {
                            width: progressIndicator.visualPosition * parent.width
                            height: parent.height
                            radius: 4
                            color: page.theme.accent
                        }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: page.hasProgress
                          ? String(page.adapter.progress.detail || "")
                          : (page.adapter.logs.rowCount() > 0
                             ? String(page.adapter.logs.data(page.adapter.logs.index(page.adapter.logs.rowCount() - 1, 0), 256) || "")
                             : "启动和安装任务的进度会显示在这里")
                    textFormat: Text.PlainText
                    color: page.theme.textMuted
                    font.family: page.hasProgress ? "Segoe UI" : "Cascadia Mono"
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }
                RowLayout {
                    visible: page.hasProgress && page.adapter.canCancel
                    Layout.fillWidth: true
                    spacing: 8
                    Item { Layout.fillWidth: true }
                    Button {
                        id: cancelButton
                        objectName: "cancelButton"
                        Layout.preferredHeight: 28
                        Layout.preferredWidth: 104
                        text: "取消当前任务"
                        onClicked: page.cancelActiveProgress()
                        padding: 0
                        background: Rectangle {
                            radius: 7
                            color: page.theme.dangerSoft
                            border.color: cancelButton.visualFocus ? page.theme.focusRing : page.theme.danger
                            border.width: cancelButton.visualFocus ? 2 : 1
                        }
                        contentItem: Text {
                            text: cancelButton.text
                            color: page.theme.danger
                            font.family: "Segoe UI"
                            font.pixelSize: 11
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }
        }

        Rectangle {
            id: fileDropPanel
            objectName: "fileDropPanel"
            visible: page.fileDropCommand.length > 0
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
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
                        if (drop.urls.length === 0) return
                        if (page.adapter.submitFiles(page.fileDropCommand, page.fileDropPayload, drop.urls))
                            drop.acceptProposedAction()
                    }
                }
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        visible: page.fileDragActive
        color: Qt.rgba(page.theme.accent.r, page.theme.accent.g, page.theme.accent.b, 0.12)
        border.color: page.theme.accent
        border.width: 2
        z: 20
        Text {
            anchors.centerIn: parent
            text: "释放文件以提交当前操作"
            color: page.theme.text
            font.family: "Segoe UI"
            font.pixelSize: 16
            font.weight: Font.DemiBold
        }
    }

    Popup {
        id: deviceStyleMenu
        parent: devicePanel.gold ? deviceStyleButton : devicePanel
        x: devicePanel.gold ? deviceStyleButton.width - width : Math.max(0, devicePanel.width - width)
        y: devicePanel.gold ? deviceStyleButton.height + 6 : 42
        width: devicePanel.gold ? 148 : 174
        padding: 6
        focus: devicePanel.gold
        visible: page.deviceStyleMenuOpen
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        onClosed: page.deviceStyleMenuOpen = false
        enter: Transition {
            enabled: devicePanel.gold
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 200; easing.type: Easing.OutCubic }
            NumberAnimation { property: "scale"; from: 0.96; to: 1; duration: 200; easing.type: Easing.OutCubic }
        }
        background: Rectangle {
            radius: devicePanel.gold ? 12 : 10
            color: page.theme.field
            border.color: devicePanel.gold ? page.theme.border : page.theme.borderStrong
            border.width: 1
        }
        contentItem: Column {
            spacing: devicePanel.gold ? 0 : 3
            Repeater {
                model: page.deviceStyles
                delegate: Rectangle {
                    id: deviceStyleRow
                    required property var modelData
                    activeFocusOnTab: devicePanel.gold
                    Keys.onReturnPressed: page.setDeviceStyle(String(modelData.key))
                    Keys.onSpacePressed: page.setDeviceStyle(String(modelData.key))
                    width: deviceStyleMenu.width - 12
                    height: devicePanel.gold ? 35 : 38
                    radius: 7
                    color: !devicePanel.gold && deviceStyleRow.modelData.key === page.deviceStyle
                           ? page.theme.accentSoft
                           : deviceStyleMouseRow.containsMouse || activeFocus ? page.theme.hover : "transparent"

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 11
                        anchors.verticalCenter: parent.verticalCenter
                        text: deviceStyleRow.modelData.label
                        color: deviceStyleRow.modelData.key === page.deviceStyle
                               ? page.theme.accent : page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: devicePanel.gold ? 13 : 12
                    }
                    Text {
                        visible: deviceStyleRow.modelData.key === page.deviceStyle
                        anchors.right: parent.right
                        anchors.rightMargin: 11
                        anchors.verticalCenter: parent.verticalCenter
                        text: "✓"
                        color: page.theme.accent
                        font.family: "Segoe UI Symbol"
                        font.pixelSize: 13
                    }
                    MouseArea {
                        id: deviceStyleMouseRow
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.setDeviceStyle(String(deviceStyleRow.modelData.key))
                    }
                }
            }
        }
    }

    Popup {
        id: profileMenu
        parent: profileSelector
        x: 0
        y: profileSelector.height + 6
        width: Math.max(240, profileSelector.width)
        padding: 6
        visible: page.profileMenuOpen
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        onClosed: page.profileMenuOpen = false
        background: Rectangle {
            radius: 10
            color: page.theme.field
            border.color: page.theme.borderStrong
            border.width: 1
        }
        contentItem: Column {
            spacing: 3
            Repeater {
                model: page.profiles
                delegate: Rectangle {
                    id: profileRow
                    required property var modelData
                    width: profileMenu.width - 12
                    height: 38
                    radius: 7
                    color: String(profileRow.modelData.id || "") === page.adapter.currentProfileId
                           ? page.theme.accentSoft
                           : profileRowMouse.containsMouse ? page.theme.hover : "transparent"
                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 11
                        anchors.right: parent.right
                        anchors.rightMargin: 11
                        anchors.verticalCenter: parent.verticalCenter
                        text: String(profileRow.modelData.name || profileRow.modelData.id || "未命名环境")
                        color: String(profileRow.modelData.id || "") === page.adapter.currentProfileId
                               ? page.theme.accent : page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    MouseArea {
                        id: profileRowMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.selectProfile(String(profileRow.modelData.id || ""))
                    }
                }
            }
        }
    }
}
