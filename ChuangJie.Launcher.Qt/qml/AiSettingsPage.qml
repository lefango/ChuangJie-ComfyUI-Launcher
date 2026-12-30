pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Item {
    id: page
    objectName: "aiSettingsPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string currentRoute: "ai"
    property bool active: false
    property bool initialized: false
    signal navigate(string route)
    signal notify(string message)

    property bool loaded: false
    property bool loading: false
    property string loadError: ""
    property var configs: []
    property string defaultId: ""
    property string selectedId: ""
    property string saveState: "idle"
    property string saveError: ""
    property string testStatus: ""
    property bool testOk: false
    property bool testing: false
    property bool fetchingModels: false
    property var fetchedModels: []
    property string modelStatus: ""
    property bool modelStatusOk: false
    property bool revealKey: false
    property int dirtyVersion: 0
    property int savedDirtyVersion: 0
    property bool saving: false
    property string pendingRequestId: ""
    property string pendingOperation: ""
    property string pendingConfigId: ""
    property int saveRequestVersion: 0
    property int retryCount: 0

    readonly property var selectedConfig: {
        for (let index = 0; index < configs.length; ++index)
            if (String(configs[index].id || "") === selectedId) return configs[index]
        return null
    }
    readonly property var enabledConfigs: configs.filter(function(config) { return config.enabled !== false })

    function newId(prefix) {
        return prefix + "-" + Date.now() + "-" + Math.floor(Math.random() * 1000000000)
    }
    function clone(value) {
        return JSON.parse(JSON.stringify(value === undefined ? null : value))
    }
    function normalizeConfig(raw) {
        if (!raw || typeof raw !== "object" || Array.isArray(raw)) return null
        const id = String(raw.id || "").trim()
        if (!id) return null
        const clamp = function(value, minimum, maximum, round) {
            const parsed = Number(value)
            if (!Number.isFinite(parsed)) return minimum
            const bounded = Math.min(maximum, Math.max(minimum, parsed))
            return round ? Math.round(bounded * 10) / 10 : Math.round(bounded)
        }
        return {
            "id": id,
            "name": String(raw.name || ""),
            "apiBase": String(raw.apiBase || ""),
            "model": String(raw.model || ""),
            "apiKey": "",
            "apiKeySet": raw.apiKeySet === true,
            "timeout": clamp(raw.timeout, 1, 600, false),
            "maxTokens": clamp(raw.maxTokens, 1, 1000000, false),
            "temperature": clamp(raw.temperature, 0, 2, true),
            "systemPrompt": String(raw.systemPrompt || ""),
            "enabled": raw.enabled !== false
        }
    }
    function applyConfigsMessage(event, requestIdValue) {
        if (String(event.requestId || "") !== requestIdValue) return
        pendingRequestId = ""
        if (event.ok !== true) {
            const message = String(event.error || "AI 配置操作失败。")
            if (pendingOperation === "get") {
                loading = false
                loadError = message
            } else {
                saving = false
                saveState = "error"
                saveError = message
            }
            pendingOperation = ""
            return
        }
        const next = []
        if (Array.isArray(event.configs)) {
            for (let index = 0; index < event.configs.length; ++index) {
                const item = normalizeConfig(event.configs[index])
                if (item) next.push(item)
            }
        }
        let nextDefault = event.defaultId ? String(event.defaultId) : ""
        let defaultExists = false
        for (let index = 0; index < next.length; ++index)
            if (next[index].id === nextDefault) defaultExists = true
        if (!defaultExists) nextDefault = ""
        if (pendingOperation === "get") {
            configs = next
            defaultId = nextDefault
            selectedId = next.length > 0 ? next[0].id : ""
            loaded = true
            loading = false
            loadError = ""
            saveState = "saved"
            saveError = ""
            dirtyVersion = 0
            savedDirtyVersion = 0
        } else {
            saving = false
            savedDirtyVersion = saveRequestVersion
            if (dirtyVersion === saveRequestVersion) {
                configs = next
                defaultId = nextDefault
                if (!selectedConfig || !next.some(function(item) { return item.id === selectedId }))
                    selectedId = next.length > 0 ? next[0].id : ""
                saveState = "saved"
                saveError = ""
            } else {
                saveState = "saving"
                saveTimer.restart()
            }
        }
        pendingOperation = ""
    }
    function loadConfigs(force) {
        if (loading || saving) return
        loading = true
        loadError = ""
        const requestIdValue = newId("ai-get")
        pendingRequestId = requestIdValue
        pendingOperation = "get"
        if (!adapter.sendCommand("ai.configs.get", { "requestId": requestIdValue })) {
            loading = false
            pendingRequestId = ""
            pendingOperation = ""
            loadError = "未能提交 AI 配置读取请求。"
        }
    }
    function serializedConfig(config) {
        const timeoutValue = Number(config.timeout)
        const maxTokensValue = Number(config.maxTokens)
        const temperatureValue = Number(config.temperature)
        const payload = {
            "id": String(config.id || ""),
            "name": String(config.name || ""),
            "apiBase": String(config.apiBase || ""),
            "model": String(config.model || ""),
            "timeout": Number.isFinite(timeoutValue) ? timeoutValue : 30,
            "maxTokens": Number.isFinite(maxTokensValue) ? maxTokensValue : 2048,
            "temperature": Number.isFinite(temperatureValue) ? temperatureValue : 0.7,
            "systemPrompt": String(config.systemPrompt || ""),
            "enabled": config.enabled !== false
        }
        const key = String(config.apiKey || "").trim()
        if (key.length > 0) payload.apiKey = key
        return payload
    }
    function changeConfig(mutator) {
        if (!loaded) return
        const next = clone({ "configs": configs, "defaultId": defaultId })
        mutator(next)
        configs = next.configs
        defaultId = next.defaultId || ""
        dirtyVersion += 1
        testStatus = ""
        saveState = "saving"
        saveTimer.restart()
    }
    function updateSelected(patch) {
        if (!selectedConfig) return
        const id = selectedConfig.id
        changeConfig(function(next) {
            for (let index = 0; index < next.configs.length; ++index)
                if (next.configs[index].id === id)
                    next.configs[index] = Object.assign({}, next.configs[index], patch)
        })
        if (Object.prototype.hasOwnProperty.call(patch, "apiBase")
                || Object.prototype.hasOwnProperty.call(patch, "apiKey")) {
            fetchingModels = false
            fetchedModels = []
            modelStatus = ""
        }
    }
    function addConfig() {
        if (!loaded) return
        const next = {
            "id": newId("ai"),
            "name": "新配置",
            "apiBase": "",
            "model": "",
            "apiKey": "",
            "apiKeySet": false,
            "timeout": 30,
            "maxTokens": 2048,
            "temperature": 0.7,
            "systemPrompt": "",
            "enabled": true
        }
        changeConfig(function(payload) {
            payload.configs.push(next)
            if (!payload.defaultId) payload.defaultId = next.id
        })
        selectedId = next.id
        revealKey = false
        fetchedModels = []
        modelStatus = ""
        testStatus = ""
    }
    function removeConfig(id) {
        if (!loaded) return
        changeConfig(function(payload) {
            payload.configs = payload.configs.filter(function(config) { return config.id !== id })
            if (payload.defaultId === id) {
                let replacement = ""
                for (let index = 0; index < payload.configs.length; ++index)
                    if (payload.configs[index].enabled !== false) {
                        replacement = payload.configs[index].id
                        break
                    }
                payload.defaultId = replacement
            }
        })
        if (selectedId === id)
            selectedId = configs.length > 0 ? configs[0].id : ""
        fetchedModels = []
        modelStatus = ""
        testStatus = ""
    }
    function toggleDefault(id, enabled) {
        changeConfig(function(payload) {
            if (enabled) {
                payload.defaultId = id
                for (let index = 0; index < payload.configs.length; ++index)
                    if (payload.configs[index].id === id) payload.configs[index].enabled = true
            } else if (payload.defaultId === id) {
                payload.defaultId = ""
            }
        })
    }
    function saveNow(force) {
        if (!loaded || saving) return
        if (force !== true && dirtyVersion === savedDirtyVersion) return
        saving = true
        saveState = "saving"
        saveError = ""
        saveRequestVersion = dirtyVersion
        const requestIdValue = newId("ai-save")
        pendingRequestId = requestIdValue
        pendingOperation = "save"
        const serialized = []
        for (let index = 0; index < configs.length; ++index)
            serialized.push(serializedConfig(configs[index]))
        if (!adapter.sendCommand("ai.configs.save", {
                "configs": serialized,
                "defaultId": defaultId.length > 0 ? defaultId : null,
                "requestId": requestIdValue
            })) {
            saving = false
            saveState = "error"
            saveError = "未能提交 AI 配置保存请求。"
            pendingRequestId = ""
            pendingOperation = ""
        }
    }
    function testConfig() {
        if (!selectedConfig || testing) return
        testing = true
        testStatus = ""
        const requestIdValue = newId("ai-test")
        pendingRequestId = requestIdValue
        pendingOperation = "test"
        if (!adapter.sendCommand("ai.config.test", {
                "config": serializedConfig(selectedConfig),
                "requestId": requestIdValue
            })) {
            testing = false
            testStatus = "未能提交配置测试请求。"
            testOk = false
            pendingRequestId = ""
            pendingOperation = ""
        }
    }
    function fetchModels() {
        if (!selectedConfig || fetchingModels) return
        if (String(selectedConfig.apiBase || "").trim().length === 0) {
            modelStatus = "请先填写 API 地址。"
            modelStatusOk = false
            return
        }
        fetchingModels = true
        fetchedModels = []
        modelStatus = ""
        const requestIdValue = newId("ai-models")
        pendingRequestId = requestIdValue
        pendingOperation = "models"
        if (!adapter.sendCommand("ai.models.list", {
                "config": serializedConfig(selectedConfig),
                "requestId": requestIdValue
            })) {
            fetchingModels = false
            modelStatus = "未能提交模型列表请求。"
            modelStatusOk = false
            pendingRequestId = ""
            pendingOperation = ""
        }
    }
    function selectConfig(id) {
        selectedId = id
        revealKey = false
        testStatus = ""
        fetchedModels = []
        modelStatus = ""
        fetchingModels = false
    }

    onActiveChanged: if (initialized && active && !loaded) loadConfigs()
    Component.onCompleted: {
        initialized = true
        if (active && !loaded) loadConfigs()
    }

    Timer {
        id: saveTimer
        interval: 500
        repeat: false
        onTriggered: if (page.loaded && !page.saving && page.dirtyVersion !== page.savedDirtyVersion)
                         page.saveNow(false)
    }

    Connections {
        target: page.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            const requestIdValue = String(event.requestId || "")
            if (type === "toast" && requestIdValue.length > 0 && requestIdValue === page.pendingRequestId
                    && ["unsupported_command", "invalid_payload", "identity_mismatch",
                        "environment_switching"].indexOf(String(event.code || "")) >= 0) {
                if (page.pendingOperation === "get") {
                    page.loading = false
                    page.loadError = String(event.message || "当前宿主未实现 AI 配置读取。")
                } else if (page.pendingOperation === "save") {
                    page.saving = false
                    page.saveState = "error"
                    page.saveError = String(event.message || "当前宿主未实现 AI 配置保存。")
                } else if (page.pendingOperation === "test") {
                    page.testing = false
                    page.testOk = false
                    page.testStatus = String(event.message || "当前宿主未实现 AI 配置测试。")
                } else if (page.pendingOperation === "models") {
                    page.fetchingModels = false
                    page.modelStatusOk = false
                    page.modelStatus = String(event.message || "当前宿主未实现模型列表读取。")
                }
                page.pendingRequestId = ""
                page.pendingOperation = ""
                return
            }
            if (type === "aiConfigs") {
                page.applyConfigsMessage(event, requestIdValue)
                return
            }
            if (type === "aiTestResult" && requestIdValue === page.pendingRequestId) {
                page.pendingRequestId = ""
                page.pendingOperation = ""
                page.testing = false
                page.testOk = event.ok === true
                const elapsed = Number(event.elapsedMs || 0)
                page.testStatus = event.ok === true
                        ? "测试成功（耗时 " + (elapsed / 1000).toFixed(2) + " 秒）"
                        : "测试失败：" + String(event.message || "未知错误")
                return
            }
            if (type === "aiModels" && requestIdValue === page.pendingRequestId) {
                page.pendingRequestId = ""
                page.pendingOperation = ""
                page.fetchingModels = false
                if (event.ok !== true) {
                    page.modelStatusOk = false
                    page.modelStatus = "获取模型失败：" + String(event.error || "未知错误")
                    return
                }
                const models = []
                if (Array.isArray(event.models)) {
                    for (let index = 0; index < event.models.length; ++index) {
                        const modelName = String(event.models[index] || "").trim()
                        if (modelName.length > 0 && models.indexOf(modelName) < 0) models.push(modelName)
                    }
                }
                page.fetchedModels = models
                page.modelStatusOk = models.length > 0
                page.modelStatus = models.length > 0
                        ? "获取到 " + models.length + " 个模型"
                        : "服务没有返回可用模型，请检查配置后重试。"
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

            CjSectionTabs {
                Layout.preferredWidth: 352
                theme: page.theme
                items: page.launcherState.settingsTabs
                current: "ai"
                onSelected: function(id) { page.navigate(id) }
            }

            CjPageHeader {
                Layout.fillWidth: true
                theme: page.theme
                eyebrow: "设置"
                title: "AI 模型配置"
                description: "兼容 OpenAI 格式，自动补全接口路径；配置由启动器宿主保存，API 密钥不会回显。"
            }

            CjCard {
                Layout.fillWidth: true
                visible: !page.loaded
                theme: page.theme

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    Text {
                        Layout.fillWidth: true
                        text: page.loadError.length > 0
                              ? "无法读取在线 AI 配置：" + page.loadError
                              : "正在读取在线 AI 配置…"
                        color: page.loadError.length > 0 ? page.theme.danger : page.theme.textMuted
                        font.pixelSize: 12
                        wrapMode: Text.WordWrap
                    }
                    CjButton {
                        theme: page.theme
                        text: page.loading ? "正在读取…" : "重试读取"
                        enabled: !page.loading
                        onClicked: page.loadConfigs(true)
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                visible: page.loaded
                spacing: 14

                CjCard {
                    Layout.preferredWidth: Math.min(330, pageScroll.availableWidth * 0.3)
                    Layout.fillHeight: true
                    Layout.minimumHeight: 430
                    theme: page.theme
                    title: "AI 模型列表"

                    CjButton {
                        Layout.fillWidth: true
                        theme: page.theme
                        text: "添加配置"
                        enabled: !page.saving
                        onClicked: page.addConfig()
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: page.configs.length === 0
                        text: "还没有 AI 配置，点击“添加配置”开始。"
                        color: page.theme.textMuted
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        topPadding: 12
                    }

                    Repeater {
                        model: page.configs
                        delegate: Rectangle {
                            id: configRow
                            required property var modelData
                            readonly property bool selected: String(modelData.id) === page.selectedId
                            Layout.fillWidth: true
                            Layout.preferredHeight: 62
                            radius: 9
                            color: configRow.selected ? page.theme.accentSoft : page.theme.panelRaised
                            border.color: configRow.selected ? page.theme.borderStrong : page.theme.border
                            border.width: 1
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: page.selectConfig(String(configRow.modelData.id || ""))
                            }
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 8
                                spacing: 6
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    RowLayout {
                                        spacing: 6
                                        Text {
                                            Layout.fillWidth: true
                                            text: String(configRow.modelData.name || "未命名配置")
                                            color: page.theme.text
                                            font.pixelSize: 12
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                        }
                                        Text {
                                            visible: page.defaultId === String(configRow.modelData.id)
                                            text: "默认"
                                            color: page.theme.accent
                                            font.pixelSize: 10
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: String(configRow.modelData.model || "未设置模型")
                                        color: page.theme.textMuted
                                        font.family: "Cascadia Mono"
                                        font.pixelSize: 10
                                        elide: Text.ElideRight
                                    }
                                }
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    tone: "ghost"
                                    text: "删"
                                    enabled: !page.saving
                                    onClicked: page.removeConfig(String(configRow.modelData.id || ""))
                                }
                            }
                        }
                    }
                }

                CjCard {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 430
                    theme: page.theme

                    Text {
                        Layout.fillWidth: true
                        visible: page.selectedConfig === null
                        text: "选择左侧配置，或添加新的 AI 配置。"
                        color: page.theme.textMuted
                        font.pixelSize: 12
                        topPadding: 30
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: page.selectedConfig !== null
                        spacing: 10

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                text: "编辑 AI 配置"
                                color: page.theme.text
                                font.pixelSize: 15
                                font.weight: Font.DemiBold
                            }
                            Text {
                                Layout.fillWidth: true
                                text: page.saveState === "saving" ? "正在保存…"
                                      : page.saveState === "error" ? "保存失败：" + page.saveError
                                      : page.saveState === "saved" ? "已自动保存" : ""
                                color: page.saveState === "error" ? page.theme.danger
                                       : page.saveState === "saved" ? page.theme.success : page.theme.textMuted
                                font.pixelSize: 10
                                horizontalAlignment: Text.AlignRight
                                elide: Text.ElideRight
                            }
                            CjButton {
                                visible: page.saveState === "error"
                                theme: page.theme
                                compact: true
                                text: "重试保存"
                                onClicked: page.saveNow(true)
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 16
                            RowLayout {
                                spacing: 6
                                CjSwitch {
                                    theme: page.theme
                                    accessibleLabel: "启用此配置"
                                    checked: page.selectedConfig ? page.selectedConfig.enabled !== false : false
                                    enabled: !!page.selectedConfig && !page.saving
                                    onToggled: page.updateSelected({ "enabled": checked })
                                }
                                Text { text: "启用此配置"; color: page.theme.text; font.pixelSize: 11 }
                            }
                            RowLayout {
                                spacing: 6
                                CjSwitch {
                                    theme: page.theme
                                    accessibleLabel: "设为默认配置"
                                    checked: page.selectedConfig
                                             ? page.defaultId === String(page.selectedConfig.id) : false
                                    enabled: !!page.selectedConfig && !page.saving
                                    onToggled: page.toggleDefault(String(page.selectedConfig.id), checked)
                                }
                                Text { text: "设为默认配置"; color: page.theme.text; font.pixelSize: 11 }
                            }
                            Item { Layout.fillWidth: true }
                            CjButton {
                                theme: page.theme
                                compact: true
                                text: page.testing ? "测试中…" : "测试"
                                enabled: !!page.selectedConfig && !page.testing
                                onClicked: page.testConfig()
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: page.testStatus.length > 0
                            text: page.testStatus
                            color: page.testOk ? page.theme.success : page.theme.danger
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            columnSpacing: 12
                            rowSpacing: 9

                            Text { text: "配置名称 *"; color: page.theme.textMuted; font.pixelSize: 11 }
                            CjTextField {
                                Layout.fillWidth: true
                                theme: page.theme
                                text: page.selectedConfig ? String(page.selectedConfig.name || "") : ""
                                placeholderText: "例如 dpk"
                                maximumLength: 100
                                enabled: !!page.selectedConfig && !page.saving
                                onTextEdited: page.updateSelected({ "name": text })
                            }

                            Text { text: "API 地址 *"; color: page.theme.textMuted; font.pixelSize: 11 }
                            CjTextField {
                                Layout.fillWidth: true
                                theme: page.theme
                                text: page.selectedConfig ? String(page.selectedConfig.apiBase || "") : ""
                                placeholderText: "https://api.deepseek.com/v1"
                                maximumLength: 500
                                enabled: !!page.selectedConfig && !page.saving
                                onTextEdited: page.updateSelected({ "apiBase": text })
                            }

                            Text { text: "模型名称 *"; color: page.theme.textMuted; font.pixelSize: 11 }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                CjComboBox {
                                    Layout.fillWidth: true
                                    theme: page.theme
                                    enabled: !!page.selectedConfig && !page.fetchingModels
                                             && (page.fetchedModels.length > 0
                                                 || (page.selectedConfig && page.selectedConfig.model))
                                    model: {
                                        const values = []
                                        if (page.selectedConfig && page.selectedConfig.model
                                                && page.fetchedModels.indexOf(page.selectedConfig.model) < 0)
                                            values.push(String(page.selectedConfig.model) + "（当前保存）")
                                        return values.concat(page.fetchedModels)
                                    }
                                    currentIndex: {
                                        if (!page.selectedConfig) return -1
                                        const current = String(page.selectedConfig.model || "")
                                        if (page.fetchedModels.indexOf(current) >= 0)
                                            return page.fetchedModels.indexOf(current)
                                        return current.length > 0 ? 0 : -1
                                    }
                                    onActivated: function(index) {
                                        if (!page.selectedConfig) return
                                        if (index >= 0 && index < page.fetchedModels.length)
                                            page.updateSelected({ "model": page.fetchedModels[index] })
                                        else if (index === 0 && page.selectedConfig.model)
                                            page.updateSelected({ "model": page.selectedConfig.model })
                                    }
                                }
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    text: page.fetchingModels ? "获取中…" : "获取模型"
                                    enabled: !!page.selectedConfig && !page.fetchingModels
                                             && String(page.selectedConfig.apiBase || "").trim().length > 0
                                    onClicked: page.fetchModels()
                                }
                            }

                            Text { text: "API 密钥"; color: page.theme.textMuted; font.pixelSize: 11 }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                CjTextField {
                                    Layout.fillWidth: true
                                    theme: page.theme
                                    text: page.selectedConfig ? String(page.selectedConfig.apiKey || "") : ""
                                    placeholderText: page.selectedConfig && page.selectedConfig.apiKeySet
                                                     ? "已保存（留空保持不变）" : "sk-..."
                                    echoMode: page.revealKey ? TextInput.Normal : TextInput.Password
                                    maximumLength: 4096
                                    enabled: !!page.selectedConfig && !page.saving
                                    onTextEdited: page.updateSelected({ "apiKey": text })
                                }
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    text: page.revealKey ? "隐藏" : "显示"
                                    onClicked: page.revealKey = !page.revealKey
                                }
                            }

                            Text { text: "超时时间（秒）"; color: page.theme.textMuted; font.pixelSize: 11 }
                            CjTextField {
                                Layout.preferredWidth: 150
                                Layout.alignment: Qt.AlignLeft
                                theme: page.theme
                                text: page.selectedConfig ? String(page.selectedConfig.timeout || 30) : ""
                                validator: IntValidator { bottom: 1; top: 600 }
                                enabled: !!page.selectedConfig && !page.saving
                                onTextEdited: if (text.length > 0) page.updateSelected({ "timeout": Number(text) })
                            }

                            Text { text: "最大令牌数"; color: page.theme.textMuted; font.pixelSize: 11 }
                            CjTextField {
                                Layout.preferredWidth: 150
                                Layout.alignment: Qt.AlignLeft
                                theme: page.theme
                                text: page.selectedConfig ? String(page.selectedConfig.maxTokens || 2048) : ""
                                validator: IntValidator { bottom: 1; top: 1000000 }
                                enabled: !!page.selectedConfig && !page.saving
                                onTextEdited: if (text.length > 0) page.updateSelected({ "maxTokens": Number(text) })
                            }

                            Text { text: "温度参数"; color: page.theme.textMuted; font.pixelSize: 11 }
                            CjTextField {
                                Layout.preferredWidth: 150
                                Layout.alignment: Qt.AlignLeft
                                theme: page.theme
                                text: page.selectedConfig ? String(page.selectedConfig.temperature) : ""
                                validator: DoubleValidator { bottom: 0; top: 2; decimals: 1 }
                                enabled: !!page.selectedConfig && !page.saving
                                onTextEdited: if (text.length > 0) page.updateSelected({ "temperature": Number(text) })
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: page.modelStatus.length > 0
                            text: page.modelStatus
                            color: page.modelStatusOk ? page.theme.success : page.theme.danger
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                        }

                        Text { text: "提示词注入"; color: page.theme.textMuted; font.pixelSize: 11 }
                        TextArea {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 96
                            text: page.selectedConfig ? String(page.selectedConfig.systemPrompt || "") : ""
                            placeholderText: "每次对话自动发送给此模型的系统提示词（可选）"
                            placeholderTextColor: page.theme.textFaint
                            color: page.theme.text
                            selectionColor: page.theme.accentSoft
                            selectedTextColor: page.theme.text
                            font.pixelSize: 12
                            wrapMode: TextEdit.Wrap
                            selectByMouse: true
                            enabled: !!page.selectedConfig && !page.saving
                            background: Rectangle {
                                radius: 8
                                color: page.theme.field
                                border.color: page.theme.border
                                border.width: 1
                            }
                            onTextChanged: if (page.selectedConfig && text !== page.selectedConfig.systemPrompt)
                                page.updateSelected({ "systemPrompt": text.slice(0, 2000) })
                        }
                    }
                }
            }
        }
    }
}
