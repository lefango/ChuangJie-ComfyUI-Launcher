pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Item {
    id: page
    objectName: "componentPage_" + component

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string component: "python"
    property string currentRoute: component
    property bool active: false
    property bool initialized: false
    signal navigate(string route)
    signal notify(string message)

    property string searchText: ""
    property string packageDraft: ""
    property var selectedOptionId: ""
    property string refreshError: ""
    property string refreshRequestId: ""
    property string actionRequestId: ""
    property string actionCommand: ""
    property string actionFeedback: ""
    property bool actionRejected: false
    property bool actionRunning: false
    property string dataProfile: ""
    property var dataDetection: null
    property string dataDetectedAt: ""
    property bool dataHasCatalog: false
    property var dataOptions: []
    property string dataError: ""
    property bool dataLoading: false
    property bool hasDataOverride: false
    property string environmentKey: JSON.stringify([
        String(launcherState.currentProfileId || ""),
        launcherState.environment ? String(launcherState.environment.comfyPath || "") : "",
        launcherState.environment ? String(launcherState.environment.pythonPath || "") : "",
        launcherState.environment ? String(launcherState.environment.gitPath || "") : ""
    ])

    readonly property var tabs: [
        { "id": "versions", "label": "ComfyUI 内核" },
        { "id": "environment", "label": "环境设置" },
        { "id": "python", "label": "Python" },
        { "id": "torch", "label": "CUDA" },
        { "id": "git", "label": "Git" }
    ]
    readonly property var copy: ({
        "python": { "title": "Python 版本管理", "description": "检测当前解释器与虚拟环境；安装或切换时由启动器准备兼容的独立环境。" },
        "torch": { "title": "CUDA 运行环境", "description": "选择 CUDA 版本后，启动器会在当前 ComfyUI 的独立 Python 环境中安装匹配的 PyTorch 依赖。显卡驱动与系统 CUDA Toolkit 信息供查看。" },
        "git": { "title": "Git 版本管理", "description": "检测启动器实际使用的 Git 路径与版本，安装和切换由启动器私有工具目录管理，不修改系统 Git。" }
    })
    readonly property var pageData: launcherState.componentPages && launcherState.componentPages[component]
                                      ? launcherState.componentPages[component] : ({})
    readonly property var currentData: hasDataOverride && dataProfile === launcherState.currentProfileId
                                        ? ({ "detection": dataDetection, "detectedAt": dataDetectedAt,
                                             "hasCatalog": dataHasCatalog, "options": dataOptions,
                                             "error": dataError, "loading": dataLoading })
                                        : pageData
    readonly property var detection: currentData.detection && typeof currentData.detection === "object"
                                     ? currentData.detection : null
    readonly property string profileId: launcherState.currentProfileId
    readonly property string componentError: refreshError || String(currentData.error || "")
    readonly property bool detected: !!detection && !!currentData.detectedAt
    readonly property bool ready: !launcherState.environmentBlocked && detected
                                 && !currentData.loading && !componentError && currentData.hasCatalog === true
    readonly property bool catalogUnavailable: !currentData.loading && !componentError
                                               && detected && currentData.hasCatalog === false
    readonly property bool canRollback: launcherState.canRollbackComponents === true && !launcherState.environmentBlocked
    readonly property bool refreshing: refreshRequestId.length > 0 || currentData.loading === true
    readonly property string blockReason: {
        if (!launcherState.environment || !launcherState.currentProfileId) return "请先选择或添加 ComfyUI 环境。"
        if (launcherState.running || launcherState.launchState === "Starting" || launcherState.launchState === "Stopping") return "请先停止 ComfyUI，再修改组件。"
        if (launcherState.taskBusy) return "请等待当前任务完成。"
        if (componentError) return componentError
        if (currentData.loading) return "正在更新检测与版本目录，请稍候。"
        if (!detected) return "请刷新检测当前环境。"
        if (currentData.hasCatalog === false) return "当前没有可用的组件版本目录，检测结果仍可查看。"
        if (currentData.hasCatalog !== true) return "兼容目录尚未验证，请刷新 / 重试后再安装。"
        return ""
    }
    readonly property var options: {
        const list = launcherState.asList(currentData.options)
        if (component !== "torch") return list
        const seen = {}
        const result = []
        for (let index = 0; index < list.length; ++index) {
            const option = list[index]
            const cuda = String(option.cuda || "")
            if (!option.id || !/^\d+\.\d+$/.test(cuda)) continue
            if (!seen[cuda] || isCurrentOption(option)) {
                seen[cuda] = true
                result.push(option)
            }
        }
        return result
    }
    readonly property var packageList: detection ? launcherState.asList(detection.packages) : []
    readonly property var warnings: detection ? launcherState.asList(detection.warnings) : []
    readonly property var filteredPackages: {
        const term = String(searchText || "").trim().toLowerCase()
        if (!term) return packageList
        return packageList.filter(function(item) {
            return (String(item.name || "") + " " + String(item.version || "")).toLowerCase().indexOf(term) >= 0
        })
    }
    function applyComponentEvent(event) {
        const eventDetection = event.detection && typeof event.detection === "object"
                ? event.detection : null
        dataProfile = profileId
        if (eventDetection) dataDetection = eventDetection
        if (event.detectedAt !== undefined) dataDetectedAt = String(event.detectedAt || "")
        if (event.hasCatalog !== undefined) dataHasCatalog = event.hasCatalog === true
        if (event.options !== undefined && event.options !== null)
            dataOptions = launcherState.asList(event.options)
        if (event.error !== undefined) dataError = String(event.error || "")
        dataLoading = false
        hasDataOverride = true
    }

    function isCurrentOption(option) {
        if (!detection || !detected) return false
        if (component === "python") return String(option.version || "").trim() === String(detection.pythonVersion || "").trim()
        if (component === "git") return String(option.version || "").trim() === String(detection.gitVersion || "").trim()
        if (component !== "torch") return false
        if (String(option.version || "").trim() !== String(detection.torchVersion || "").trim()) return false
        return String(option.cuda || "cpu") === (detection.cudaRuntime ? String(detection.cudaRuntime) : "cpu")
    }
    function refreshComponent() {
        if (!launcherState.environment || !launcherState.currentProfileId) return
        if (refreshRequestId.length > 0 || actionRunning) return
        refreshError = ""
        if (hasDataOverride && dataProfile === profileId) dataLoading = true
        refreshRequestId = "component-" + component + "-" + Date.now() + "-"
                           + Math.floor(Math.random() * 1000000000)
        if (!adapter.sendCommand("components.refresh", {
            "component": component,
            "background": true,
            "profileId": profileId,
            "requestId": refreshRequestId
        })) {
            refreshRequestId = ""
            refreshError = "未能提交组件检测请求，请刷新重试。"
        }
    }
    function installOption(option) {
        if (!ready || !option || !option.id || isCurrentOption(option)) return
        if (actionRunning || refreshing) return
        actionCommand = "components.install"
        actionRequestId = "component-install-" + component + "-" + Date.now() + "-"
                          + Math.floor(Math.random() * 1000000000)
        actionFeedback = ""
        actionRejected = false
        actionRunning = true
        if (!adapter.sendCommand("components.install", {
            "component": component,
            "id": String(option.id),
            "profileId": launcherState.currentProfileId,
            "requestId": actionRequestId
        })) {
            actionRunning = false
            actionRequestId = ""
            actionRejected = true
            actionFeedback = "未能提交组件安装请求。"
        }
    }
    function packageIssue(value) {
        const trimmed = String(value || "").trim()
        if (!trimmed) return "empty"
        const name = trimmed.split(/[=<>!~\[;\s]/, 1)[0].toLowerCase().replace(/[-_.]+/g, "-")
        if (["pip", "setuptools", "wheel", "distribute", "ensurepip", "virtualenv"].indexOf(name) >= 0) return "protected"
        if (["torch", "torchvision", "torchaudio"].indexOf(name) >= 0) return "torch"
        return /^[A-Za-z0-9][A-Za-z0-9._-]*(?:==[A-Za-z0-9][A-Za-z0-9.!+_-]*)?$/.test(trimmed) ? "" : "invalid"
    }
    function changePackage(action, value) {
        const trimmed = String(value || "").trim()
        const issue = packageIssue(trimmed)
        if (issue === "protected") { notify("环境管理工具受到保护，不能从依赖项修改。"); return }
        if (issue === "torch") { navigate("torch"); notify("torch、torchvision、torchaudio 需要按配套组合管理。"); return }
        if (!ready) { notify(blockReason); return }
        if (issue === "invalid") { notify("请输入单个包名或 name==version，不支持命令参数。"); return }
        if (actionRunning || refreshing) return
        actionCommand = "components.package"
        actionRequestId = "component-package-" + component + "-" + Date.now() + "-"
                          + Math.floor(Math.random() * 1000000000)
        actionFeedback = ""
        actionRejected = false
        actionRunning = true
        if (!adapter.sendCommand("components.package", {
            "action": action,
            "package": trimmed,
            "profileId": launcherState.currentProfileId,
            "requestId": actionRequestId
        })) {
            actionRunning = false
            actionRequestId = ""
            actionRejected = true
            actionFeedback = "未能提交依赖操作请求。"
        }
    }
    function rollbackComponents() {
        if (!canRollback || actionRunning || refreshing) return
        actionCommand = "components.rollback"
        actionRequestId = "component-rollback-" + Date.now() + "-"
                          + Math.floor(Math.random() * 1000000000)
        actionFeedback = ""
        actionRejected = false
        actionRunning = true
        if (!adapter.sendCommand("components.rollback", {
            "profileId": launcherState.currentProfileId,
            "requestId": actionRequestId
        })) {
            actionRunning = false
            actionRequestId = ""
            actionRejected = true
            actionFeedback = "未能提交组件恢复请求。"
        }
    }
    function componentSummary() {
        if (!launcherState.environment || !launcherState.currentProfileId) return "请先选择或添加 ComfyUI 环境"
        if (!detected) return currentData.loading ? "正在检测当前版本" : "当前版本未检测"
        if (component === "python") {
            return detection.pythonVersion ? "可用版本 · 当前启用 " + detection.pythonVersion : "可用版本 · 未检测到当前版本"
        }
        if (component === "git") {
            return detection.gitVersion ? "可用版本 · 当前启用 " + detection.gitVersion : "可用版本 · 未检测到当前版本"
        }
        if (!detection.cudaRuntime) return "当前未检测到 CUDA 运行时"
        return "当前 CUDA " + detection.cudaRuntime + (detection.cudaAvailable ? "" : " · GPU 加速不可用")
    }
    function detectionRows() {
        if (!detection) return []
        if (component === "python") return [
            ["Python 版本", detection.pythonVersion],
            ["实际解释器", detection.pythonPath],
            ["基础解释器", detection.basePythonPath],
            ["虚拟环境", detection.isVenv ? "是" : "否"],
            ["兼容标签 / 平台", [detection.pythonTag, detection.platform].filter(Boolean).join(" / ")]
        ]
        if (component === "git") return [
            ["Git 版本", detection.gitVersion],
            ["实际 Git 路径", detection.gitPath]
        ]
        return [
            ["实际解释器", detection.pythonPath],
            ["PyTorch", detection.torchVersion],
            ["torchvision", detection.torchVisionVersion],
            ["torchaudio", detection.torchAudioVersion],
            ["配套 CUDA 运行时", detection.cudaRuntime || "未检测到 CUDA 运行时"],
            ["CUDA 可用", detection.cudaAvailable ? "是" : "否"],
            ["系统 CUDA Toolkit", detection.toolkitVersion || "未检测到"],
            ["显卡驱动", detection.driverVersion || "未检测到"],
            ["显卡", launcherState.asList(detection.gpuNames).join(" / ") || "未检测到"],
            ["GPU 计算能力", launcherState.asList(detection.gpuComputeCapabilities).join(" / ") || "未检测到"],
            ["驱动支持 CUDA", detection.driverCuda || "未检测到"]
        ]
    }

    function refreshIfActive() {
        if (initialized && active) refreshComponent()
    }

    onActiveChanged: if (active) Qt.callLater(refreshIfActive)
    Component.onCompleted: {
        initialized = true
        if (active) Qt.callLater(refreshIfActive)
    }
    function resetComponentState() {
        refreshError = ""
        refreshRequestId = ""
        selectedOptionId = ""
        actionRequestId = ""
        actionCommand = ""
        actionFeedback = ""
        actionRejected = false
        actionRunning = false
        hasDataOverride = false
        dataProfile = ""
        dataDetection = null
        dataDetectedAt = ""
        dataHasCatalog = false
        dataOptions = []
        dataError = ""
        dataLoading = false
    }
    onProfileIdChanged: {
        resetComponentState()
        if (active) Qt.callLater(refreshIfActive)
    }
    onEnvironmentKeyChanged: {
        resetComponentState()
        if (active) Qt.callLater(refreshIfActive)
    }
    onComponentChanged: {
        selectedOptionId = ""
        searchText = ""
        packageDraft = ""
        refreshError = ""
        actionRequestId = ""
        actionCommand = ""
        actionFeedback = ""
        actionRejected = false
        actionRunning = false
        hasDataOverride = false
        refreshRequestId = ""
        dataLoading = false
    }

    Connections {
        target: page.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            const command = String(event.command || "")
            const requestId = String(event.requestId || "")
            const matchesRefresh = page.refreshRequestId.length > 0
                    && (!requestId || requestId === page.refreshRequestId)
            if (type === "components") {
                const eventProfile = String(event.profileId || "")
                const eventComponent = String(event.component || "")
                if (eventProfile.length > 0 && eventProfile !== page.profileId) return
                if (eventComponent.length > 0 && eventComponent !== page.component) return
                if (page.refreshRequestId.length > 0
                        && (!requestId || requestId === page.refreshRequestId
                            || command === "components.refresh")) {
                    page.refreshRequestId = ""
                    page.refreshError = event.ok === false
                            ? String(event.error || event.message || "组件检测失败，请刷新重试。")
                            : ""
                }
                page.applyComponentEvent(event)
                if (page.actionRequestId.length > 0
                        && (!requestId || requestId === page.actionRequestId
                            || command === page.actionCommand)) {
                    page.actionRunning = false
                    page.actionRequestId = ""
                    page.actionRejected = event.ok === false
                    page.actionFeedback = String(event.message
                            || (page.actionRejected ? "组件操作失败。" : "组件操作已完成。"))
                    page.actionCommand = ""
                }
                return
            }
            if (type === "toast" && page.actionRequestId.length > 0
                    && (!requestId || requestId === page.actionRequestId
                        || command === page.actionCommand)) {
                const failed = String(event.severity || "") !== "info"
                page.actionRunning = false
                page.actionRequestId = ""
                page.actionCommand = ""
                page.actionRejected = failed
                page.actionFeedback = String(event.message
                        || (failed ? "组件操作失败。" : "组件操作已完成。"))
                return
            }
            if (page.refreshRequestId && event.type === "toast"
                    && (command === "components.refresh" || matchesRefresh)) {
                page.refreshRequestId = ""
                page.refreshError = String(event.severity || "") === "info"
                        ? "" : String(event.message || "组件检测失败，请刷新重试。")
                if (page.hasDataOverride) page.dataLoading = false
            }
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

            CjPageHeader {
                Layout.fillWidth: true
                theme: page.theme
                title: page.copy[page.component] ? page.copy[page.component].title : "组件管理"
                description: page.copy[page.component] ? page.copy[page.component].description : ""
            }

            CjSectionTabs {
                Layout.fillWidth: true
                theme: page.theme
                items: page.tabs
                current: page.component
                onSelected: function(id) { page.navigate(id) }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: page.currentData.error || page.refreshError || page.currentData.loading
                         || page.catalogUnavailable || page.actionFeedback.length > 0
                Layout.preferredHeight: visible ? statusColumn.implicitHeight + 22 : 0
                radius: 10
                color: page.actionRejected ? page.theme.dangerSoft : page.theme.panelRaised
                border.color: page.actionRejected ? page.theme.danger : page.theme.border
                border.width: 1
                ColumnLayout {
                    id: statusColumn
                    anchors.fill: parent
                    anchors.margins: 11
                    spacing: 3
                    Text {
                        Layout.fillWidth: true
                        visible: page.currentData.loading === true
                        text: "正在更新检测与版本目录，已有缓存继续显示。"
                        color: page.theme.textMuted
                        font.pixelSize: 11
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: !!page.currentData.error
                        text: page.currentData.error ? "加载失败：" + page.currentData.error + "。请点击“刷新列表”重试。" : ""
                        color: page.theme.danger
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: page.refreshError.length > 0
                        text: page.refreshError.length > 0 ? "加载失败：" + page.refreshError : ""
                        color: page.theme.danger
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: page.catalogUnavailable
                        text: page.options.length > 0
                              ? "当前没有可用的组件版本目录，历史选项仅供查看。"
                              : "当前没有可用的组件版本目录；已检测并显示当前环境版本。"
                        color: page.theme.textMuted
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: page.actionFeedback.length > 0
                        text: page.actionFeedback
                        color: page.actionRejected ? page.theme.danger : page.theme.success
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text {
                            Layout.fillWidth: true
                            text: page.componentSummary()
                            color: page.theme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }
                        Text {
                            Layout.fillWidth: true
                            text: page.blockReason.length > 0 ? page.blockReason
                                  : "检测与版本目录已就绪，可执行安装或切换。"
                            color: page.blockReason.length > 0 ? page.theme.textMuted : page.theme.success
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                        }
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "恢复前一环境"
                        enabled: page.canRollback && !page.actionRunning && !page.refreshing
                        onClicked: page.rollbackComponents()
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: page.refreshing ? "刷新中…" : "刷新列表"
                        enabled: !!page.launcherState.environment
                                 && !!page.launcherState.currentProfileId
                                 && !page.refreshing && !page.actionRunning
                        onClicked: page.refreshComponent()
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                Layout.preferredHeight: page.component === "torch" ? 400 : 440
                theme: page.theme

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    Text {
                        text: page.component === "torch" ? "CUDA 版本" : "可选版本"
                        color: page.theme.text
                        font.family: "Segoe UI"
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        text: page.options.length + " 项"
                        color: page.theme.textMuted
                        font.pixelSize: 11
                    }
                }

                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                CjEmptyState {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 280
                    visible: page.options.length === 0
                    theme: page.theme
                    title: page.componentError ? "获取版本失败"
                           : page.currentData.loading ? "正在加载检测与可用版本。"
                           : page.currentData.hasCatalog ? "无适用版本。"
                           : "当前没有可用的组件版本目录。"
                    detail: page.componentError
                }

                ListView {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 280
                    visible: page.options.length > 0
                    clip: true
                    spacing: 6
                    model: page.options
                    boundsBehavior: Flickable.StopAtBounds

                    delegate: Rectangle {
                        id: optionRow
                        required property var modelData
                        required property int index
                        readonly property bool current: page.isCurrentOption(modelData)
                        width: ListView.view.width
                        height: 54
                        radius: 8
                        color: page.selectedOptionId === modelData.id ? page.theme.accentSoft : page.theme.panelRaised
                        border.color: page.selectedOptionId === modelData.id ? page.theme.borderStrong : page.theme.border
                        border.width: 1

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: page.actionRunning ? Qt.ArrowCursor : Qt.PointingHandCursor
                            enabled: !page.actionRunning
                            onClicked: page.selectedOptionId = String(optionRow.modelData.id || "")
                        }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 10
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: page.component === "torch"
                                          ? "CUDA " + String(optionRow.modelData.cuda || "")
                                          : String(optionRow.modelData.version || "")
                                    color: page.theme.text
                                    font.family: page.component === "torch" ? "Cascadia Mono" : "Segoe UI"
                                    font.pixelSize: 12
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: page.component !== "torch"
                                    text: [String(optionRow.modelData.detail || ""), String(optionRow.modelData.source || "")]
                                          .filter(Boolean).join(" · ") || "—"
                                    color: page.theme.textMuted
                                    font.pixelSize: 10
                                    elide: Text.ElideRight
                                }
                            }
                            Text {
                                visible: optionRow.current
                                text: "当前"
                                color: page.theme.accent
                                font.pixelSize: 11
                            }
                            CjButton {
                                theme: page.theme
                                compact: true
                                tone: optionRow.current ? "ghost" : "outline"
                                text: optionRow.current ? "当前" : (page.component === "torch" ? "安装" : "安装 / 切换")
                                enabled: page.ready && !optionRow.current
                                         && !!optionRow.modelData.id && !page.actionRunning
                                         && !page.refreshing
                                onClicked: page.installOption(optionRow.modelData)
                            }
                        }
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "环境详情"

                Text {
                    Layout.fillWidth: true
                    text: page.copy[page.component] ? page.copy[page.component].description : ""
                    color: page.theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
                Text {
                    Layout.fillWidth: true
                    text: page.currentData.error ? "加载失败：" + page.currentData.error + "。保留有效缓存，请点击刷新 / 重试。"
                          : page.detected ? "最近检测（缓存）：" + String(page.currentData.detectedAt || "")
                          : "检测尚未完成，不能作为当前安装状态。"
                    color: page.currentData.error ? page.theme.danger : page.theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
                GridLayout {
                    Layout.fillWidth: true
                    visible: page.detected
                    columns: 2
                    columnSpacing: 16
                    rowSpacing: 7
                    Repeater {
                        model: page.detectionRows()
                        delegate: Item {
                            id: detectionRow
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.columnSpan: 2
                            implicitHeight: rowGrid.implicitHeight
                            GridLayout {
                                id: rowGrid
                                anchors.left: parent.left
                                anchors.right: parent.right
                                columns: 2
                                columnSpacing: 16
                                Text {
                                    Layout.preferredWidth: 150
                                    text: String(detectionRow.modelData[0] || "")
                                    color: page.theme.textMuted
                                    font.pixelSize: 11
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: String(detectionRow.modelData[1] || "未检测到")
                                    color: page.theme.text
                                    font.pixelSize: 11
                                    wrapMode: Text.WrapAnywhere
                                }
                            }
                        }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: page.detected && page.warnings.length > 0
                    text: page.warnings.join("\n")
                    color: page.theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }
        }
    }
}
