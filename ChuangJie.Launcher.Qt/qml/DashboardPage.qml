pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Flickable {
    id: page
    objectName: "dashboardPage"

    required property LauncherAdapter adapter
    required property Theme theme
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
    readonly property var profiles: Array.isArray(snapshot.profiles) ? snapshot.profiles : []
    readonly property var settings: snapshot.settings && typeof snapshot.settings === "object"
                                    ? snapshot.settings : ({})
    readonly property var launch: snapshot.launch && typeof snapshot.launch === "object"
                                  ? snapshot.launch : ({})
    readonly property var plugins: Array.isArray(snapshot.plugins) ? snapshot.plugins : []
    readonly property var versions: Array.isArray(snapshot.versions) ? snapshot.versions : []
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
                "state": temperature === null ? "无数据" : temperature >= 85 ? "偏高" : "正常"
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
        if (tone === "vram") return Qt.rgba(page.theme.shade.r * 0.65 + page.theme.accent.r * 0.35,
                                            page.theme.shade.g * 0.65 + page.theme.accent.g * 0.35,
                                            page.theme.shade.b * 0.65 + page.theme.accent.b * 0.35, 1)
        if (tone === "temperature") return Qt.rgba(page.theme.shade.r * 0.66 + page.theme.highlight.r * 0.34,
                                                    page.theme.shade.g * 0.66 + page.theme.highlight.g * 0.34,
                                                    page.theme.shade.b * 0.66 + page.theme.highlight.b * 0.34, 1)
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
            Layout.preferredHeight: Math.max(248, Math.min(410, page.height * 0.49))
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
                        Layout.preferredWidth: Math.max(168, Math.min(210, page.width * 0.165))
                        Layout.preferredHeight: Math.max(46, Math.min(58, page.height * 0.059))
                        enabled: !page.startDisabled
                        opacity: enabled ? 1 : 0.48
                        text: page.actionText
                        onClicked: page.launchAction()
                        padding: 0
                        background: Rectangle {
                            radius: 12
                            color: page.adapter.running ? page.theme.danger : page.theme.accent
                            border.color: startButton.visualFocus || startButton.hovered
                                          ? page.theme.highlight : "transparent"
                            border.width: startButton.visualFocus ? 2 : (startButton.hovered ? 1 : 0)
                        }

                        contentItem: Row {
                            anchors.centerIn: parent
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
                Layout.fillWidth: true
                Layout.preferredWidth: 142
                Layout.preferredHeight: 206
                radius: 16
                color: page.theme.surface
                border.color: page.theme.border
                border.width: 1
                clip: true

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 18
                    spacing: 8

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 24
                        spacing: 8

                        Text {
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
                            font.pixelSize: 12
                            elide: Text.ElideRight
                            horizontalAlignment: Text.AlignRight
                        }
                        Rectangle {
                            objectName: "deviceStyleButton"
                            Layout.preferredWidth: 28
                            Layout.preferredHeight: 26
                            radius: 6
                            color: deviceStyleMouse.containsMouse || page.deviceStyleMenuOpen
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
                                            color: page.theme.textMuted
                                        }
                                        Rectangle {
                                            x: menuDot.modelData === 0 ? 3 : menuDot.modelData === 1 ? 9 : 6
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: 4
                                            height: 4
                                            radius: 2
                                            color: page.theme.accent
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
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true

                        Row {
                            anchors.fill: parent
                            visible: page.deviceStyle === "rings"
                            spacing: 8

                            Repeater {
                                model: page.deviceMetrics
                                delegate: Item {
                                    id: ringMetric
                                    required property var modelData
                                    readonly property real ringSize: Math.min(width - 4, height - 46, 98)
                                    width: (parent.width - 24) / 4
                                    height: parent.height

                                    Canvas {
                                        id: metricRing
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        y: 0
                                        width: ringMetric.ringSize
                                        height: width
                                        property real fill: Math.max(0, Math.min(100, Number(ringMetric.modelData.fill || 0)))
                                        property color tone: page.deviceMetricTone(ringMetric.modelData.tone)
                                        onFillChanged: requestPaint()
                                        onToneChanged: requestPaint()
                                        onWidthChanged: requestPaint()
                                        onPaint: {
                                            const ctx = getContext("2d")
                                            ctx.clearRect(0, 0, width, height)
                                            if (width <= 0 || height <= 0) return
                                            const center = width / 2
                                            const outerRadius = width * 0.46
                                            ctx.save()
                                            ctx.strokeStyle = String(page.theme.textMuted)
                                            ctx.globalAlpha = 0.48
                                            ctx.lineWidth = Math.max(1.2, width * 0.018)
                                            for (let index = 0; index < 36; ++index) {
                                                const angle = index * Math.PI * 2 / 36 - Math.PI / 2
                                                ctx.beginPath()
                                                ctx.moveTo(center + Math.cos(angle) * outerRadius,
                                                           center + Math.sin(angle) * outerRadius)
                                                ctx.lineTo(center + Math.cos(angle) * (outerRadius - 3),
                                                           center + Math.sin(angle) * (outerRadius - 3))
                                                ctx.stroke()
                                            }
                                            ctx.restore()
                                            const radius = width * 0.36
                                            ctx.beginPath()
                                            ctx.arc(center, center, radius, 0, Math.PI * 2)
                                            ctx.strokeStyle = String(page.theme.borderStrong)
                                            ctx.globalAlpha = 0.42
                                            ctx.lineWidth = Math.max(5, width * 0.085)
                                            ctx.lineCap = "round"
                                            ctx.stroke()
                                            if (fill > 0) {
                                                ctx.beginPath()
                                                ctx.arc(center, center, radius, -Math.PI / 2,
                                                        -Math.PI / 2 + Math.PI * 2 * fill / 100)
                                                ctx.strokeStyle = String(metricRing.tone)
                                                ctx.globalAlpha = 1
                                                ctx.stroke()
                                            }
                                        }
                                    }

                                    Row {
                                        anchors.centerIn: metricRing
                                        spacing: 1
                                        Text {
                                            text: ringMetric.modelData.value === null
                                                  ? "—" : String(Math.round(Number(ringMetric.modelData.value)))
                                            color: page.theme.text
                                            font.family: "Segoe UI"
                                            font.pixelSize: Math.max(16, Math.min(25, metricRing.width * 0.25))
                                            font.weight: Font.Bold
                                        }
                                        Text {
                                            visible: ringMetric.modelData.value !== null
                                            anchors.baseline: parent.bottom
                                            text: ringMetric.modelData.tone === "temperature" ? "°C" : "%"
                                            color: page.theme.textMuted
                                            font.family: "Segoe UI"
                                            font.pixelSize: Math.max(9, Math.min(12, metricRing.width * 0.12))
                                            font.weight: Font.DemiBold
                                        }
                                    }
                                    Column {
                                        anchors.top: metricRing.bottom
                                        anchors.topMargin: 6
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        spacing: 2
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
                                model: page.deviceMetrics
                                delegate: Item {
                                    id: minimalMetric
                                    required property var modelData
                                    width: parent.width / 4
                                    height: parent.height

                                    Rectangle {
                                        visible: minimalMetric.x > 0
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.bottom: parent.bottom
                                        width: 1
                                        color: page.theme.border
                                    }
                                    Column {
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        anchors.topMargin: 3
                                        anchors.bottomMargin: 3
                                        spacing: 5
                                        Text {
                                            text: minimalMetric.modelData.label
                                            color: page.theme.textMuted
                                            font.family: "Segoe UI"
                                            font.pixelSize: 13
                                        }
                                        Row {
                                            spacing: 2
                                            Text {
                                                text: minimalMetric.modelData.value === null
                                                      ? "—" : String(Math.round(Number(minimalMetric.modelData.value)))
                                                color: page.theme.text
                                                font.family: "Segoe UI"
                                                font.pixelSize: 32
                                                font.weight: Font.Bold
                                            }
                                            Text {
                                                visible: minimalMetric.modelData.value !== null
                                                anchors.baseline: parent.bottom
                                                text: minimalMetric.modelData.tone === "temperature" ? "°C" : "%"
                                                color: page.theme.textMuted
                                                font.family: "Segoe UI"
                                                font.pixelSize: 12
                                                font.weight: Font.DemiBold
                                            }
                                        }
                                        Item { width: 1; height: Math.max(2, parent.height - 76) }
                                        Text {
                                            text: minimalMetric.modelData.state
                                            color: page.theme.textMuted
                                            font.family: "Segoe UI"
                                            font.pixelSize: 12
                                        }
                                        Rectangle {
                                            width: parent.width
                                            height: 7
                                            radius: 4
                                            color: page.theme.border
                                            Rectangle {
                                                width: parent.width * Math.max(0, Math.min(100,
                                                       Number(minimalMetric.modelData.fill || 0))) / 100
                                                height: parent.height
                                                radius: 4
                                                color: page.deviceMetricTone(minimalMetric.modelData.tone)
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
                            columnSpacing: 22
                            rowSpacing: 8

                            Repeater {
                                model: page.deviceMetrics
                                delegate: Item {
                                    id: precisionMetric
                                    required property var modelData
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
                                            font.pixelSize: 13
                                            font.weight: Font.Medium
                                        }
                                        Item { Layout.fillWidth: true }
                                        Text {
                                            text: precisionMetric.modelData.detail
                                            color: page.theme.textMuted
                                            font.family: "Segoe UI"
                                            font.pixelSize: 11
                                        }
                                    }

                                    Item {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.topMargin: 24
                                        anchors.bottom: parent.bottom

                                        Row {
                                            id: precisionTicks
                                            anchors.left: parent.left
                                            anchors.right: parent.right
                                            anchors.bottom: parent.bottom
                                            anchors.bottomMargin: 4
                                            height: parent.height - 24
                                            spacing: 1

                                            Repeater {
                                                model: 17
                                                delegate: Rectangle {
                                                    required property int index
                                                    width: (precisionTicks.width - 16) / 17
                                                    height: precisionTicks.height
                                                            * (14 + Math.min(index, 16 - index) * 5) / 100
                                                    anchors.bottom: precisionTicks.bottom
                                                    radius: 2
                                                    color: Math.abs(index - precisionMetric.target) <= 1
                                                           && precisionMetric.modelData.value !== null
                                                           ? page.deviceMetricTone(precisionMetric.modelData.tone)
                                                           : page.theme.border
                                                }
                                            }
                                        }
                                        Rectangle {
                                            x: precisionMetric.target / 16 * precisionTicks.width
                                            anchors.top: parent.top
                                            anchors.bottom: parent.bottom
                                            width: 1
                                            color: precisionMetric.modelData.value === null
                                                   ? page.theme.borderStrong
                                                   : page.deviceMetricTone(precisionMetric.modelData.tone)
                                        }
                                        Rectangle {
                                            x: Math.max(0, Math.min(parent.width - width,
                                                precisionMetric.target / 16 * precisionTicks.width - width / 2))
                                            y: 0
                                            width: precisionReading.implicitWidth + 12
                                            height: 21
                                            radius: 11
                                            color: precisionMetric.modelData.value === null
                                                   ? page.theme.field
                                                   : page.deviceMetricTone(precisionMetric.modelData.tone)
                                            Text {
                                                id: precisionReading
                                                anchors.centerIn: parent
                                                text: precisionMetric.modelData.value === null
                                                      ? "—"
                                                      : String(Math.round(Number(precisionMetric.modelData.value)))
                                                        + (precisionMetric.modelData.tone === "temperature" ? "°C" : "%")
                                                color: precisionMetric.modelData.value === null
                                                       ? page.theme.textMuted : page.theme.accentText
                                                font.family: "Segoe UI"
                                                font.pixelSize: 11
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
                            spacing: 5

                            Text {
                                Layout.fillWidth: true
                                text: "显存 " + page.deviceVramAmount
                                color: page.theme.text
                                font.family: "Segoe UI"
                                font.pixelSize: 19
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            RowLayout {
                                id: capacityChart
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                spacing: 7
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
                                            radius: 5
                                            color: capacityBar.index < capacityChart.litCount
                                                   ? page.theme.highlight : page.theme.border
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
                                    font.pixelSize: 12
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
                            anchors.fill: parent
                            visible: page.deviceStyle === "energy"
                            spacing: 6

                            Repeater {
                                model: page.deviceMetrics
                                delegate: RowLayout {
                                    id: energyMetric
                                    required property var modelData
                                    readonly property int activeCells: Number(modelData.fill || 0) > 0
                                                                    ? Math.max(1, Math.round(Number(modelData.fill || 0) / 10))
                                                                    : 0
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    spacing: 8

                                    Text {
                                        Layout.preferredWidth: 32
                                        text: energyMetric.modelData.label
                                        color: page.theme.textMuted
                                        font.family: "Segoe UI"
                                        font.pixelSize: 12
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        spacing: 3

                                        Repeater {
                                            model: 10
                                            delegate: Rectangle {
                                                required property int index
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: 17
                                                radius: 4
                                                color: index < energyMetric.activeCells
                                                       ? page.deviceMetricTone(energyMetric.modelData.tone)
                                                       : page.theme.border
                                                border.color: index === energyMetric.activeCells - 1
                                                              && energyMetric.activeCells > 0
                                                              ? page.theme.highlight : "transparent"
                                                border.width: 1
                                            }
                                        }
                                    }
                                    Text {
                                        Layout.preferredWidth: 46
                                        horizontalAlignment: Text.AlignRight
                                        text: energyMetric.modelData.value === null
                                              ? "—" : String(Math.round(Number(energyMetric.modelData.value)))
                                                + (energyMetric.modelData.tone === "temperature" ? "°C" : "%")
                                        color: page.theme.text
                                        font.family: "Segoe UI"
                                        font.pixelSize: 13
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
                Layout.preferredHeight: 206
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
                        Layout.preferredHeight: 84
                        radius: 14
                        color: folderMouse.containsMouse ? page.theme.field : page.theme.surface
                        border.color: folderMouse.containsMouse ? page.theme.borderStrong : page.theme.border
                        border.width: 1
                        enabled: !!page.environment
                        opacity: enabled ? 1 : 0.48

                        Row {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.leftMargin: 18
                            spacing: 13
                            Rectangle {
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
        parent: devicePanel
        x: Math.max(0, devicePanel.width - width)
        y: 42
        width: 174
        padding: 6
        visible: page.deviceStyleMenuOpen
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        onClosed: page.deviceStyleMenuOpen = false
        background: Rectangle {
            radius: 10
            color: page.theme.field
            border.color: page.theme.borderStrong
            border.width: 1
        }
        contentItem: Column {
            spacing: 3
            Repeater {
                model: page.deviceStyles
                delegate: Rectangle {
                    id: deviceStyleRow
                    required property var modelData
                    width: deviceStyleMenu.width - 12
                    height: 38
                    radius: 7
                    color: deviceStyleRow.modelData.key === page.deviceStyle
                           ? page.theme.accentSoft
                           : deviceStyleMouseRow.containsMouse ? page.theme.hover : "transparent"

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 11
                        anchors.verticalCenter: parent.verticalCenter
                        text: deviceStyleRow.modelData.label
                        color: deviceStyleRow.modelData.key === page.deviceStyle
                               ? page.theme.accent : page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 12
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
