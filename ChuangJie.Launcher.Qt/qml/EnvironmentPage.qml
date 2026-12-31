pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Dialogs 6.12
import QtQuick.Layouts 6.12

Item {
    id: page
    objectName: "environmentPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string currentRoute: "environment"
    property bool active: false
    signal navigate(string route)
    signal notify(string message)

    property string comfyPath: ""
    property string pythonPath: ""
    property string gitPath: "git"
    property string dirtyField: ""
    property string savedEditId: ""
    property string savedProfileId: ""
    property var savedPaths: ({})
    property string environmentFeedback: ""
    property bool environmentRejected: false
    property string environmentAction: ""
    property string environmentRequestId: ""
    property bool environmentChecking: false
    property bool environmentCreating: false
    property bool environmentTestingMirror: false
    property bool environmentExporting: false
    property bool packagesLoading: false
    property string packagesRequestId: ""
    property string packagesOperation: ""
    property string packagesFeedback: ""
    property bool packagesRejected: false
    property string packagesOverrideProfile: ""
    property var packagesOverride: []
    property bool hasPackagesOverride: false
    property string diagnosticsProfile: ""
    property var diagnosticsOverride: []
    property bool hasDiagnosticsOverride: false
    property bool waitingForCreatedProfile: false
    property string createdProfileId: ""
    property string createFeedback: ""
    property bool createRejected: false

    property string newName: "ComfyUI 独立环境"
    property string newPath: ""
    property string seedPython: ""
    property string newGit: "git"
    property string repository: "https://github.com/Comfy-Org/ComfyUI.git"
    property string packageSearch: ""
    property string packageName: ""
    property string torchIndex: "https://download.pytorch.org/whl/cu128"
    property string torchVersion: ""

    readonly property var tabs: [
        { "id": "versions", "label": "ComfyUI 内核" },
        { "id": "environment", "label": "环境设置" },
        { "id": "python", "label": "Python" },
        { "id": "torch", "label": "CUDA" },
        { "id": "git", "label": "Git" }
    ]
    readonly property bool blocked: launcherState.environmentBlocked
    readonly property bool environmentBusy: environmentChecking || environmentCreating
                                                  || environmentTestingMirror || environmentExporting
    readonly property bool environmentControlsEnabled: !blocked && !environmentBusy
    readonly property bool canCreate: !blocked && newName.trim().length > 0
                                      && newPath.trim().length > 0 && repository.trim().length > 0
    readonly property string environmentKey: JSON.stringify([
        String(launcherState.currentProfileId || ""),
        launcherState.environment ? String(launcherState.environment.comfyPath || "") : "",
        launcherState.environment ? String(launcherState.environment.pythonPath || "") : "",
        launcherState.environment ? String(launcherState.environment.gitPath || "") : ""
    ])
    readonly property var diagnostics: hasDiagnosticsOverride
                                        && diagnosticsProfile === String(launcherState.currentProfileId || "")
                                        ? diagnosticsOverride : launcherState.diagnostics
    readonly property var packageSource: hasPackagesOverride
                                         && packagesOverrideProfile === launcherState.currentProfileId
                                         ? packagesOverride : (launcherState.packages || [])
    readonly property var filteredPackages: {
        const term = String(packageSearch || "").trim().toLowerCase()
        const source = packageSource
        if (!term) return source
        return source.filter(function(item) {
            return String(item.name || "").toLowerCase().indexOf(term) >= 0
        })
    }
    readonly property var profileChoices: {
        const result = []
        const profiles = launcherState.profiles || []
        for (let index = 0; index < profiles.length; ++index) {
            result.push(String(profiles[index].name || profiles[index].id || "未命名环境"))
        }
        return result.length > 0 ? result : ["请添加环境"]
    }
    readonly property int currentProfileIndex: {
        const profiles = launcherState.profiles || []
        for (let index = 0; index < profiles.length; ++index) {
            if (String(profiles[index].id || "") === String(launcherState.currentProfileId || "")) return index
        }
        return 0
    }

    function syncAuthoritativePaths(force) {
        const environment = launcherState.environment
        const nextComfy = environment ? String(environment.comfyPath || "") : ""
        const nextPython = environment ? String(environment.pythonPath || "") : ""
        const nextGit = environment && environment.gitPath ? String(environment.gitPath) : "git"
        if (force || dirtyField !== "comfyPath") comfyPath = nextComfy
        if (force || dirtyField !== "pythonPath") pythonPath = nextPython
        if (force || dirtyField !== "gitPath") gitPath = nextGit
        if (force) dirtyField = ""
    }
    function markDirty(field) {
        dirtyField = field
        environmentFeedback = ""
        environmentRejected = false
    }
    function nextRequestId(prefix) {
        return prefix + "-" + Date.now() + "-" + Math.floor(Math.random() * 1000000000)
    }
    function resetEnvironmentState() {
        const keepCreateSuccess = createdProfileId.length > 0
                && createdProfileId === String(launcherState.currentProfileId || "")
        environmentAction = ""
        environmentRequestId = ""
        environmentChecking = false
        environmentCreating = false
        environmentTestingMirror = false
        environmentExporting = false
        environmentFeedback = ""
        environmentRejected = false
        packagesLoading = false
        packagesRequestId = ""
        packagesOperation = ""
        packagesFeedback = ""
        packagesRejected = false
        packagesOverrideProfile = ""
        packagesOverride = []
        hasPackagesOverride = false
        diagnosticsProfile = ""
        diagnosticsOverride = []
        hasDiagnosticsOverride = false
        savedEditId = ""
        savedProfileId = ""
        savedPaths = ({})
        if (!keepCreateSuccess) {
            createFeedback = ""
            createRejected = false
        }
        waitingForCreatedProfile = false
        createdProfileId = ""
        syncAuthoritativePaths(true)
    }
    function finishCreateSuccess(profileId) {
        createdProfileId = String(profileId || "")
        waitingForCreatedProfile = createdProfileId.length === 0
        createRejected = false
        createFeedback = "独立环境已创建并切换。"
    }
    function sendEnvironmentCommand(command, payload, label, allowBusy) {
        if (blocked || (environmentBusy && allowBusy !== true)) return false
        const requestId = nextRequestId(command.replace(".", "-"))
        environmentAction = command
        environmentRequestId = requestId
        environmentFeedback = ""
        environmentRejected = false
        const request = Object.assign({ "requestId": requestId }, payload || ({}))
        if (launcherState.currentProfileId.length > 0 && request.profileId === undefined
                && command !== "environment.add" && command !== "environment.create") {
            request.profileId = launcherState.currentProfileId
        }
        const accepted = adapter.sendCommand(command, request)
        if (!accepted) {
            environmentRequestId = ""
            environmentAction = ""
            environmentRejected = true
            environmentFeedback = label + "未能提交。"
        }
        return accepted
    }
    function checkEnvironment() {
        if (!launcherState.environment || !launcherState.currentProfileId) {
            environmentRejected = true
            environmentFeedback = "请先添加或选择 ComfyUI 环境。"
            return
        }
        if (blocked || environmentBusy) return
        environmentChecking = true
        if (!sendEnvironmentCommand("environment.check", {}, "环境检查", true))
            environmentChecking = false
    }
    function exportSnapshot() {
        if (blocked || environmentBusy) return
        if (!launcherState.environment || !launcherState.currentProfileId) {
            environmentRejected = true
            environmentFeedback = "请先添加或选择 ComfyUI 环境。"
            return
        }
        snapshotSaveDialog.open()
    }
    function sendExportSnapshot(fileUrl) {
        const destination = String(fileUrl || "").trim()
        if (!destination.length) return
        if (blocked || environmentBusy) return
        environmentExporting = true
        if (!sendEnvironmentCommand("environment.exportSnapshot", {
            "destination": destination,
            "snapshotPath": destination
        }, "导出快照", true)) environmentExporting = false
    }
    function createEnvironment() {
        if (blocked || environmentBusy) return
        if (!canCreate) {
            createRejected = true
            createFeedback = !newName.trim() ? "请输入环境名称。"
                           : !newPath.trim() ? "请输入安装目录。"
                           : "请输入 ComfyUI 仓库地址。"
            return
        }
        environmentCreating = true
        createdProfileId = ""
        createFeedback = ""
        createRejected = false
        const requestId = nextRequestId("environment-create")
        environmentRequestId = requestId
        environmentAction = "environment.create"
        const accepted = adapter.sendCommand("environment.create", {
            "name": newName.trim(),
            "path": newPath.trim(),
            "python": seedPython.trim(),
            "git": newGit.trim(),
            "repository": repository.trim(),
            "requestId": requestId
        })
        if (!accepted) {
            environmentCreating = false
            environmentRequestId = ""
            environmentAction = ""
            createRejected = true
            createFeedback = "新建环境请求未能提交。"
        }
    }
    function testMirror() {
        if (blocked || environmentBusy) return
        environmentTestingMirror = true
        if (!sendEnvironmentCommand("environment.testMirror", {}, "镜像测试", true))
            environmentTestingMirror = false
    }
    function packagesCommand(command, payload) {
        if (blocked) return
        const requestId = nextRequestId(command.replace(/\./g, "-"))
        packagesRequestId = requestId
        packagesOperation = command
        packagesFeedback = ""
        packagesRejected = false
        const request = Object.assign({
            "requestId": requestId,
            "profileId": launcherState.currentProfileId
        }, payload || ({}))
        if (!adapter.sendCommand(command, request)) {
            packagesRequestId = ""
            packagesOperation = ""
            packagesRejected = true
            packagesFeedback = "软件包操作未能提交。"
            packagesLoading = false
        }
    }
    function saveEnvironment() {
        if (blocked || !launcherState.currentProfileId) return
        const editId = "env-" + Date.now() + "-" + Math.floor(Math.random() * 1000000000)
        savedEditId = editId
        savedProfileId = String(launcherState.currentProfileId || "")
        savedPaths = ({ "comfyPath": comfyPath, "pythonPath": pythonPath, "gitPath": gitPath })
        environmentFeedback = ""
        environmentRejected = false
        const payload = {
            "comfyPath": comfyPath,
            "pythonPath": pythonPath,
            "gitPath": gitPath,
            "rootPath": launcherState.environment ? String(launcherState.environment.rootPath || "") : "",
            "profileId": launcherState.currentProfileId,
            "editId": editId
        }
        if (!adapter.sendCommand("environment.save", payload)) {
            savedEditId = ""
            environmentRejected = true
            environmentFeedback = "环境路径未能提交。"
        }
    }
    function normalizedPackage(value) {
        const match = String(value || "").trim().match(/^[A-Za-z0-9_.-]+/)
        return match ? match[0].toLowerCase().replace(/_/g, "-") : ""
    }
    function packageAction(action, value) {
        if (blocked || packagesLoading) return
        const normalized = normalizedPackage(value)
        if (["torch", "torchvision", "torchaudio"].indexOf(normalized) >= 0) {
            navigate("torch")
            notify("PyTorch 配套依赖由 CUDA 页面管理。")
            return
        }
        if (["pip", "setuptools", "wheel"].indexOf(normalized) >= 0) {
            notify("环境基础工具由启动器管理。")
            return
        }
        const trimmed = String(value || "").trim()
        if (!trimmed) {
            notify("请输入包名或版本。")
            return
        }
        if (!/^[A-Za-z0-9][A-Za-z0-9._-]*(?:==[A-Za-z0-9][A-Za-z0-9.!+_-]*)?$/.test(trimmed)) {
            notify("请输入单个包名或 name==version，不支持命令参数。")
            return
        }
        packagesLoading = true
        packagesCommand(action === "uninstall" ? "packages.uninstall" : "packages.install",
                        { "package": trimmed })
    }

    function refreshPackages() {
        if (blocked || packagesLoading) return
        packagesLoading = true
        packagesCommand("packages.refresh")
    }
    function runPackagesCommand(command, payload, feedback) {
        if (blocked || packagesLoading) return
        packagesLoading = true
        packagesFeedback = feedback || ""
        packagesRejected = false
        packagesCommand(command, payload)
    }
    function installLocalWheel() {
        if (blocked || packagesLoading) return
        wheelOpenDialog.open()
    }
    function sendLocalWheel(fileUrl) {
        const path = String(fileUrl || "").trim()
        if (!path.length) return
        runPackagesCommand("packages.installWheel", { "path": path, "wheelPath": path }, "")
    }

    onActiveChanged: if (active) { syncAuthoritativePaths(true); if (launcherState.environment && !blocked) refreshPackages() }
    Component.onCompleted: { syncAuthoritativePaths(true); if (active && launcherState.environment && !blocked) refreshPackages() }
    onEnvironmentKeyChanged: {
        if (waitingForCreatedProfile) {
            waitingForCreatedProfile = false
            resetEnvironmentState()
            createdProfileId = String(launcherState.currentProfileId || "")
            createRejected = false
            createFeedback = "独立环境已创建并切换。"
        } else {
            resetEnvironmentState()
        }
        if (active && launcherState.environment && !blocked) Qt.callLater(refreshPackages)
    }

    Connections {
        target: page.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            const command = String(event.command || "")
            const requestId = String(event.requestId || "")
            const eventProfile = String(event.profileId || "")
            const profileMatches = !eventProfile
                    || eventProfile === String(page.launcherState.currentProfileId || "")
            const matchesEnvironment = page.environmentRequestId.length > 0
                    && requestId === page.environmentRequestId
            const matchesPackages = page.packagesRequestId.length > 0
                    && requestId === page.packagesRequestId
            if (!profileMatches && type !== "environmentCreated") return
            if (type === "environmentSelected" && page.savedEditId.length > 0) {
                page.savedEditId = ""
                page.savedProfileId = ""
                page.savedPaths = ({})
            }
            if (type === "diagnostics" && page.environmentAction === "environment.check") {
                if (requestId && !matchesEnvironment) return
                if (!requestId && command && command !== "environment.check") return
                const items = page.launcherState.asList(event.items)
                page.diagnosticsOverride = items
                page.diagnosticsProfile = String(page.launcherState.currentProfileId || "")
                page.hasDiagnosticsOverride = true
                const failed = items.filter(function(item) { return item && item.passed !== true }).length
                const rejected = event.ok === false || failed > 0
                page.environmentChecking = false
                page.environmentAction = ""
                page.environmentRequestId = ""
                page.environmentRejected = rejected
                page.environmentFeedback = event.ok === false
                        ? String(event.message || "环境检查失败。")
                        : failed > 0
                          ? "环境检查完成，发现 " + failed + " 项需要处理。"
                          : String(event.message || "环境检查通过。")
                return
            }
            if (type === "environmentCreated"
                    && (page.environmentCreating || page.environmentAction === "environment.create")
                    && (!requestId || requestId === page.environmentRequestId)
                    && (!command || command === "environment.create")) {
                page.environmentCreating = false
                page.environmentAction = ""
                page.environmentRequestId = ""
                if (event.ok === false) {
                    page.createRejected = true
                    page.createFeedback = String(event.message || "新建环境失败。")
                } else {
                    page.finishCreateSuccess(event.profileId
                            || (event.profile && event.profile.id) || "")
                }
                return
            }
            if (type === "environmentSnapshot"
                    && page.environmentAction === "environment.exportSnapshot"
                    && (!requestId || matchesEnvironment)
                    && (!command || command === "environment.exportSnapshot")) {
                page.environmentExporting = false
                page.environmentAction = ""
                page.environmentRequestId = ""
                page.environmentRejected = event.ok === false
                page.environmentFeedback = event.ok === false
                        ? String(event.message || "环境快照导出失败。")
                        : event.snapshotPath
                          ? "环境快照已导出：" + String(event.snapshotPath)
                          : String(event.message || "环境快照已导出。")
                return
            }
            if (type === "mirrorResults" || type === "mirrorDone") {
                if (page.environmentAction !== "environment.testMirror"
                        || (requestId && !matchesEnvironment)
                        || (!requestId && command && command !== "environment.testMirror")) return
                if (type === "mirrorResults" && event.ok !== false && event.done !== true) {
                    page.environmentFeedback = String(event.message || "正在测试镜像源…")
                    return
                }
                page.environmentTestingMirror = false
                page.environmentAction = ""
                page.environmentRequestId = ""
                const message = String(event.message || event.detail || "")
                page.environmentRejected = event.ok === false
                page.environmentFeedback = message.length > 0 ? message : "镜像源测试完成。"
                return
            }
            if (type === "toast" && page.packagesLoading
                    && (matchesPackages
                        || (command === page.packagesOperation
                            && (!requestId || requestId === page.packagesRequestId)))) {
                const failed = String(event.severity || "") !== "info"
                page.packagesLoading = false
                page.packagesRejected = failed
                page.packagesFeedback = String(event.message
                        || (failed ? "软件包操作失败。" : "软件包操作已完成。"))
                page.packagesRequestId = ""
                page.packagesOperation = ""
                return
            }
            if (type === "packages" || type === "packageResult") {
                const hasList = event.packages !== undefined && event.packages !== null
                if (!page.packagesLoading) {
                    if (type === "packages" && hasList && profileMatches
                            && (!command || command.startsWith("packages.")
                                || command === "patches.update")) {
                        page.packagesOverride = page.launcherState.asList(event.packages)
                        page.packagesOverrideProfile = page.launcherState.currentProfileId
                        page.hasPackagesOverride = true
                    }
                    return
                }
                if (requestId && !matchesPackages) return
                if (!requestId && command && command !== page.packagesOperation) return
                const failed = event.ok === false
                if (hasList) {
                    page.packagesOverride = page.launcherState.asList(event.packages)
                    page.packagesOverrideProfile = page.launcherState.currentProfileId
                    page.hasPackagesOverride = true
                }
                const isMutation = page.packagesOperation.startsWith("packages.install")
                        || page.packagesOperation.startsWith("packages.uninstall")
                if (type === "packageResult" || !isMutation) {
                    page.packagesLoading = false
                    page.packagesRejected = failed
                    page.packagesRequestId = ""
                    page.packagesFeedback = failed
                            ? String(event.message || "软件包操作失败。")
                            : page.packagesOperation === "packages.refresh"
                              ? String(event.message || "软件包列表已更新。")
                              : String(event.message || "软件包操作已完成。")
                    page.packagesOperation = ""
                }
                return
            }
            if (type === "toast" && page.environmentRequestId.length > 0
                    && (!requestId || matchesEnvironment)
                    && (!command || command === page.environmentAction)) {
                if (String(event.severity || "") === "info") {
                    if (command === page.environmentAction || matchesEnvironment) {
                        page.environmentChecking = false
                        page.environmentCreating = false
                        page.environmentTestingMirror = false
                        page.environmentExporting = false
                        page.environmentAction = ""
                        page.environmentRequestId = ""
                    }
                    return
                }
                const failedCreate = page.environmentAction === "environment.create"
                page.environmentChecking = false
                page.environmentCreating = false
                page.environmentTestingMirror = false
                page.environmentExporting = false
                page.environmentAction = ""
                page.environmentRequestId = ""
                page.environmentRejected = true
                page.environmentFeedback = String(event.message || "当前环境操作失败。")
                if (failedCreate) {
                    page.createRejected = true
                    page.createFeedback = String(event.message || "新建环境失败。")
                }
                return
            }
            if (type === "environmentSaved" && page.savedEditId.length > 0
                    && event.editId === page.savedEditId
                    && (!event.profileId || String(event.profileId) === page.savedProfileId)) {
                const paths = event.paths && typeof event.paths === "object" ? event.paths : ({})
                if (paths.comfyPath !== undefined && page.savedPaths.comfyPath === page.comfyPath)
                    page.comfyPath = String(paths.comfyPath)
                if (paths.pythonPath !== undefined && page.savedPaths.pythonPath === page.pythonPath)
                    page.pythonPath = String(paths.pythonPath)
                if (paths.gitPath !== undefined && page.savedPaths.gitPath === page.gitPath)
                    page.gitPath = String(paths.gitPath)
                page.savedEditId = ""
                page.dirtyField = ""
                page.environmentRejected = false
                page.environmentFeedback = "环境路径已保存。"
            } else if (type === "environmentRejected" && page.savedEditId.length > 0
                       && (!event.editId || event.editId === page.savedEditId)) {
                page.savedEditId = ""
                page.environmentRejected = true
                page.environmentFeedback = String(event.message || "环境路径保存失败，草稿已保留。")
            } else if (type === "toast" && page.savedEditId.length > 0
                       && (!command || command === "environment.save")
                       && ["unsupported_command", "invalid_payload", "identity_mismatch",
                           "environment_switching"].indexOf(String(event.code || "")) >= 0) {
                page.savedEditId = ""
                page.environmentRejected = true
                page.environmentFeedback = String(event.message || "当前宿主未接受环境路径保存请求。")
            }
        }
    }

    FileDialog {
        id: snapshotSaveDialog
        title: "导出环境配置快照"
        fileMode: FileDialog.SaveFile
        nameFilters: ["JSON 配置快照 (*.json)"]
        defaultSuffix: "json"
        onAccepted: page.sendExportSnapshot(selectedFile)
    }

    FileDialog {
        id: wheelOpenDialog
        title: "选择本地 Python Wheel"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Python Wheel (*.whl)"]
        onAccepted: page.sendLocalWheel(selectedFile)
    }

    ScrollView {
        id: pageScroll
        anchors.fill: parent
        anchors.leftMargin: 22
        anchors.rightMargin: 22
        anchors.topMargin: 12
        clip: true
        contentWidth: pageScroll.availableWidth
        ScrollBar.vertical.policy: ScrollBar.AsNeeded

        ColumnLayout {
            width: pageScroll.availableWidth
            spacing: 14

            CjSectionTabs {
                Layout.preferredWidth: 490
                theme: page.theme
                items: page.tabs
                current: "environment"
                onSelected: function(id) { page.navigate(id) }
            }

            CjPageHeader {
                Layout.fillWidth: true
                theme: page.theme
                scenery: true
                title: "环境维护"
                description: "管理 ComfyUI 安装、内核依赖和 Python 软件包。"
            }

            Rectangle {
                Layout.fillWidth: true
                visible: page.environmentFeedback.length > 0 || page.diagnostics.length > 0
                Layout.preferredHeight: visible ? feedbackColumn.implicitHeight + 24 : 0
                radius: 11
                color: page.environmentRejected ? page.theme.dangerSoft : page.theme.panelRaised
                border.color: page.environmentRejected ? page.theme.danger : page.theme.border
                border.width: 1
                ColumnLayout {
                    id: feedbackColumn
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 4
                    Text {
                        Layout.fillWidth: true
                        visible: page.environmentFeedback.length > 0
                        text: page.environmentFeedback
                        color: page.environmentRejected ? page.theme.danger : page.theme.text
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                    Repeater {
                        model: page.diagnostics
                        delegate: Text {
                            required property var modelData
                            Layout.fillWidth: true
                            text: (modelData.passed ? "✓ " : "! ") + String(modelData.name || "") + "：" + String(modelData.detail || "")
                            color: modelData.passed ? page.theme.success : page.theme.danger
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "当前环境"
                description: "选择活动环境，或保存当前环境的 ComfyUI、Python 与 Git 路径。"

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    CjComboBox {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 260
                        theme: page.theme
                        model: page.profileChoices
                        currentIndex: page.currentProfileIndex
                        enabled: page.environmentControlsEnabled
                                 && page.launcherState.profiles.length > 0
                        onActivated: function(index) {
                            if (index >= 0 && index < page.launcherState.profiles.length)
                                page.adapter.sendCommand("environment.select", { "id": page.launcherState.profiles[index].id })
                        }
                    }
                    CjButton {
                        theme: page.theme
                        text: page.environmentChecking ? "正在检查…" : "检查环境"
                        enabled: page.environmentControlsEnabled
                                 && !!page.launcherState.environment
                                 && !!page.launcherState.currentProfileId
                        onClicked: page.checkEnvironment()
                    }
                    CjButton {
                        theme: page.theme
                        text: "添加环境"
                        enabled: !page.environmentBusy && !page.launcherState.taskBusy
                                 && !page.launcherState.running
                                 && page.launcherState.launchState !== "Starting" && page.launcherState.launchState !== "Stopping"
                        onClicked: page.adapter.sendCommand("environment.add")
                    }
                    CjButton {
                        theme: page.theme
                        destructive: true
                        text: "移除环境配置"
                        enabled: page.environmentControlsEnabled
                                 && !!page.launcherState.currentProfileId
                        onClicked: page.adapter.sendCommand("environment.remove", { "profileId": page.launcherState.currentProfileId })
                    }
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 12
                    rowSpacing: 9

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        spacing: 5
                        Text { text: "ComfyUI 目录"; color: page.theme.text; font.pixelSize: 12 }
                        CjTextField {
                            Layout.fillWidth: true
                            theme: page.theme
                            text: page.comfyPath
                            enabled: !page.blocked
                            placeholderText: "ComfyUI 根目录"
                            Accessible.name: "ComfyUI 目录"
                            onTextEdited: { page.comfyPath = text; page.markDirty("comfyPath") }
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        spacing: 5
                        Text { text: "Python 解释器"; color: page.theme.text; font.pixelSize: 12 }
                        CjTextField {
                            Layout.fillWidth: true
                            theme: page.theme
                            text: page.pythonPath
                            enabled: !page.blocked
                            placeholderText: "python.exe"
                            Accessible.name: "Python 解释器"
                            onTextEdited: { page.pythonPath = text; page.markDirty("pythonPath") }
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        spacing: 5
                        Text { text: "Git 程序"; color: page.theme.text; font.pixelSize: 12 }
                        CjTextField {
                            Layout.fillWidth: true
                            theme: page.theme
                            text: page.gitPath
                            enabled: !page.blocked
                            placeholderText: "git"
                            Accessible.name: "Git 程序"
                            onTextEdited: { page.gitPath = text; page.markDirty("gitPath") }
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    CjButton {
                        theme: page.theme
                        tone: "primary"
                        text: "保存环境路径"
                        enabled: page.environmentControlsEnabled
                                 && page.dirtyField.length > 0
                                 && page.comfyPath.trim().length > 0
                                 && page.pythonPath.trim().length > 0
                        onClicked: page.saveEnvironment()
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: page.dirtyField.length > 0
                        text: "路径有未保存修改。"
                        color: page.theme.accent
                        font.pixelSize: 11
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "创建全新独立环境"
                description: "启动器将在指定目录安装独立 ComfyUI、Python 虚拟环境与必要依赖。"

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 12
                    rowSpacing: 9
                    Text { text: "环境名称"; color: page.theme.textMuted; font.pixelSize: 11 }
                    CjTextField {
                        Layout.fillWidth: true
                        theme: page.theme
                        text: page.newName
                        enabled: !page.environmentBusy
                        placeholderText: "环境名称"
                        Accessible.name: "环境名称"
                        onTextEdited: { page.newName = text; page.createRejected = false; page.createFeedback = "" }
                    }
                    Text { text: "安装目录"; color: page.theme.textMuted; font.pixelSize: 11 }
                    CjTextField {
                        Layout.fillWidth: true
                        theme: page.theme
                        text: page.newPath
                        enabled: !page.environmentBusy
                        placeholderText: "目标安装目录"
                        Accessible.name: "安装目录"
                        onTextEdited: { page.newPath = text; page.createRejected = false; page.createFeedback = "" }
                    }
                    Text { text: "基础 Python"; color: page.theme.textMuted; font.pixelSize: 11 }
                    CjTextField {
                        Layout.fillWidth: true
                        theme: page.theme
                        text: page.seedPython
                        enabled: !page.environmentBusy
                        placeholderText: "可选"
                        Accessible.name: "基础 Python"
                        onTextEdited: page.seedPython = text
                    }
                    Text { text: "Git 程序"; color: page.theme.textMuted; font.pixelSize: 11 }
                    CjTextField {
                        Layout.fillWidth: true
                        theme: page.theme
                        text: page.newGit
                        enabled: !page.environmentBusy
                        placeholderText: "git"
                        Accessible.name: "新环境 Git 程序"
                        onTextEdited: page.newGit = text
                    }
                    Text { text: "ComfyUI 仓库"; color: page.theme.textMuted; font.pixelSize: 11 }
                    CjTextField {
                        Layout.fillWidth: true
                        theme: page.theme
                        text: page.repository
                        enabled: !page.environmentBusy
                        placeholderText: "ComfyUI Git 仓库地址"
                        Accessible.name: "ComfyUI 仓库"
                        onTextEdited: { page.repository = text; page.createRejected = false; page.createFeedback = "" }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: page.createFeedback.length > 0
                    text: page.createFeedback
                    color: page.createRejected ? page.theme.danger : page.theme.success
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
                RowLayout {
                    Layout.fillWidth: true
                    Item { Layout.fillWidth: true }
                    CjButton {
                        theme: page.theme
                        tone: "primary"
                        text: page.environmentCreating ? "正在创建…" : "创建独立环境"
                        enabled: page.canCreate && !page.environmentBusy
                        onClicked: page.createEnvironment()
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "Python 软件包"

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    CjTextField {
                        Layout.fillWidth: true
                        theme: page.theme
                        compact: true
                        text: page.packageSearch
                        placeholderText: "搜索已安装软件包"
                        onTextEdited: page.packageSearch = text
                    }
                    CjTextField {
                        Layout.preferredWidth: 240
                        theme: page.theme
                        compact: true
                        text: page.packageName
                        placeholderText: "包名或 name==version"
                        Accessible.name: "要安装或卸载的软件包"
                        onTextEdited: page.packageName = text
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: page.packagesLoading ? "刷新中…" : "刷新列表"
                        enabled: !page.blocked && !page.packagesLoading && !page.environmentBusy
                        onClicked: page.refreshPackages()
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: page.environmentTestingMirror ? "测试中…" : "测试镜像源"
                        enabled: page.environmentControlsEnabled
                        onClicked: page.testMirror()
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "安装 / 指定版本"
                        enabled: !page.blocked && !page.packagesLoading && !page.environmentBusy
                                 && page.packageName.trim().length > 0
                        onClicked: page.packageAction("install", page.packageName)
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "卸载输入包"
                        enabled: !page.blocked && !page.packagesLoading && !page.environmentBusy
                                 && page.packageName.trim().length > 0
                        onClicked: page.packageAction("uninstall", page.packageName)
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "安装 requirements.txt"
                        enabled: !page.blocked && !page.packagesLoading && !page.environmentBusy
                        onClicked: page.runPackagesCommand("packages.installRequirements", {}, "")
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "安装内核依赖"
                        enabled: !page.blocked && !page.packagesLoading && !page.environmentBusy
                        onClicked: page.runPackagesCommand("packages.installCore", {}, "")
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "安装本地 Wheel"
                        enabled: !page.blocked && !page.packagesLoading && !page.environmentBusy
                        onClicked: page.installLocalWheel()
                    }
                }

                Text {
                    Layout.fillWidth: true
                    visible: page.packagesFeedback.length > 0
                    text: page.packagesFeedback
                    color: page.packagesRejected ? page.theme.danger : page.theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                Text {
                    Layout.fillWidth: true
                    visible: page.filteredPackages.length === 0
                    text: page.packagesLoading ? "正在读取当前环境的软件包…"
                          : page.packageSearch.length > 0 ? "没有匹配的软件包。"
                          : "当前环境没有已读取的软件包，请点击刷新列表。"
                    color: page.theme.textMuted
                    font.pixelSize: 12
                    horizontalAlignment: Text.AlignHCenter
                    topPadding: 16
                    bottomPadding: 16
                }

                ListView {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(300, Math.max(80, page.filteredPackages.length * 42))
                    visible: page.filteredPackages.length > 0
                    clip: true
                    spacing: 4
                    model: page.filteredPackages
                    boundsBehavior: Flickable.StopAtBounds

                    delegate: Rectangle {
                        id: packageRow
                        required property var modelData
                        width: ListView.view.width
                        height: 38
                        radius: 7
                        color: page.theme.panelRaised
                        border.color: page.theme.border
                        border.width: 1
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 8
                            spacing: 8
                            Text {
                                Layout.fillWidth: true
                                text: String(packageRow.modelData.name || "")
                                color: page.theme.text
                                font.family: "Cascadia Mono"
                                font.pixelSize: 11
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.preferredWidth: 150
                                text: String(packageRow.modelData.version || "")
                                color: page.theme.textMuted
                                font.family: "Cascadia Mono"
                                font.pixelSize: 11
                                elide: Text.ElideRight
                            }
                            CjButton {
                                theme: page.theme
                                compact: true
                                text: "卸载"
                                enabled: !page.blocked && !page.packagesLoading && !page.environmentBusy
                                onClicked: page.packageAction("uninstall", packageRow.modelData.name)
                            }
                        }
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "PyTorch 版本管理"
                description: "PyTorch 配套依赖请在 CUDA 页面按版本组合安装。"

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    CjComboBox {
                        Layout.preferredWidth: 230
                        theme: page.theme
                        model: ["NVIDIA CUDA 12.8", "NVIDIA CUDA 12.6", "CPU"]
                        onActivated: function(index) {
                            page.torchIndex = index === 1 ? "https://download.pytorch.org/whl/cu126"
                                             : index === 2 ? "https://download.pytorch.org/whl/cpu"
                                             : "https://download.pytorch.org/whl/cu128"
                        }
                    }
                    CjTextField {
                        Layout.fillWidth: true
                        theme: page.theme
                        text: page.torchVersion
                        placeholderText: "版本（可留空）"
                        onTextEdited: page.torchVersion = text
                    }
                    CjButton {
                        theme: page.theme
                        text: "安装 PyTorch"
                        enabled: !page.blocked && !page.packagesLoading && !page.environmentBusy
                        onClicked: {
                            page.runPackagesCommand("packages.installTorch", {
                                "indexUrl": page.torchIndex,
                                "version": page.torchVersion.trim()
                            }, "")
                            page.navigate("torch")
                        }
                    }
                }
            }
        }
    }
}
