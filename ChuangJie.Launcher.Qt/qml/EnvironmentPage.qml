pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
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
    readonly property var filteredPackages: {
        const term = String(packageSearch || "").trim().toLowerCase()
        const source = launcherState.packages || []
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
        if (!String(value || "").trim()) {
            notify("请输入包名或版本。")
            return
        }
        if (action === "uninstall") {
            adapter.sendCommand("packages.uninstall", { "package": String(value).trim(), "profileId": launcherState.currentProfileId })
        } else {
            adapter.sendCommand("packages.install", { "package": String(value).trim(), "profileId": launcherState.currentProfileId })
        }
    }

    onActiveChanged: if (active) { syncAuthoritativePaths(true); if (launcherState.environment && !blocked) adapter.sendCommand("packages.refresh") }
    Component.onCompleted: { syncAuthoritativePaths(true); if (active && launcherState.environment && !blocked) adapter.sendCommand("packages.refresh") }

    Connections {
        target: page.adapter
        function onCurrentProfileIdChanged() { page.syncAuthoritativePaths(true) }
        function onEventReceived(event) {
            const type = String(event.type || "")
            if (type === "environmentSaved" && event.editId === page.savedEditId
                    && String(event.profileId || "") === page.savedProfileId) {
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
            } else if (type === "environmentRejected" && event.editId === page.savedEditId) {
                page.savedEditId = ""
                page.environmentRejected = true
                page.environmentFeedback = String(event.message || "环境路径保存失败，草稿已保留。")
            } else if (type === "toast" && page.savedEditId.length > 0
                       && ["unsupported_command", "invalid_payload", "identity_mismatch",
                           "environment_switching"].indexOf(String(event.code || "")) >= 0) {
                page.savedEditId = ""
                page.environmentRejected = true
                page.environmentFeedback = String(event.message || "当前宿主未接受环境路径保存请求。")
            }
        }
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
                visible: page.environmentFeedback.length > 0 || page.launcherState.diagnostics.length > 0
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
                        model: page.launcherState.diagnostics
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
                        enabled: !page.blocked && page.launcherState.profiles.length > 0
                        onActivated: function(index) {
                            if (index >= 0 && index < page.launcherState.profiles.length)
                                page.adapter.sendCommand("environment.select", { "id": page.launcherState.profiles[index].id })
                        }
                    }
                    CjButton { theme: page.theme; text: "检查环境"; enabled: !page.blocked; onClicked: page.adapter.sendCommand("environment.check") }
                    CjButton {
                        theme: page.theme
                        text: "添加环境"
                        enabled: !page.launcherState.taskBusy && !page.launcherState.running
                                 && page.launcherState.launchState !== "Starting" && page.launcherState.launchState !== "Stopping"
                        onClicked: page.adapter.sendCommand("environment.add")
                    }
                    CjButton {
                        theme: page.theme
                        destructive: true
                        text: "移除环境配置"
                        enabled: !page.blocked && !!page.launcherState.currentProfileId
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
                        enabled: !page.blocked && page.dirtyField.length > 0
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
                    CjTextField { Layout.fillWidth: true; theme: page.theme; text: page.newName; onTextEdited: page.newName = text }
                    Text { text: "安装目录"; color: page.theme.textMuted; font.pixelSize: 11 }
                    CjTextField { Layout.fillWidth: true; theme: page.theme; text: page.newPath; placeholderText: "目标安装目录"; onTextEdited: page.newPath = text }
                    Text { text: "基础 Python"; color: page.theme.textMuted; font.pixelSize: 11 }
                    CjTextField { Layout.fillWidth: true; theme: page.theme; text: page.seedPython; placeholderText: "可选"; onTextEdited: page.seedPython = text }
                    Text { text: "Git 程序"; color: page.theme.textMuted; font.pixelSize: 11 }
                    CjTextField { Layout.fillWidth: true; theme: page.theme; text: page.newGit; onTextEdited: page.newGit = text }
                    Text { text: "ComfyUI 仓库"; color: page.theme.textMuted; font.pixelSize: 11 }
                    CjTextField { Layout.fillWidth: true; theme: page.theme; text: page.repository; onTextEdited: page.repository = text }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Item { Layout.fillWidth: true }
                    CjButton {
                        theme: page.theme
                        tone: "primary"
                        text: "创建独立环境"
                        enabled: !page.launcherState.taskBusy && !page.launcherState.running
                                 && page.launcherState.launchState !== "Starting" && page.launcherState.launchState !== "Stopping"
                        onClicked: page.adapter.sendCommand("environment.create", {
                            "name": page.newName,
                            "path": page.newPath,
                            "python": page.seedPython,
                            "git": page.newGit,
                            "repository": page.repository
                        })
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
                        onTextEdited: page.packageName = text
                    }
                    CjButton { theme: page.theme; compact: true; text: "刷新列表"; enabled: !page.blocked; onClicked: page.adapter.sendCommand("packages.refresh") }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "测试镜像源"
                        enabled: !page.blocked
                        onClicked: page.adapter.sendCommand("environment.testMirror")
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    CjButton { theme: page.theme; compact: true; text: "安装 / 指定版本"; enabled: !page.blocked; onClicked: page.packageAction("install", page.packageName) }
                    CjButton { theme: page.theme; compact: true; text: "卸载输入包"; enabled: !page.blocked; onClicked: page.packageAction("uninstall", page.packageName) }
                    CjButton { theme: page.theme; compact: true; text: "安装 requirements.txt"; enabled: !page.blocked; onClicked: page.adapter.sendCommand("packages.installRequirements") }
                    CjButton { theme: page.theme; compact: true; text: "安装内核依赖"; enabled: !page.blocked; onClicked: page.adapter.sendCommand("packages.installCore") }
                    CjButton { theme: page.theme; compact: true; text: "安装本地 Wheel"; enabled: !page.blocked; onClicked: page.adapter.sendCommand("packages.installWheel") }
                }

                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                Text {
                    Layout.fillWidth: true
                    visible: page.filteredPackages.length === 0
                    text: page.packageSearch.length > 0 ? "没有匹配的软件包。" : "当前环境没有已读取的软件包，请点击刷新列表。"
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
                                enabled: !page.blocked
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
                        enabled: !page.blocked
                        onClicked: {
                            page.adapter.sendCommand("packages.installTorch", {
                                "indexUrl": page.torchIndex,
                                "version": page.torchVersion,
                                "profileId": page.launcherState.currentProfileId
                            })
                            page.navigate("torch")
                        }
                    }
                }
            }
        }
    }
}
