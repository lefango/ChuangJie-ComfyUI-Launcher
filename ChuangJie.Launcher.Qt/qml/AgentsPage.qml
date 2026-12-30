pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12
import QtQuick.Dialogs 6.12

Item {
    id: page
    objectName: "agentsPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string currentRoute: "agents"
    property bool active: false
    signal navigate(string route)
    signal notify(string message)

    property var conversations: []
    property string activeId: ""
    property string draft: ""
    property string pendingConversationId: ""
    property string pendingRequestId: ""
    property string pendingModelId: ""
    property string pendingPrompt: ""
    property string pendingTemplatePrompt: ""
    property string selectedModelId: ""
    property var promptTemplates: []
    property string selectedTemplateId: ""
    property var selectedMaterials: []
    property var aiConfigs: []
    property string defaultAiId: ""
    property bool configsLoaded: false
    property bool configsLoading: false
    property string configError: ""
    property string modelStatus: ""
    property bool modelStatusOk: false
    property bool sidebarOpen: true
    property bool templatesOpen: false
    property bool pickerOpen: false
    property bool modelMenuOpen: false
    property bool materialPickerOpen: false
    property var pickerCategories: []
    property var pickerMaterials: []
    property string pickerCategoryId: ""
    property string pickerQuery: ""
    property string pickerError: ""
    property bool pickerLoading: false
    property string pickerRequestId: ""
    property string pickerOperation: ""
    property string workspaceError: ""
    property string templateError: ""
    property string templateDraftId: ""
    property string templateDraftName: ""
    property string templateDraftCategory: ""
    property string templateDraftContent: ""
    property bool templateEditing: false
    property string copiedMessageId: ""
    property var lastStats: null
    property string configRequestId: ""
    property string newTemplateName: ""
    property string newTemplateCategory: ""
    property string newTemplateContent: ""
    property bool legacyImportOpen: false
    property string legacyImportError: ""
    property string legacyImportSummary: ""
    property var legacyImportPreview: null
    property string legacyImportFileName: ""
    property string legacyImportRawText: ""

    readonly property var enabledConfigs: aiConfigs.filter(function(config) {
        return config && config.enabled !== false
    })
    readonly property var activeConfig: {
        for (let index = 0; index < enabledConfigs.length; ++index)
            if (String(enabledConfigs[index].id || "") === selectedModelId) return enabledConfigs[index]
        for (let index = 0; index < enabledConfigs.length; ++index)
            if (String(enabledConfigs[index].id || "") === defaultAiId) return enabledConfigs[index]
        return enabledConfigs.length > 0 ? enabledConfigs[0] : null
    }
    readonly property var activeConversation: {
        for (let index = 0; index < conversations.length; ++index)
            if (String(conversations[index].id || "") === activeId) return conversations[index]
        return null
    }
    readonly property var activeMessages: activeConversation && Array.isArray(activeConversation.messages)
                                            ? activeConversation.messages : []
    readonly property bool busy: pendingConversationId.length > 0
    readonly property bool pendingHere: busy && pendingConversationId === activeId
    readonly property string assistantName: activeConfig
            ? String(activeConfig.name || activeConfig.model || "在线模型") : "未连接模型"
    readonly property string modelStatusText: configsLoading ? "正在读取模型配置…"
            : configError.length > 0 ? "模型配置读取失败"
            : activeConfig ? assistantName + " 已启用"
            : "尚未启用在线模型"
    readonly property var selectedPromptTemplate: {
        for (let index = 0; index < promptTemplates.length; ++index)
            if (String(promptTemplates[index].id || "") === selectedTemplateId) return promptTemplates[index]
        return null
    }
    readonly property var pickerVisibleCategories: {
        const result = []
        for (let index = 0; index < pickerCategories.length; ++index) {
            if (String(pickerCategories[index].parent || "") === pickerCategoryId) result.push(pickerCategories[index])
        }
        return result
    }
    readonly property var pickerVisibleMaterials: {
        const term = pickerQuery.trim().toLowerCase()
        const result = []
        for (let index = 0; index < pickerMaterials.length; ++index) {
            const item = pickerMaterials[index]
            if (term.length > 0) {
                if ((String(item.name || "") + " " + String(item.note || "")).toLowerCase().indexOf(term) >= 0)
                    result.push(item)
            } else if (String(item.categoryId || "") === pickerCategoryId) {
                result.push(item)
            }
        }
        return result
    }

    function newId(prefix) {
        return prefix + "-" + Date.now() + "-" + Math.floor(Math.random() * 1000000000)
    }
    function clone(value) {
        return JSON.parse(JSON.stringify(value === undefined ? null : value))
    }
    function timestamp(value, fallback) {
        const parsed = Number(value)
        return Number.isFinite(parsed) && parsed > 0 ? parsed : fallback
    }
    function conversationTitle(text) {
        const normalized = String(text || "").replace(/\s+/g, " ").trim()
        if (!normalized) return "新对话"
        return normalized.length > 30 ? normalized.slice(0, 30) + "…" : normalized
    }
    function normalizeMessage(raw) {
        if (!raw || typeof raw !== "object") return null
        const role = String(raw.role || "")
        if (role !== "user" && role !== "assistant" && role !== "error") return null
        const content = String(raw.content || "").trim()
        if (!content) return null
        return {
            "id": String(raw.id || newId("msg")),
            "role": role,
            "content": content,
            "createdAt": timestamp(raw.createdAt, Date.now())
        }
    }
    function normalizeConversation(raw) {
        if (!raw || typeof raw !== "object" || !Array.isArray(raw.messages)) return null
        const messages = []
        for (let index = 0; index < raw.messages.length; ++index) {
            const message = normalizeMessage(raw.messages[index])
            if (message) messages.push(message)
        }
        if (messages.length === 0) return null
        let firstUser = "新对话"
        for (let index = 0; index < messages.length; ++index)
            if (messages[index].role === "user") {
                firstUser = messages[index].content
                break
            }
        const createdAt = timestamp(raw.createdAt, messages[0].createdAt)
        const updatedAt = Math.max(timestamp(raw.updatedAt, createdAt),
                                   messages[messages.length - 1].createdAt)
        return {
            "id": String(raw.id || newId("conv")),
            "title": String(raw.title || "").trim() || conversationTitle(firstUser),
            "messages": messages,
            "createdAt": createdAt,
            "updatedAt": updatedAt
        }
    }
    function loadWorkspace() {
        const fallback = { "conversations": [], "activeId": "" }
        const raw = launcherState.localStore ? launcherState.readLocal("chuangjie.agents.workspace.v1", fallback) : fallback
        if (!raw || typeof raw !== "object" || !Array.isArray(raw.conversations)) return fallback
        const list = []
        for (let index = 0; index < raw.conversations.length; ++index) {
            const item = normalizeConversation(raw.conversations[index])
            if (item) list.push(item)
        }
        list.sort(function(left, right) { return Number(right.updatedAt) - Number(left.updatedAt) })
        let active = String(raw.activeId || "")
        let found = false
        for (let index = 0; index < list.length; ++index)
            if (list[index].id === active) found = true
        if (!found) active = ""
        return { "conversations": list, "activeId": active }
    }
    function persistWorkspace() {
        if (!launcherState.localStore) {
            workspaceError = "本地状态存储不可用，对话仅保留在当前页面。"
            return false
        }
        const ok = launcherState.writeLocal("chuangjie.agents.workspace.v1", {
            "conversations": conversations,
            "activeId": activeId
        })
        workspaceError = ok ? "" : "对话保存失败：" + String(launcherState.localStore.error || "无法写入本地状态文件。")
        return ok
    }
    function normalizeTemplate(raw) {
        if (!raw || typeof raw !== "object") return null
        const id = String(raw.id || "").trim()
        const name = String(raw.name || "").trim().slice(0, 100)
        const content = String(raw.content || "").slice(0, 20000)
        if (!id || !name || !content.trim()) return null
        return {
            "id": id,
            "name": name,
            "category": String(raw.category || "").trim().slice(0, 40),
            "content": content
        }
    }
    function loadTemplates() {
        const raw = launcherState.localStore
                ? launcherState.readLocal("chuangjie.agents.prompt-templates.v1", []) : []
        if (!Array.isArray(raw)) return []
        const list = []
        for (let index = 0; index < raw.length && list.length < 100; ++index) {
            const item = normalizeTemplate(raw[index])
            if (item) list.push(item)
        }
        return list
    }
    function persistTemplates(next) {
        if (!launcherState.localStore) {
            templateError = "本地状态存储不可用，无法保存提示词模板。"
            return false
        }
        if (next.length > 100) {
            templateError = "提示词模板最多保存 100 个。"
            return false
        }
        const ok = launcherState.writeLocal("chuangjie.agents.prompt-templates.v1", next)
        templateError = ok ? "" : "模板保存失败：" + String(launcherState.localStore.error || "无法写入本地状态文件。")
        return ok
    }
    function saveTemplate() {
        const name = templateDraftName.trim()
        const category = templateDraftCategory.trim()
        const content = templateDraftContent
        if (!name || name.length > 100) {
            templateError = "模板名称必填，且不能超过 100 个字符。"
            return
        }
        if (category.length > 40) {
            templateError = "模板分类不能超过 40 个字符。"
            return
        }
        if (!content.trim() || content.length > 20000) {
            templateError = "模板内容必填，且不能超过 20,000 个字符。"
            return
        }
        const next = promptTemplates.slice()
        if (templateEditing && templateDraftId.length > 0) {
            let found = false
            for (let index = 0; index < next.length; ++index)
                if (next[index].id === templateDraftId) {
                    next[index] = { "id": templateDraftId, "name": name, "category": category, "content": content }
                    found = true
                    break
                }
            if (!found) next.push({ "id": templateDraftId, "name": name, "category": category, "content": content })
        } else {
            if (next.length >= 100) {
                templateError = "提示词模板最多保存 100 个。"
                return
            }
            next.push({ "id": newId("template"), "name": name, "category": category, "content": content })
        }
        if (persistTemplates(next)) {
            promptTemplates = next
            templateDraftId = ""
            templateDraftName = ""
            templateDraftCategory = ""
            templateDraftContent = ""
            templateEditing = false
            templateError = ""
        }
    }
    function editTemplate(template) {
        if (!template) return
        templateEditing = true
        templateDraftId = String(template.id || "")
        templateDraftName = String(template.name || "")
        templateDraftCategory = String(template.category || "")
        templateDraftContent = String(template.content || "")
        templateError = ""
    }
    function deleteTemplate(id) {
        const next = promptTemplates.filter(function(item) { return String(item.id) !== String(id) })
        if (persistTemplates(next)) {
            promptTemplates = next
            if (selectedTemplateId === String(id)) selectedTemplateId = ""
            if (templateDraftId === String(id)) {
                templateEditing = false
                templateDraftId = ""
                templateDraftName = ""
                templateDraftCategory = ""
                templateDraftContent = ""
            }
        }
    }
    function requestAiConfigs() {
        if (configsLoading) return
        configsLoading = true
        configError = ""
        const requestIdValue = newId("agents-ai-get")
        configRequestId = requestIdValue
        if (!adapter.sendCommand("ai.configs.get", { "requestId": requestIdValue })) {
            configsLoading = false
            configError = "未能提交 AI 配置读取请求。"
            configRequestId = ""
        }
    }
    function requestConfigsIfActive() {
        if (active && !configsLoaded && !configsLoading) requestAiConfigs()
    }
    function normalizeAiConfig(raw) {
        if (!raw || typeof raw !== "object") return null
        const id = String(raw.id || "").trim()
        if (!id) return null
        return {
            "id": id,
            "name": String(raw.name || ""),
            "apiBase": String(raw.apiBase || ""),
            "model": String(raw.model || ""),
            "apiKeySet": raw.apiKeySet === true,
            "timeout": Number(raw.timeout || 30),
            "maxTokens": Number(raw.maxTokens || 2048),
            "temperature": Number(raw.temperature || 0.7),
            "systemPrompt": String(raw.systemPrompt || ""),
            "enabled": raw.enabled !== false
        }
    }
    function requestAiChat() {
        const text = draft.trim()
        if (!text || busy || !activeConfig) return
        const createdAt = Date.now()
        const userMessage = {
            "id": newId("msg"),
            "role": "user",
            "content": text,
            "createdAt": createdAt
        }
        const targetId = activeConversation ? activeConversation.id : newId("conv")
        const nextConversations = clone(conversations)
        let target = null
        for (let index = 0; index < nextConversations.length; ++index)
            if (nextConversations[index].id === targetId) target = nextConversations[index]
        if (target) {
            target.messages = target.messages.concat([userMessage])
            target.updatedAt = createdAt
            if (!target.title.trim()) target.title = conversationTitle(text)
        } else {
            target = {
                "id": targetId,
                "title": conversationTitle(text),
                "messages": [userMessage],
                "createdAt": createdAt,
                "updatedAt": createdAt
            }
            nextConversations.unshift(target)
        }
        conversations = nextConversations
        activeId = targetId
        draft = ""
        pendingConversationId = targetId
        pendingModelId = String(activeConfig.id || "")
        pendingPrompt = text
        pendingTemplatePrompt = selectedPromptTemplate ? String(selectedPromptTemplate.content || "") : ""
        lastStats = null
        selectedMaterials = []
        persistWorkspace()

        const history = []
        for (let index = 0; index < target.messages.length; ++index) {
            const message = target.messages[index]
            if (message.role === "user" || message.role === "assistant")
                history.push({ "role": message.role, "content": message.content })
        }
        const requestIdValue = newId("agents-chat")
        pendingRequestId = requestIdValue
        const payload = {
            "configId": pendingModelId,
            "messages": history,
            "requestId": requestIdValue
        }
        if (pendingTemplatePrompt.trim().length > 0) payload.templatePrompt = pendingTemplatePrompt
        if (!adapter.sendCommand("ai.chat", payload)) {
            const errorMessage = {
                "id": newId("msg"),
                "role": "error",
                "content": "请求失败：未能提交 AI 对话请求。",
                "createdAt": Date.now()
            }
            const list = clone(conversations)
            for (let index = 0; index < list.length; ++index)
                if (list[index].id === targetId) {
                    list[index].messages.push(errorMessage)
                    list[index].updatedAt = errorMessage.createdAt
                }
            conversations = list
            pendingConversationId = ""
            pendingRequestId = ""
            draft = text
            persistWorkspace()
        }
    }
    function newChat() {
        if (busy) return
        activeId = ""
        draft = ""
        selectedMaterials = []
        selectedTemplateId = ""
        lastStats = null
        persistWorkspace()
    }
    function selectConversation(id) {
        if (busy || id === activeId) return
        activeId = id
        draft = ""
        selectedMaterials = []
        selectedTemplateId = ""
        lastStats = null
        persistWorkspace()
    }
    function deleteConversation(id) {
        if (busy) return
        conversations = conversations.filter(function(item) { return item.id !== id })
        if (activeId === id) {
            activeId = ""
            draft = ""
            selectedTemplateId = ""
            lastStats = null
        }
        persistWorkspace()
    }
    function retryConfigs() {
        requestAiConfigs()
    }
    function requestPickerLibrary() {
        if (pickerLoading) return
        pickerLoading = true
        pickerError = ""
        pickerRequestId = newId("agents-materials")
        pickerOperation = "library"
        if (!adapter.sendCommand("materials.request", {
                "requestId": pickerRequestId,
                "operation": "library",
                "body": {}
            })) {
            pickerLoading = false
            pickerError = "未能提交素材库读取请求。"
            pickerRequestId = ""
            pickerOperation = ""
        }
    }
    function openMaterialPicker() {
        materialPickerOpen = true
        pickerCategoryId = ""
        pickerQuery = ""
        requestPickerLibrary()
    }
    function toggleMaterialSelection(item) {
        if (!item) return
        const next = selectedMaterials.slice()
        let index = -1
        for (let i = 0; i < next.length; ++i)
            if (String(next[i].id) === String(item.id)) index = i
        if (index >= 0) next.splice(index, 1)
        else next.push(item)
        selectedMaterials = next
    }
    function materialSelected(id) {
        for (let index = 0; index < selectedMaterials.length; ++index)
            if (String(selectedMaterials[index].id) === String(id)) return true
        return false
    }
    function materialThumb(item) {
        return item && item.cover ? String(item.cover) : ""
    }
    function copyMessage(message) {
        if (!message || !message.content) return
        clipboardText.text = String(message.content)
        clipboardText.selectAll()
        clipboardText.copy()
        clipboardText.clear()
        copiedMessageId = String(message.id || "")
        notify("已复制回复内容。")
    }

    TextEdit {
        id: clipboardText
        visible: false
        textFormat: TextEdit.PlainText
    }
    function modelName(config) {
        if (!config) return "未连接模型"
        return String(config.name || config.model || "在线模型")
    }
    function resetLegacyImport() {
        legacyImportOpen = false
        legacyImportError = ""
        legacyImportSummary = ""
        legacyImportPreview = null
        legacyImportFileName = ""
        legacyImportRawText = ""
    }
    function openLegacyImport() {
        if (busy) return
        legacyImportError = ""
        legacyImportSummary = ""
        legacyImportPreview = null
        legacyImportFileName = ""
        legacyImportRawText = ""
        legacyImportDialog.open()
    }
    function parseLegacyJsonValue(raw) {
        if (typeof raw === "string") {
            try {
                return JSON.parse(raw)
            } catch (error) {
                return undefined
            }
        }
        return raw
    }
    function previewLegacyFile(fileUrl) {
        legacyImportError = ""
        legacyImportSummary = ""
        legacyImportPreview = null
        legacyImportFileName = String(fileUrl || "")
        legacyImportRawText = ""
        if (!launcherState.localStore || typeof launcherState.localStore.importLegacyJsonFile !== "function") {
            legacyImportError = "当前宿主尚未提供旧版 localStorage 导出文件读取接口，无法导入。"
            return
        }
        const keys = [
            "chuangjie.agents.workspace.v1",
            "chuangjie.agents.prompt-templates.v1"
        ]
        const result = launcherState.localStore.importLegacyJsonFile(fileUrl, keys)
        if (!result || result.ok !== true) {
            legacyImportError = String(result && result.error ? result.error
                                     : "旧版数据文件读取失败或格式无效。")
            return
        }
        const values = result.values && typeof result.values === "object" ? result.values : ({})
        let workspaceRaw = null
        let templatesRaw = null
        if (Object.prototype.hasOwnProperty.call(values, "chuangjie.agents.workspace.v1"))
            workspaceRaw = parseLegacyJsonValue(values["chuangjie.agents.workspace.v1"])
        if (Object.prototype.hasOwnProperty.call(values, "chuangjie.agents.prompt-templates.v1"))
            templatesRaw = parseLegacyJsonValue(values["chuangjie.agents.prompt-templates.v1"])
        if (workspaceRaw === undefined) {
            legacyImportError = "工作区数据的 JSON 字符串格式无效。"
            return
        }
        if (templatesRaw === undefined) {
            legacyImportError = "提示词模板数据的 JSON 字符串格式无效。"
            return
        }
        const workspace = workspaceRaw && typeof workspaceRaw === "object"
                          && Array.isArray(workspaceRaw.conversations) ? workspaceRaw : null
        const templates = Array.isArray(templatesRaw) ? templatesRaw : null
        if (!workspace && !templates) {
            legacyImportError = "文件中没有可识别的智能体会话或提示词模板。请选择包含 chuangjie.agents.workspace.v1 或 chuangjie.agents.prompt-templates.v1 的 localStorage 导出 JSON。"
            return
        }
        let normalizedWorkspace = { "conversations": [], "activeId": "" }
        if (workspace) {
            const list = []
            for (let index = 0; index < workspace.conversations.length; ++index) {
                const item = normalizeConversation(workspace.conversations[index])
                if (item) list.push(item)
            }
            list.sort(function(left, right) { return Number(right.updatedAt) - Number(left.updatedAt) })
            let active = String(workspace.activeId || "")
            let activeFound = false
            for (let index = 0; index < list.length; ++index)
                if (list[index].id === active) activeFound = true
            normalizedWorkspace = {
                "conversations": list,
                "activeId": activeFound ? active : ""
            }
        }
        let normalizedTemplates = []
        if (templates) {
            const seen = {}
            for (let index = 0; index < templates.length && normalizedTemplates.length < 100; ++index) {
                const template = normalizeTemplate(templates[index])
                if (!template || seen[template.id]) continue
                seen[template.id] = true
                normalizedTemplates.push(template)
            }
        }
        if (workspace && normalizedWorkspace.conversations.length === 0) {
            legacyImportError = "工作区数据中没有有效的会话或消息。"
            return
        }
        if (templates && normalizedTemplates.length === 0) {
            legacyImportError = "提示词模板数据中没有有效条目。"
            return
        }
        legacyImportPreview = {
            "hasWorkspace": !!workspace,
            "hasTemplates": !!templates,
            "workspace": normalizedWorkspace,
            "templates": normalizedTemplates
        }
        legacyImportSummary = (workspace
                               ? "将导入 " + normalizedWorkspace.conversations.length + " 个会话"
                               : "未包含会话数据")
                            + "，"
                            + (templates
                               ? "导入 " + normalizedTemplates.length + " 个提示词模板"
                               : "未包含提示词模板")
                            + "。导入会覆盖当前本地对应数据，请确认后继续。"
    }
    function confirmLegacyImport() {
        if (!legacyImportPreview) return
        if (busy) {
            legacyImportError = "请等待当前回复完成后再导入。"
            return
        }
        if (!launcherState.localStore) {
            legacyImportError = "本地状态存储不可用，无法导入。"
            return
        }
        const preview = legacyImportPreview
        let workspaceOk = true
        let templatesOk = true
        let workspaceWritten = false
        let templatesWritten = false
        if (preview.hasWorkspace) {
            workspaceOk = launcherState.writeLocal("chuangjie.agents.workspace.v1", preview.workspace)
            if (workspaceOk) {
                workspaceWritten = true
                conversations = clone(preview.workspace.conversations)
                activeId = String(preview.workspace.activeId || "")
                workspaceError = ""
            } else {
                workspaceError = "旧版会话导入失败：" + String(launcherState.localStore.error || "无法写入本地状态文件。")
            }
        }
        if (preview.hasTemplates) {
            templatesOk = launcherState.writeLocal("chuangjie.agents.prompt-templates.v1", preview.templates)
            if (templatesOk) {
                templatesWritten = true
                promptTemplates = clone(preview.templates)
                selectedTemplateId = ""
                templateError = ""
            } else {
                templateError = "旧版提示词模板导入失败：" + String(launcherState.localStore.error || "无法写入本地状态文件。")
            }
        }
        if (workspaceOk && templatesOk) {
            const summary = "已导入旧版智能体数据："
                          + String(workspaceWritten ? preview.workspace.conversations.length : 0) + " 个会话，"
                          + String(templatesWritten ? preview.templates.length : 0) + " 个提示词模板。"
            resetLegacyImport()
            notify(summary)
        } else {
            legacyImportError = "部分数据未能写入，原本地文件已保留；请查看错误信息后重试。"
        }
    }

    onActiveChanged: if (active) Qt.callLater(requestConfigsIfActive)
    Component.onCompleted: {
        const workspace = loadWorkspace()
        conversations = workspace.conversations
        activeId = workspace.activeId
        promptTemplates = loadTemplates()
        if (active) Qt.callLater(requestConfigsIfActive)
    }

    Connections {
        target: page.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            const requestIdValue = String(event.requestId || "")
            if (type === "toast" && requestIdValue.length > 0
                    && ["unsupported_command", "invalid_payload", "identity_mismatch",
                        "environment_switching"].indexOf(String(event.code || "")) >= 0) {
                if (requestIdValue === page.pendingRequestId) {
                    page.pendingRequestId = ""
                    page.pendingConversationId = ""
                    page.pendingModelId = ""
                    page.pendingPrompt = ""
                    page.pendingTemplatePrompt = ""
                }
                if (requestIdValue === page.configRequestId) {
                    page.configRequestId = ""
                    page.configsLoading = false
                    page.configError = String(event.message || "当前宿主未实现 AI 配置读取。")
                }
                if (requestIdValue === page.pickerRequestId) {
                    page.pickerRequestId = ""
                    page.pickerLoading = false
                    page.pickerError = String(event.message || "当前宿主未实现素材库读取。")
                }
                return
            }
            if (type === "aiConfigs" && requestIdValue.length > 0 && requestIdValue === page.configRequestId) {
                page.configRequestId = ""
                page.configsLoading = false
                if (event.ok !== true) {
                    page.configError = String(event.error || "AI 配置读取失败。")
                    return
                }
                const list = []
                if (Array.isArray(event.configs)) {
                    for (let index = 0; index < event.configs.length; ++index) {
                        const config = page.normalizeAiConfig(event.configs[index])
                        if (config) list.push(config)
                    }
                }
                page.aiConfigs = list
                page.defaultAiId = event.defaultId ? String(event.defaultId) : ""
                page.configsLoaded = true
                page.configError = ""
                return
            }
            if (type === "aiChatResult" && requestIdValue === page.pendingRequestId) {
                const targetId = page.pendingConversationId
                const originalPrompt = page.pendingPrompt
                page.pendingRequestId = ""
                page.pendingConversationId = ""
                page.pendingModelId = ""
                page.pendingPrompt = ""
                page.pendingTemplatePrompt = ""
                const list = page.clone(page.conversations)
                let target = null
                for (let index = 0; index < list.length; ++index)
                    if (list[index].id === targetId) target = list[index]
                if (!target) return
                if (event.ok !== true) {
                    const errorMessage = {
                        "id": page.newId("msg"),
                        "role": "error",
                        "content": "请求失败：" + String(event.error || "未知错误"),
                        "createdAt": Date.now()
                    }
                    target.messages.push(errorMessage)
                    target.updatedAt = errorMessage.createdAt
                    page.conversations = list
                    if (page.activeId === targetId) page.draft = originalPrompt
                    page.persistWorkspace()
                    return
                }
                const content = String(event.content || "") || "（空回复）"
                const assistantMessage = {
                    "id": page.newId("msg"),
                    "role": "assistant",
                    "content": content,
                    "createdAt": Date.now()
                }
                target.messages.push(assistantMessage)
                target.updatedAt = assistantMessage.createdAt
                page.conversations = list
                if (page.activeId === targetId) {
                    const tokens = Number(event.completionTokens || 0)
                    const elapsed = Number(event.elapsedMs || 0)
                    page.lastStats = {
                        "conversationId": targetId,
                        "tokens": tokens,
                        "elapsedMs": elapsed,
                        "tokensPerSecond": elapsed > 0 ? tokens / (elapsed / 1000) : 0,
                        "estimated": event.tokensEstimated === true
                    }
                }
                page.persistWorkspace()
                return
            }
            if (type === "materials.result" && requestIdValue === page.pickerRequestId) {
                page.pickerRequestId = ""
                page.pickerLoading = false
                if (event.ok !== true) {
                    page.pickerError = String(event.error || "素材库读取失败。")
                    return
                }
                const library = event.library && typeof event.library === "object" ? event.library : {}
                page.pickerCategories = Array.isArray(library.categories) ? library.categories : []
                page.pickerMaterials = Array.isArray(library.materials) ? library.materials : []
                page.pickerError = ""
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.preferredWidth: page.sidebarOpen ? Math.min(286, Math.max(230, page.width * 0.24)) : 0
            Layout.fillHeight: true
            visible: page.sidebarOpen
            color: page.theme.window
            border.color: page.theme.border
            border.width: 0

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 12
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Rectangle {
                        Layout.preferredWidth: 32
                        Layout.preferredHeight: 32
                        radius: 9
                        color: page.theme.accentSoft
                        border.color: page.theme.borderStrong
                        border.width: 1
                        Text {
                            anchors.centerIn: parent
                            text: "✦"
                            color: page.theme.accent
                            font.pixelSize: 17
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        Text {
                            text: "创界智能体"
                            color: page.theme.text
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                        }
                        Text {
                            text: "AI 创作助手"
                            color: page.theme.textMuted
                            font.pixelSize: 10
                        }
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        tone: "ghost"
                        text: "☰"
                        onClicked: page.sidebarOpen = false
                    }
                }

                CjButton {
                    Layout.fillWidth: true
                    theme: page.theme
                    tone: "primary"
                    text: "＋ 新对话"
                    enabled: !page.busy
                    onClicked: page.newChat()
                }

                Text {
                    text: "历史对话"
                    color: page.theme.textFaint
                    font.pixelSize: 10
                }

                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 4
                    model: page.conversations
                    boundsBehavior: Flickable.StopAtBounds

                    delegate: Rectangle {
                        id: conversationRow
                        required property var modelData
                        readonly property bool current: String(modelData.id) === page.activeId
                        width: ListView.view.width
                        height: 44
                        radius: 8
                        color: current ? page.theme.accentSoft : (convMouse.containsMouse ? page.theme.hover : "transparent")
                        border.color: current ? page.theme.borderStrong : "transparent"
                        border.width: current ? 1 : 0
                        MouseArea {
                            id: convMouse
                            anchors.fill: parent
                            anchors.rightMargin: 34
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: page.selectConversation(String(conversationRow.modelData.id || ""))
                        }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 9
                            anchors.rightMargin: 4
                            spacing: 5
                            Text {
                                Layout.fillWidth: true
                                text: String(conversationRow.modelData.title || "新对话")
                                color: page.theme.text
                                font.pixelSize: 11
                                elide: Text.ElideRight
                            }
                            CjButton {
                                theme: page.theme
                                compact: true
                                tone: "ghost"
                                text: "×"
                                enabled: !page.busy
                                onClicked: page.deleteConversation(String(conversationRow.modelData.id || ""))
                            }
                        }
                    }
                }

                Text {
                    Layout.fillWidth: true
                    visible: page.conversations.length === 0
                    text: "还没有历史对话。发送第一条消息后会自动保存在本地。"
                    color: page.theme.textMuted
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                }

                CjButton {
                    Layout.fillWidth: true
                    theme: page.theme
                    compact: true
                    text: page.modelMenuOpen ? "收起模型列表" : "模型 · " + page.modelStatusText
                    enabled: !page.busy
                    onClicked: page.modelMenuOpen = !page.modelMenuOpen
                }

                CjButton {
                    Layout.fillWidth: true
                    theme: page.theme
                    compact: true
                    text: "导入旧版浏览器数据…"
                    enabled: !page.busy
                    onClicked: page.openLegacyImport()
                }

                Rectangle {
                    Layout.fillWidth: true
                    visible: page.modelMenuOpen
                    Layout.preferredHeight: visible ? modelMenuColumn.implicitHeight + 18 : 0
                    radius: 9
                    color: page.theme.surface
                    border.color: page.theme.border
                    border.width: 1

                    ColumnLayout {
                        id: modelMenuColumn
                        anchors.fill: parent
                        anchors.margins: 9
                        spacing: 5
                        Text {
                            text: "选择在线模型"
                            color: page.theme.textMuted
                            font.pixelSize: 10
                        }
                        Repeater {
                            model: page.enabledConfigs
                            delegate: CjButton {
                                required property var modelData
                                Layout.fillWidth: true
                                theme: page.theme
                                compact: true
                                text: page.modelName(modelData)
                                      + (String(modelData.id) === page.defaultAiId ? " · 默认" : "")
                                onClicked: {
                                    page.selectedModelId = String(modelData.id || "")
                                    page.modelMenuOpen = false
                                }
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: page.enabledConfigs.length === 0
                            text: page.configError.length > 0
                                  ? "读取失败：" + page.configError
                                  : "还没有启用的在线模型，请到 AI 设置中添加。"
                            color: page.theme.textMuted
                            font.pixelSize: 10
                            wrapMode: Text.WordWrap
                        }
                        CjButton {
                            Layout.fillWidth: true
                            theme: page.theme
                            compact: true
                            text: "打开 AI 设置"
                            onClicked: {
                                page.modelMenuOpen = false
                                page.navigate("ai")
                            }
                        }
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 60
                color: page.theme.background
                border.color: page.theme.border
                border.width: 0
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    spacing: 9
                    CjButton {
                        visible: !page.sidebarOpen
                        theme: page.theme
                        compact: true
                        text: "☰"
                        onClicked: page.sidebarOpen = true
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Text {
                            Layout.fillWidth: true
                            text: page.activeConversation ? String(page.activeConversation.title || "创界智能体")
                                                          : "创界智能体"
                            color: page.theme.text
                            font.pixelSize: 15
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }
                        Text {
                            text: page.modelStatusText
                            color: page.activeConfig ? page.theme.success : page.theme.textMuted
                            font.pixelSize: 10
                        }
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "提示词模板"
                        onClicked: page.templatesOpen = true
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "AI 设置"
                        onClicked: page.navigate("ai")
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: page.workspaceError.length > 0
                Layout.preferredHeight: visible ? workspaceErrorText.implicitHeight + 18 : 0
                color: page.theme.dangerSoft
                Text {
                    id: workspaceErrorText
                    anchors.fill: parent
                    anchors.margins: 9
                    text: page.workspaceError
                    color: page.theme.danger
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true

                ListView {
                    id: messageList
                    anchors.fill: parent
                    anchors.leftMargin: 20
                    anchors.rightMargin: 20
                    anchors.topMargin: 12
                    anchors.bottomMargin: 12
                    visible: page.activeMessages.length > 0 || page.pendingHere
                    clip: true
                    spacing: 12
                    model: page.activeMessages
                    boundsBehavior: Flickable.StopAtBounds
                    onCountChanged: Qt.callLater(function() {
                        if (messageList.count > 0) messageList.positionViewAtEnd()
                    })

                    delegate: Rectangle {
                        id: messageRow
                        required property var modelData
                        readonly property bool user: modelData.role === "user"
                        readonly property bool error: modelData.role === "error"
                        width: ListView.view.width
                        height: messageColumn.implicitHeight + 20
                        radius: 11
                        color: error ? page.theme.dangerSoft
                               : user ? page.theme.accentSoft : page.theme.surface
                        border.color: error ? page.theme.danger
                                      : user ? page.theme.borderStrong : page.theme.border
                        border.width: 1

                        ColumnLayout {
                            id: messageColumn
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 5
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                Text {
                                    Layout.fillWidth: true
                                    text: messageRow.user ? "你"
                                          : messageRow.error ? "请求错误" : page.assistantName
                                    color: messageRow.error ? page.theme.danger : page.theme.textMuted
                                    font.pixelSize: 10
                                    font.weight: Font.DemiBold
                                }
                                CjButton {
                                    visible: messageRow.modelData.role === "assistant"
                                    theme: page.theme
                                    compact: true
                                    tone: "ghost"
                                    text: page.copiedMessageId === String(messageRow.modelData.id || "") ? "已复制" : "复制"
                                    onClicked: page.copyMessage(messageRow.modelData)
                                }
                            }
                            Text {
                                Layout.fillWidth: true
                                text: String(messageRow.modelData.content || "")
                                textFormat: Text.PlainText
                                color: messageRow.error ? page.theme.danger : page.theme.text
                                font.pixelSize: 12
                                lineHeight: 1.45
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }

                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 48, 520)
                    visible: page.activeMessages.length === 0 && !page.pendingHere
                    spacing: 9
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: "✦"
                        color: page.theme.accent
                        font.pixelSize: 30
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.configsLoading ? "正在读取模型配置…"
                              : page.configError.length > 0 ? "模型配置读取失败"
                              : !page.activeConfig ? "先连接一个在线模型"
                              : "今天想创作什么？"
                        color: page.theme.text
                        font.pixelSize: 17
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page.configsLoading
                              ? "正在读取启动器中的 AI 配置，请稍候。"
                              : page.configError.length > 0 ? page.configError
                              : !page.activeConfig ? "在 AI 设置中添加并启用模型后，就可以在这里开始多轮对话。"
                              : "告诉我画面里的主角、场景或氛围，我来帮你写提示词、梳理工作流。"
                        color: page.theme.textMuted
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                    }
                    RowLayout {
                        Layout.alignment: Qt.AlignHCenter
                        spacing: 8
                        CjButton {
                            visible: page.configError.length > 0
                            theme: page.theme
                            compact: true
                            text: "重新读取"
                            onClicked: page.retryConfigs()
                        }
                        CjButton {
                            visible: page.configsLoaded && !page.activeConfig
                            theme: page.theme
                            compact: true
                            tone: "primary"
                            text: "前往 AI 设置"
                            onClicked: page.navigate("ai")
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.bottomMargin: 12
                Layout.preferredHeight: composerColumn.implicitHeight + 18
                radius: 12
                color: page.theme.surface
                border.color: page.theme.borderStrong
                border.width: 1

                ColumnLayout {
                    id: composerColumn
                    anchors.fill: parent
                    anchors.margins: 9
                    spacing: 7

                    RowLayout {
                        Layout.fillWidth: true
                        visible: page.selectedPromptTemplate !== null || page.selectedMaterials.length > 0
                        spacing: 6
                        Rectangle {
                            visible: page.selectedPromptTemplate !== null
                            implicitWidth: templateChip.implicitWidth + 16
                            implicitHeight: 28
                            radius: 7
                            color: page.theme.accentSoft
                            RowLayout {
                                id: templateChip
                                anchors.centerIn: parent
                                spacing: 4
                                Text {
                                    text: "模板 · " + (page.selectedPromptTemplate
                                                     ? String(page.selectedPromptTemplate.name || "") : "")
                                    color: page.theme.text
                                    font.pixelSize: 10
                                }
                                CjButton {
                                    theme: page.theme
                                    compact: true
                                    tone: "ghost"
                                    text: "×"
                                    onClicked: page.selectedTemplateId = ""
                                }
                            }
                        }
                        Repeater {
                            model: page.selectedMaterials
                            delegate: Rectangle {
                                id: materialChip
                                required property var modelData
                                implicitWidth: materialChipText.implicitWidth + 38
                                implicitHeight: 28
                                radius: 7
                                color: page.theme.panelRaised
                                border.color: page.theme.border
                                border.width: 1
                                RowLayout {
                                    anchors.centerIn: parent
                                    spacing: 4
                                    Text {
                                        id: materialChipText
                                        text: "素材 · " + String(materialChip.modelData.name || "")
                                        color: page.theme.text
                                        font.pixelSize: 10
                                    }
                                    CjButton {
                                        theme: page.theme
                                        compact: true
                                        tone: "ghost"
                                        text: "×"
                                        onClicked: page.toggleMaterialSelection(materialChip.modelData)
                                    }
                                }
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 7
                        CjButton {
                            theme: page.theme
                            compact: true
                            text: "素材"
                            enabled: !page.busy
                            onClicked: page.openMaterialPicker()
                        }
                        CjButton {
                            theme: page.theme
                            compact: true
                            text: page.selectedPromptTemplate ? "模板 · " + page.selectedPromptTemplate.name : "模板"
                            enabled: !page.busy
                            onClicked: page.templatesOpen = true
                        }
                        CjTextField {
                            Layout.fillWidth: true
                            theme: page.theme
                            text: page.draft
                            enabled: !page.busy
                            placeholderText: page.activeConfig
                                           ? "输入消息，Enter 发送，Shift+Enter 换行…"
                                           : "请先启用一个在线模型"
                            onTextEdited: page.draft = text.slice(0, 20000)
                            Keys.onPressed: function(event) {
                                if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                        && !(event.modifiers & Qt.ShiftModifier)) {
                                    page.requestAiChat()
                                    event.accepted = true
                                }
                            }
                        }
                        CjButton {
                            theme: page.theme
                            tone: "primary"
                            text: page.busy ? "生成中…" : "发送"
                            enabled: !page.busy && page.draft.trim().length > 0 && !!page.activeConfig
                            onClicked: page.requestAiChat()
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Text {
                            Layout.fillWidth: true
                            text: page.lastStats
                                  ? "完成令牌 " + page.lastStats.tokens
                                    + (page.lastStats.estimated ? "（估算）" : "")
                                    + " · " + (page.lastStats.elapsedMs / 1000).toFixed(2) + " 秒"
                                    + (page.lastStats.tokensPerSecond > 0
                                       ? " · " + page.lastStats.tokensPerSecond.toFixed(1) + " tok/s" : "")
                                  : page.pendingHere ? page.assistantName + " 正在思考…" : ""
                            color: page.theme.textFaint
                            font.pixelSize: 10
                            elide: Text.ElideRight
                        }
                        Text {
                            text: page.draft.length + " / 20,000"
                            color: page.theme.textFaint
                            font.pixelSize: 10
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: templatesDialog
        objectName: "agentTemplatesDialog"
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: Math.min(760, Overlay.overlay ? Overlay.overlay.width - 56 : 760)
        height: Math.min(680, Overlay.overlay ? Overlay.overlay.height - 56 : 680)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 18
        visible: page.templatesOpen
        title: "提示词模板"

        onClosed: page.templatesOpen = false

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
                Text {
                    Layout.fillWidth: true
                    text: "提示词模板"
                    color: page.theme.text
                    font.pixelSize: 17
                    font.weight: Font.DemiBold
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "新建模板"
                    onClicked: {
                        page.templateEditing = false
                        page.templateDraftId = ""
                        page.templateDraftName = ""
                        page.templateDraftCategory = ""
                        page.templateDraftContent = ""
                        page.templateError = ""
                    }
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "关闭"
                    onClicked: templatesDialog.close()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Layout.fillHeight: true

                ListView {
                    Layout.preferredWidth: 250
                    Layout.fillHeight: true
                    clip: true
                    spacing: 6
                    model: page.promptTemplates
                    boundsBehavior: Flickable.StopAtBounds
                    delegate: Rectangle {
                        id: templateRow
                        required property var modelData
                        readonly property bool current: page.selectedTemplateId === String(modelData.id || "")
                        width: ListView.view.width
                        height: 58
                        radius: 8
                        color: current ? page.theme.accentSoft : page.theme.panelRaised
                        border.color: current ? page.theme.borderStrong : page.theme.border
                        border.width: 1
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: page.selectedTemplateId = String(templateRow.modelData.id || "")
                        }
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 2
                            Text {
                                Layout.fillWidth: true
                                text: String(templateRow.modelData.name || "")
                                color: page.theme.text
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.fillWidth: true
                                text: String(templateRow.modelData.category || "未分类")
                                color: page.theme.textMuted
                                font.pixelSize: 10
                                elide: Text.ElideRight
                            }
                        }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 7
                    Text {
                        Layout.fillWidth: true
                        text: page.templateEditing ? "编辑模板" : "新建模板"
                        color: page.theme.text
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                    }
                    CjTextField {
                        Layout.fillWidth: true
                        theme: page.theme
                        text: page.templateDraftName
                        placeholderText: "模板名称（最多 100 字）"
                        maximumLength: 100
                        onTextEdited: page.templateDraftName = text
                    }
                    CjTextField {
                        Layout.fillWidth: true
                        theme: page.theme
                        text: page.templateDraftCategory
                        placeholderText: "分类（最多 40 字，可选）"
                        maximumLength: 40
                        onTextEdited: page.templateDraftCategory = text
                    }
                    TextArea {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        text: page.templateDraftContent
                        placeholderText: "模板正文，最多 20,000 字"
                        placeholderTextColor: page.theme.textFaint
                        color: page.theme.text
                        selectionColor: page.theme.accentSoft
                        selectedTextColor: page.theme.text
                        font.pixelSize: 12
                        wrapMode: TextEdit.Wrap
                        selectByMouse: true
                        background: Rectangle {
                            radius: 8
                            color: page.theme.field
                            border.color: page.theme.border
                            border.width: 1
                        }
                        onTextChanged: if (text !== page.templateDraftContent)
                            page.templateDraftContent = text.slice(0, 20000)
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: page.templateError.length > 0
                        text: page.templateError
                        color: page.theme.danger
                        font.pixelSize: 10
                        wrapMode: Text.WordWrap
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 7
                        CjButton {
                            visible: page.templateEditing && page.templateDraftId.length > 0
                            theme: page.theme
                            compact: true
                            destructive: true
                            text: "删除模板"
                            onClicked: page.deleteTemplate(page.templateDraftId)
                        }
                        Item { Layout.fillWidth: true }
                        CjButton {
                            theme: page.theme
                            compact: true
                            tone: "primary"
                            text: "保存模板"
                            onClicked: page.saveTemplate()
                        }
                        CjButton {
                            theme: page.theme
                            compact: true
                            text: page.selectedTemplateId.length > 0 ? "应用到当前对话" : "选择模板"
                            enabled: page.selectedTemplateId.length > 0
                            onClicked: templatesDialog.close()
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: materialPickerDialog
        objectName: "agentMaterialPickerDialog"
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: Math.min(760, Overlay.overlay ? Overlay.overlay.width - 56 : 760)
        height: Math.min(660, Overlay.overlay ? Overlay.overlay.height - 56 : 660)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 18
        visible: page.materialPickerOpen
        title: "选择素材"

        onClosed: page.materialPickerOpen = false

        background: Rectangle {
            radius: 14
            color: page.theme.surface
            border.color: page.theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 9
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                CjTextField {
                    Layout.fillWidth: true
                    theme: page.theme
                    text: page.pickerQuery
                    placeholderText: "搜索素材名称或备注"
                    onTextEdited: page.pickerQuery = text
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "刷新"
                    enabled: !page.pickerLoading
                    onClicked: page.requestPickerLibrary()
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "完成"
                    onClicked: materialPickerDialog.close()
                }
            }
            Text {
                Layout.fillWidth: true
                visible: page.pickerError.length > 0
                text: page.pickerError
                color: page.theme.danger
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                visible: page.pickerCategoryId.length > 0
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "返回上一级"
                    onClicked: {
                        let parent = ""
                        for (let index = 0; index < page.pickerCategories.length; ++index)
                            if (String(page.pickerCategories[index].id) === page.pickerCategoryId)
                                parent = String(page.pickerCategories[index].parent || "")
                        page.pickerCategoryId = parent
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: page.pickerCategoryId
                    color: page.theme.textMuted
                    font.pixelSize: 10
                }
            }
            GridLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                columns: 3
                columnSpacing: 8
                rowSpacing: 8

                Repeater {
                    model: page.pickerVisibleCategories
                    delegate: CjButton {
                        required property var modelData
                        Layout.fillWidth: true
                        theme: page.theme
                        text: "▱ " + String(modelData.name || "")
                        onClicked: page.pickerCategoryId = String(modelData.id || "")
                    }
                }
                Repeater {
                    model: page.pickerVisibleMaterials
                    delegate: Rectangle {
                        id: pickerItem
                        required property var modelData
                        readonly property bool chosen: page.materialSelected(modelData.id)
                        Layout.fillWidth: true
                        Layout.preferredHeight: 76
                        radius: 8
                        color: chosen ? page.theme.accentSoft : page.theme.panelRaised
                        border.color: chosen ? page.theme.accent : page.theme.border
                        border.width: 1
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: page.toggleMaterialSelection(pickerItem.modelData)
                        }
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 9
                            spacing: 3
                            Text {
                                Layout.fillWidth: true
                                text: (pickerItem.chosen ? "✓ " : "") + String(pickerItem.modelData.name || "")
                                color: page.theme.text
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.fillWidth: true
                                text: String(pickerItem.modelData.note || "无备注")
                                color: page.theme.textMuted
                                font.pixelSize: 10
                                elide: Text.ElideRight
                            }
                        }
                    }
                }
            }
            Text {
                Layout.fillWidth: true
                visible: !page.pickerLoading && page.pickerVisibleCategories.length === 0
                         && page.pickerVisibleMaterials.length === 0
                text: page.pickerLoading ? "正在读取素材库…" : "当前分类暂无素材。"
                color: page.theme.textMuted
                font.pixelSize: 11
                horizontalAlignment: Text.AlignHCenter
            }
        }
    }

    FileDialog {
        id: legacyImportDialog
        objectName: "agentLegacyImportDialog"
        title: "导入旧版浏览器 localStorage 导出 JSON"
        fileMode: FileDialog.OpenFile
        nameFilters: ["JSON 文件 (*.json)", "所有文件 (*)"]
        onAccepted: {
            page.previewLegacyFile(selectedFile)
            page.legacyImportOpen = true
        }
        onRejected: page.resetLegacyImport()
    }

    Dialog {
        id: legacyImportConfirmDialog
        objectName: "agentLegacyImportConfirmDialog"
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: Math.min(560, Overlay.overlay ? Overlay.overlay.width - 48 : 560)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 20
        visible: page.legacyImportOpen
        title: "确认导入旧版智能体数据"

        onClosed: {
            if (!page.legacyImportError.length) page.resetLegacyImport()
        }

        background: Rectangle {
            radius: 14
            color: page.theme.surface
            border.color: page.theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 12
            Text {
                Layout.fillWidth: true
                text: "导入旧版浏览器 localStorage 数据"
                color: page.theme.text
                font.pixelSize: 17
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                text: "支持 localStorage 导出的 JSON 对象，键 chuangjie.agents.workspace.v1 与 chuangjie.agents.prompt-templates.v1 的值可为 JSON 字符串或对象。文件仅在本机读取，上限 16 MiB。"
                color: page.theme.textMuted
                font.pixelSize: 11
                lineHeight: 1.4
                wrapMode: Text.WordWrap
            }
            Text {
                Layout.fillWidth: true
                visible: page.legacyImportFileName.length > 0
                text: "文件：" + page.legacyImportFileName
                color: page.theme.textFaint
                font.pixelSize: 10
                elide: Text.ElideMiddle
            }
            Text {
                Layout.fillWidth: true
                visible: page.legacyImportSummary.length > 0
                text: page.legacyImportSummary
                color: page.theme.text
                font.pixelSize: 12
                lineHeight: 1.45
                wrapMode: Text.WordWrap
            }
            Text {
                Layout.fillWidth: true
                visible: page.legacyImportError.length > 0
                text: page.legacyImportError
                color: page.theme.danger
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "重新选择文件"
                    onClicked: {
                        page.resetLegacyImport()
                        page.openLegacyImport()
                    }
                }
                Item { Layout.fillWidth: true }
                CjButton {
                    theme: page.theme
                    text: "取消"
                    onClicked: page.resetLegacyImport()
                }
                CjButton {
                    theme: page.theme
                    tone: "primary"
                    text: "确认导入并覆盖本地数据"
                    enabled: page.legacyImportPreview !== null && !page.busy
                    onClicked: page.confirmLegacyImport()
                }
            }
        }
    }
}
