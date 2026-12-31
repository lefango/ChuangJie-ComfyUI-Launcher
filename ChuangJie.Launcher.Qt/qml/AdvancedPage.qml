pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Item {
    id: page
    objectName: "advancedPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string currentRoute: "advanced"
    property bool active: false
    signal navigate(string route)
    signal notify(string message)

    property var extensionPages: []
    property string extensionRequestId: ""
    property string runningCommandId: ""
    property string cancelRequestId: ""
    property string extensionMessage: ""
    property bool extensionsLoaded: false
    readonly property bool extensionBusy: extensionRequestId.length > 0

    function runExtension(command, fields) {
        if (extensionBusy) return
        extensionRequestId = "extensions-" + Date.now()
        runningCommandId = String(fields.commandId || "")
        const payload = Object.assign({ "requestId": extensionRequestId }, fields)
        extensionMessage = command === "extensions.refresh" ? "正在扫描扩展…" : "正在执行扩展命令…"
        if (!adapter.sendCommand(command, payload)) {
            extensionRequestId = ""
            runningCommandId = ""
            extensionMessage = "无法提交扩展操作。"
        }
    }
    function cancelExtension() {
        if (!runningCommandId || cancelRequestId) return
        cancelRequestId = "extensions-cancel-" + Date.now()
        extensionMessage = "正在取消扩展命令…"
        if (!adapter.sendCommand("extensions.cancel", { "requestId": cancelRequestId, "commandId": runningCommandId })) {
            cancelRequestId = ""
            extensionMessage = "无法提交取消请求。"
        }
    }

    onActiveChanged: {
        if (active && !extensionsLoaded) runExtension("extensions.refresh", {})
    }
    Component.onCompleted: {
        if (active && !extensionsLoaded) runExtension("extensions.refresh", {})
    }

    Connections {
        target: page.adapter
        function onEventReceived(event) {
            if (page.cancelRequestId && event.requestId === page.cancelRequestId) {
                if (event.type === "toast" || (event.type === "extensions.result" && !event.cancelled)) {
                    page.cancelRequestId = ""
                    page.extensionMessage = String(event.error || event.message || "等待扩展命令返回结果…")
                }
                return
            }
            if (!page.extensionBusy || String(event.requestId || "") !== page.extensionRequestId) return
            if (event.type === "extensions") {
                if (event.ok) {
                    page.extensionPages = page.launcherState.asList(event.pages)
                    page.extensionsLoaded = true
                    const failed = page.launcherState.asList(event.failures).length
                    page.extensionMessage = failed > 0 ? failed + " 个扩展加载失败。" : ""
                } else {
                    page.extensionMessage = String(event.error || event.message || "加载扩展失败。")
                }
            } else if (event.type === "extensions.result") {
                if (event.cancelled) {
                    page.extensionMessage = "扩展命令已取消。"
                } else if (event.ok) {
                    const result = event.result
                    const details = result == null ? "" : typeof result === "string" ? result : JSON.stringify(result)
                    const logs = page.launcherState.asList(event.logs)
                    page.extensionMessage = logs.length ? logs.join("\n") : details || "扩展命令已完成。"
                } else {
                    page.extensionMessage = String(event.error || event.message || "扩展命令失败。")
                }
            } else if (event.type === "toast" && event.severity === "error") {
                page.extensionMessage = String(event.message || "扩展操作失败。")
            } else {
                return
            }
            page.extensionRequestId = ""
            page.runningCommandId = ""
            page.cancelRequestId = ""
        }
    }

    readonly property var choices: [
        { "name": "device", "label": "生成引擎", "options": [
            ["auto", "由 ComfyUI 自动选择"], ["cuda:0", "CUDA GPU 0"],
            ["cuda:1", "CUDA GPU 1"], ["cpu", "CPU（较慢）"], ["directml", "DirectML"]
        ]},
        { "name": "vramMode", "label": "显存优化", "options": [
            ["auto", "由 ComfyUI 决定"], ["highvram", "高显存模式"],
            ["normalvram", "标准显存模式"], ["lowvram", "低显存模式"], ["novram", "无显存模式"]
        ]},
        { "name": "attention", "label": "Cross-Attention 优化方案", "options": [
            ["auto", "自动选择"], ["pytorch", "PyTorch"], ["split", "Split"],
            ["quad", "Quad"], ["sage", "SageAttention"], ["flash", "FlashAttention"],
            ["disable-xformers", "禁用 xFormers"]
        ]},
        { "name": "precision", "label": "计算精度", "options": [
            ["auto", "自动"], ["fp16", "FP16"], ["fp32", "FP32"]
        ]},
        { "name": "previewMethod", "label": "预览图生成模式", "options": [
            ["none", "不生成预览"], ["auto", "自动"], ["latent2rgb", "Latent2RGB"], ["taesd", "TAESD"]
        ]},
        { "name": "vaePrecision", "label": "VAE 计算精度", "options": [
            ["auto", "自动"], ["fp16", "FP16"], ["fp32", "FP32"], ["bf16", "BF16"]
        ]},
        { "name": "unetPrecision", "label": "扩散模型精度", "options": [
            ["auto", "自动"], ["fp16", "FP16"], ["fp32", "FP32"], ["bf16", "BF16"],
            ["fp8_e4m3fn", "FP8 E4M3FN"], ["fp8_e5m2", "FP8 E5M2"]
        ]}
    ]
    readonly property var toggles: [
        { "name": "disableCudaMalloc", "label": "关闭 CUDA 异步内存分配" },
        { "name": "disableSmartMemory", "label": "关闭智能内存优化" },
        { "name": "deterministic", "label": "稳定计算" }
    ]
    readonly property bool environmentReady: !!launcherState.environment && !launcherState.environmentBlocked
    readonly property string attentionSummary: {
        const attention = launcherState.attention
        if (!attention) return "SageAttention：未检测。"
        const lines = []
        lines.push(attention.checked
                   ? "SageAttention：" + (attention.available ? "可用" : "不可用，需要安装 / 修复")
                   : "SageAttention：未检测。")
        if (attention.version) lines.push("SageAttention 版本：" + attention.version)
        if (attention.tritonVersion) lines.push("triton-windows 版本：" + attention.tritonVersion)
        if (launcherState.environment && launcherState.environment.pythonPath)
            lines.push("当前解释器：" + launcherState.environment.pythonPath)
        if (attention.loading) lines.push("正在处理，等待宿主验证结果。")
        if (attention.message) lines.push(attention.message)
        if (attention.error) lines.push("检测 / 准备失败：" + attention.error)
        return lines.join("\n")
    }

    function setValue(name, value, editId) {
        const payload = {
            "scope": "launch",
            "name": name,
            "value": value
        }
        if (launcherState.currentProfileId) payload.profileId = launcherState.currentProfileId
        if (editId) payload.editId = editId
        return adapter.sendCommand("settings.setValue", payload)
    }
    function optionLabel(entry, currentValue) {
        const options = entry.options || []
        for (let index = 0; index < options.length; ++index)
            if (String(options[index][0]) === String(currentValue)) return options[index][1]
        return options.length > 0 ? options[0][1] : ""
    }
    function optionIndex(entry, currentValue) {
        const options = entry.options || []
        for (let index = 0; index < options.length; ++index)
            if (String(options[index][0]) === String(currentValue)) return index
        return 0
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
                Layout.preferredWidth: 352
                theme: page.theme
                items: page.launcherState.settingsTabs
                current: "advanced"
                onSelected: function(id) { page.navigate(id) }
            }

            CjSectionTabs {
                Layout.preferredWidth: 240
                theme: page.theme
                items: page.launcherState.advancedTabs
                current: "advanced"
                onSelected: function(id) { page.navigate(id) }
            }

            CjPageHeader {
                Layout.fillWidth: true
                theme: page.theme
                scenery: true
                title: "高级选项"
                description: "调整当前 ComfyUI 的启动参数。"
            }

            Rectangle {
                Layout.fillWidth: true
                visible: !page.launcherState.environment
                Layout.preferredHeight: visible ? 52 : 0
                radius: 10
                color: page.theme.panelRaised
                border.color: page.theme.border
                border.width: 1
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 10
                    Text {
                        Layout.fillWidth: true
                        text: "尚未添加 ComfyUI 环境，高级参数不可编辑。"
                        color: page.theme.textMuted
                        font.pixelSize: 11
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "配置环境"
                        onClicked: page.navigate("environment")
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "性能设置"
                description: "生成引擎、显存优化、注意力与精度由启动器写入当前环境的启动参数。"

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 14
                    rowSpacing: 10

                    Repeater {
                        model: page.choices
                        delegate: ColumnLayout {
                            id: choiceCell
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.columnSpan: modelData.name === "attention" ? 2 : 1
                            spacing: 5

                            Text {
                                text: choiceCell.modelData.label
                                color: page.theme.textMuted
                                font.family: "Segoe UI"
                                font.pixelSize: 11
                            }
                            CjComboBox {
                                Layout.fillWidth: true
                                theme: page.theme
                                enabled: page.environmentReady
                                model: {
                                    const labels = []
                                    const options = choiceCell.modelData.options || []
                                    for (let index = 0; index < options.length; ++index)
                                        labels.push(options[index][1])
                                    return labels
                                }
                                currentIndex: page.optionIndex(choiceCell.modelData,
                                                               page.launcherState.launch[choiceCell.modelData.name])
                                onActivated: function(index) {
                                    const options = choiceCell.modelData.options || []
                                    if (index >= 0 && index < options.length)
                                        page.setValue(choiceCell.modelData.name, options[index][0])
                                }
                            }
                        }
                    }
                }

                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.theme.border }

                Flow {
                    Layout.fillWidth: true
                    spacing: 18

                    Repeater {
                        model: page.toggles
                        delegate: RowLayout {
                            id: toggleRow
                            required property var modelData
                            spacing: 8
                            CjSwitch {
                                theme: page.theme
                                accessibleLabel: toggleRow.modelData.label
                                checked: page.launcherState.launch[toggleRow.modelData.name] === true
                                enabled: page.environmentReady
                                onToggled: page.setValue(toggleRow.modelData.name, checked)
                            }
                            Text {
                                text: toggleRow.modelData.label
                                color: page.theme.text
                                font.pixelSize: 11
                            }
                        }
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "SageAttention 管理"
                description: "选择 Sage 启动时，启动器复用已安装组件；缺失或启动失败时可在此检测与修复。"

                Text {
                    Layout.fillWidth: true
                    text: page.attentionSummary
                    textFormat: Text.PlainText
                    color: page.theme.textMuted
                    font.pixelSize: 11
                    lineHeight: 1.35
                    wrapMode: Text.WordWrap
                }
                RowLayout {
                    spacing: 8
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: page.launcherState.attention && page.launcherState.attention.loading
                              ? "正在检测…" : "检测 SageAttention"
                        enabled: page.environmentReady
                                 && !(page.launcherState.attention && page.launcherState.attention.loading)
                        onClicked: page.adapter.sendCommand("attention.check")
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "安装 / 修复 SageAttention"
                        enabled: page.environmentReady && !page.launcherState.running
                                 && !(page.launcherState.attention && page.launcherState.attention.loading)
                        onClicked: page.adapter.sendCommand("attention.install")
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "启动设置"

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 14
                    rowSpacing: 9

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 5
                        Text { text: "监听地址"; color: page.theme.textMuted; font.pixelSize: 11 }
                        CjDraftInput {
                            Layout.fillWidth: true
                            theme: page.theme
                            adapter: page.adapter
                            launcherState: page.launcherState
                            value: String(page.launcherState.launch.host !== undefined ? page.launcherState.launch.host : "127.0.0.1")
                            placeholder: "127.0.0.1"
                            label: "监听地址"
                            settingName: "host"
                            profileId: page.launcherState.currentProfileId
                            scope: "launch"
                            enabled: page.environmentReady
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 5
                        Text { text: "服务端口"; color: page.theme.textMuted; font.pixelSize: 11 }
                        CjDraftInput {
                            Layout.fillWidth: true
                            theme: page.theme
                            adapter: page.adapter
                            launcherState: page.launcherState
                            value: String(page.launcherState.launch.port !== undefined ? page.launcherState.launch.port : "8188")
                            placeholder: "8188"
                            label: "服务端口"
                            settingName: "port"
                            profileId: page.launcherState.currentProfileId
                            scope: "launch"
                            maximumLength: 10
                            enabled: page.environmentReady
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.columnSpan: 2
                        spacing: 20
                        CjSwitch {
                            theme: page.theme
                            accessibleLabel: "允许跨域请求"
                            checked: page.launcherState.launch.enableCors === true
                            enabled: page.environmentReady
                            onToggled: page.setValue("enableCors", checked)
                        }
                        Text { text: "允许跨域请求"; color: page.theme.text; font.pixelSize: 11 }
                        Item { Layout.preferredWidth: 12 }
                        CjSwitch {
                            theme: page.theme
                            accessibleLabel: "禁用全部自定义节点"
                            checked: page.launcherState.launch.disableCustomNodes === true
                            enabled: page.environmentReady
                            onToggled: page.setValue("disableCustomNodes", checked)
                        }
                        Text { text: "禁用全部自定义节点"; color: page.theme.text; font.pixelSize: 11 }
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "目录与模型路径"
                description: "修改后失焦或按 Enter 提交；保存失败会保留当前草稿。"

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 14
                    rowSpacing: 9

                    Repeater {
                        model: [
                            { "name": "extraModelPaths", "label": "额外模型路径", "placeholder": "每行一个目录，或分号分隔" },
                            { "name": "inputDirectory", "label": "输入目录", "placeholder": "ComfyUI input 目录" },
                            { "name": "outputDirectory", "label": "输出目录", "placeholder": "ComfyUI output 目录" },
                            { "name": "tempDirectory", "label": "临时目录", "placeholder": "ComfyUI temp 目录" }
                        ]
                        delegate: ColumnLayout {
                            id: pathCell
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: 5
                            Text {
                                text: pathCell.modelData.label
                                color: page.theme.textMuted
                                font.pixelSize: 11
                            }
                            CjDraftInput {
                                Layout.fillWidth: true
                                theme: page.theme
                                adapter: page.adapter
                                launcherState: page.launcherState
                                value: page.launcherState.launch[pathCell.modelData.name] === undefined
                                       ? "" : page.launcherState.launch[pathCell.modelData.name]
                                placeholder: pathCell.modelData.placeholder
                                label: pathCell.modelData.label
                                settingName: pathCell.modelData.name
                                profileId: page.launcherState.currentProfileId
                                scope: "launch"
                                enabled: page.environmentReady
                            }
                        }
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "额外启动参数"
                description: "每行一个独立参数；参数与值分行填写。"

                CjDraftInput {
                    Layout.fillWidth: true
                    theme: page.theme
                    adapter: page.adapter
                    launcherState: page.launcherState
                    value: normalizedValue(page.launcherState.launch.extraArguments)
                    placeholder: "--xformers\n--preview-method\nlatent2rgb"
                    label: "额外启动参数"
                    settingName: "extraArguments"
                    profileId: page.launcherState.currentProfileId
                    scope: "launch"
                    multiline: true
                    enabled: page.environmentReady
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    CjButton {
                        theme: page.theme
                        text: "查看实际启动命令"
                        enabled: page.environmentReady
                        onClicked: page.adapter.sendCommand("settings.showLaunchCommand")
                    }
                    CjButton {
                        theme: page.theme
                        destructive: true
                        text: "恢复默认设置"
                        enabled: page.environmentReady
                        onClicked: page.adapter.sendCommand("settings.reset", {
                            "profileId": page.launcherState.currentProfileId
                        })
                    }
                }
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme
                title: "功能扩展"
                description: "查看已加载的启动器扩展页面，或管理扩展目录与扩展命令。"

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "刷新扩展"
                        enabled: !page.extensionBusy
                        onClicked: page.runExtension("extensions.refresh", {})
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "打开扩展目录"
                        onClicked: page.adapter.sendCommand("extensions.open")
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "取消命令"
                        visible: !!page.runningCommandId
                        enabled: !page.cancelRequestId
                        onClicked: page.cancelExtension()
                    }
                }

                Text {
                    Layout.fillWidth: true
                    visible: page.extensionMessage.length > 0 || page.extensionPages.length === 0
                    text: page.extensionMessage || "可将兼容的扩展 DLL 放入启动器扩展目录，再刷新此列表。"
                    textFormat: Text.PlainText
                    color: page.theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                Repeater {
                    model: page.extensionPages
                    delegate: ColumnLayout {
                        id: extensionPage
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 6

                        Text {
                            Layout.fillWidth: true
                            text: String(extensionPage.modelData.title || extensionPage.modelData.id || "扩展页面")
                            color: page.theme.text
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: String(extensionPage.modelData.description || "").length > 0
                            text: String(extensionPage.modelData.description || "")
                            color: page.theme.textMuted
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                        }
                        Flow {
                            Layout.fillWidth: true
                            Layout.preferredHeight: childrenRect.height
                            spacing: 8

                            Repeater {
                                model: extensionPage.modelData.commands || []
                                delegate: CjButton {
                                    id: extensionCommandButton
                                    required property var modelData
                                    theme: page.theme
                                    compact: true
                                    text: String(extensionCommandButton.modelData.title
                                                 || extensionCommandButton.modelData.id || "执行命令")
                                    enabled: !page.extensionBusy
                                    onClicked: page.runExtension("extensions.execute", {
                                        "commandId": String(extensionCommandButton.modelData.id || "")
                                    })
                                }
                            }
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.topMargin: 4
                            Layout.preferredHeight: 1
                            color: page.theme.border
                        }
                    }
                }
            }
        }
    }
}
