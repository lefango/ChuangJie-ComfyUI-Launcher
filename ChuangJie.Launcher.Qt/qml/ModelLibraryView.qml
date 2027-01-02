pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12
import QtQuick.Dialogs 6.12

Item {
    id: view
    objectName: "modelLibraryView"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string scope: "model"
    property bool active: false
    signal notify(string message)

    property var pendingContext: null
    property var movePending: null
    property var recovery: null
    property bool libraryRefreshPending: false
    property string synchronizedEnvironment: ""
    property string environmentId: ""
    property var identity: null
    property bool connected: false
    property string status: "尚未选择环境，请先在启动器中选择环境。"
    readonly property bool requestBusy: pendingContext !== null || movePending !== null
    property string filter: "categories"
    property string categoryId: ""
    property string query: ""
    property int offset: 0
    property int limit: 24
    property int total: 0
    property var categories: []
    property var items: []
    property var cardCoverSources: ({})
    property var cardCoverFailures: ({})
    property var cardCoverQueue: []
    property var editor: null
    property bool confirmDelete: false
    property string localCoverData: ""
    property string localCoverName: ""
    property string localCoverError: ""
    property string existingCoverUrl: ""

    readonly property string itemLabel: scope === "lora" ? "LoRA"
                                           : scope === "clip" ? "CLIP 文本编码器"
                                           : scope === "vae" ? "VAE" : "主模型"
    readonly property string categoryScope: scope === "lora" ? "lora" : "model"
    readonly property string resultType: scope === "lora" ? "lora.result" : "model.result"
    readonly property bool blockedByHost: launcherState.taskBusy || launcherState.running
                                           || launcherState.launchState === "Starting"
                                           || launcherState.launchState === "Stopping"
    readonly property bool readOnlyService: !!identity && typeof identity.capabilities === "object"
                                           && identity.capabilities !== null
                                           && identity.capabilities.crossProcessLock === false
    readonly property bool canWrite: connected && !!identity && !blockedByHost && !requestBusy
                                     && environmentReady && !readOnlyService
    readonly property bool environmentReady: synchronizedEnvironment === environmentFingerprint
                                             && !launcherState.switchingEnvironment
    readonly property bool categoryOverview: filter === "categories" && categoryId.length === 0
                                             && query.trim().length === 0
    readonly property var currentCategory: {
        for (let index = 0; index < categories.length; ++index)
            if (String(categories[index].id || "") === categoryId) return categories[index]
        return null
    }
    readonly property var visibleCategories: {
        return categories.filter(function(category) {
            return String(category.parent || "") === categoryId
        })
    }
    readonly property var visibleItems: {
        if (scope === "lora" || categoryId.length > 0) return items
        return items.filter(function(item) {
            return asList(item.categories).length === 0
        })
    }
    readonly property string environmentFingerprint: JSON.stringify([
        String(launcherState.currentProfileId || ""),
        environmentValue("comfyPath", "ComfyPath"),
        environmentValue("pythonPath", "PythonPath"),
        String(launchValue("extraModelPaths", "ExtraModelPaths")),
        String(launchValue("host", "Host")),
        String(launchValue("port", "Port")),
        String(launchValue("outputDirectory", "OutputDirectory")),
        normalizeValue(launchValue("extraArguments", "ExtraArguments"))
    ])

    function isListLike(value) {
        return Array.isArray(value)
                || (!!value && typeof value === "object" && typeof value.length === "number")
    }
    function asList(value) {
        if (launcherState && typeof launcherState.asList === "function")
            return launcherState.asList(value)
        return isListLike(value) ? Array.from(value) : []
    }
    function normalizeValue(value) {
        if (value === undefined || value === null) return null
        if (isListLike(value)) {
            const list = asList(value)
            const result = []
            for (let index = 0; index < list.length; ++index)
                result.push(normalizeValue(list[index]))
            return result
        }
        if (typeof value === "object") {
            if (value instanceof Date) return value.toISOString()
            const result = {}
            const keys = Object.keys(value)
            for (let index = 0; index < keys.length; ++index)
                result[keys[index]] = normalizeValue(value[keys[index]])
            return result
        }
        return value
    }
    function environmentValue(camelName, pascalName) {
        const environment = launcherState.environment || ({})
        if (environment[camelName] !== undefined && environment[camelName] !== null)
            return String(environment[camelName])
        if (environment[pascalName] !== undefined && environment[pascalName] !== null)
            return String(environment[pascalName])
        return ""
    }
    function launchValue(camelName, pascalName) {
        const launch = launcherState.launch || ({})
        if (launch[camelName] !== undefined && launch[camelName] !== null)
            return launch[camelName]
        const environment = launcherState.environment || ({})
        if (environment[camelName] !== undefined && environment[camelName] !== null)
            return environment[camelName]
        if (environment[pascalName] !== undefined && environment[pascalName] !== null)
            return environment[pascalName]
        return ""
    }
    function newId(prefix) {
        return prefix + "-" + Date.now() + "-" + Math.floor(Math.random() * 1000000000)
    }
    function clone(value) {
        return normalizeValue(value)
    }
    function stableIdentity(value) {
        const normalized = normalizeValue(value)
        if (Array.isArray(normalized)) return "[" + normalized.map(stableIdentity).join(",") + "]"
        if (normalized && typeof normalized === "object") {
            return "{" + Object.keys(normalized).sort().map(function(key) {
                return JSON.stringify(key) + ":" + stableIdentity(normalized[key])
            }).join(",") + "}"
        }
        return JSON.stringify(normalized)
    }
    function categoryPath(id) {
        const parts = []
        let current = id
        const seen = {}
        while (current && !seen[current]) {
            seen[current] = true
            let entry = null
            for (let index = 0; index < categories.length; ++index)
                if (String(categories[index].id || "") === String(current)) entry = categories[index]
            if (!entry) break
            parts.unshift(String(entry.name || ""))
            current = String(entry.parent || "")
        }
        return parts.join(" / ")
    }
    function queryPayload() {
        const uncategorized = filter === "uncategorized"
                || (filter === "categories" && categoryId.length === 0 && scope !== "lora")
        return {
            "category": uncategorized ? "uncategorized"
                        : filter === "categories" ? categoryId : "",
            "q": query.trim(),
            "offset": offset,
            "limit": limit,
            "refresh": true
        }
    }
    function recoveryQueryPayload(context) {
        const uncategorized = context.filter === "uncategorized"
                || (context.filter === "categories" && String(context.category || "").length === 0
                    && scope !== "lora")
        return {
            "category": uncategorized ? "uncategorized"
                        : context.filter === "categories" ? String(context.category || "") : "",
            "q": String(context.query || ""),
            "offset": Number(context.offset || 0),
            "limit": 200,
            "refresh": true
        }
    }
    function request(operation, options, contextExtra) {
        if (requestBusy || !environmentReady) return false
        if (!environmentId) {
            status = "尚未选择环境。"
            return false
        }
        if (operation !== "describe" && !identity) {
            status = "尚未核实资料库身份，请重试连接。"
            return false
        }
        const requestIdValue = newId(scope)
        const payload = Object.assign({}, options || ({}), {
            "requestId": requestIdValue,
            "environmentId": environmentId,
            "operation": operation
        })
        if (scope !== "lora") payload.scope = scope
        if (operation !== "describe") payload.expectedIdentity = clone(identity)
        pendingContext = {
            "requestId": requestIdValue,
            "operation": operation,
            "environmentId": environmentId,
            "fingerprint": synchronizedEnvironment,
            "identity": stableIdentity(identity),
            "startedAt": Date.now(),
            "query": operation === "library" ? JSON.stringify(payload.query) : "",
            "coverKey": operation === "cover" ? payload.body.key : ""
        }
        if (contextExtra && typeof contextExtra === "object")
            pendingContext = Object.assign(pendingContext, contextExtra)
        const read = ["describe", "library", "cover"].includes(operation)
        requestTimeout.interval = read ? (scope === "lora" ? 45000 : 55000)
                                       : (scope === "lora" ? 130000 : 155000)
        requestTimeout.restart()
        if (!adapter.sendCommand("lora.request", payload)) {
            if (pendingContext && pendingContext.requestId === requestIdValue)
                failRequest("宿主未接受资料库请求，请刷新后重试。", "invalid_payload", false)
            return false
        }
        return true
    }
    function clearPending() {
        requestTimeout.stop()
        pendingContext = null
    }
    function matchesPending(event) {
        return pendingContext !== null && event.requestId === pendingContext.requestId
                && event.environmentId === pendingContext.environmentId
                && environmentFingerprint === pendingContext.fingerprint
    }
    function writeOperationName(operation) {
        return ["model", "lora", "category", "covers", "delete-empty-category",
                "delete-lora-file"].includes(String(operation || ""))
    }
    function handleTimeout() {
        const operation = pendingContext ? pendingContext.operation : ""
        if (writeOperationName(operation)) {
            failRequest("资料库写入超时，结果尚未确认；草稿已保留，请刷新核对资料与文件。",
                        "timeout", true)
        } else {
            failRequest("资料库请求超时，请刷新重试。", "timeout", false)
        }
    }
    function failRequest(message, code, uncertainWrite) {
        const operation = pendingContext ? pendingContext.operation : ""
        const cardCoverKey = pendingContext && pendingContext.cardCover
                ? String(pendingContext.coverKey || "") : ""
        const hadRecovery = recovery !== null
        clearPending()
        if (hadRecovery) {
            recovery = null
            status = String(message || "刷新最新资料失败，草稿已保留。")
            if (editor) {
                editor = Object.assign({}, editor, {
                    "saving": false,
                    "message": status
                })
            }
            return
        }
        if (operation === "cover") {
            if (cardCoverKey) {
                failCardCoverLoad(cardCoverKey, message)
            } else if (editor && !localCoverData) {
                localCoverError = String(message || "封面读取失败。")
            }
            pumpCardCoverQueue()
            return
        }
        const write = writeOperationName(operation)
        const disconnectCodes = ["identity_mismatch", "environment_mismatch", "connection_error",
            "timeout", "bridge_error", "offline_unproven", "service_missing",
            "service_upgrade_required", "server_running", "invalid_environment"]
        if (operation === "describe" || disconnectCodes.includes(String(code || ""))) {
            connected = false
            identity = null
        }
        let text = String(message || "资料库操作失败。")
        if (uncertainWrite === true) {
            const prefix = "写入结果尚未确认，请刷新核对资料与文件；草稿已保留，不会自动重试。"
            if (text.indexOf("尚未确认") < 0 && text.indexOf("不确定") < 0)
                text = prefix + (text.length > 0 ? " " + text : "")
        }
        status = text
        if (editor && (editor.saving || write)) {
            const next = { "saving": false, "message": text }
            if (write) next.refreshBeforeSave = true
            editor = Object.assign({}, editor, next)
        }
        if (operation === "library" && libraryRefreshPending && connected && environmentReady)
            Qt.callLater(loadLibrary)
    }
    function refreshLibrary(force) {
        if (!environmentId || requestBusy) return
        if (!connected || force === true) {
            connected = false
            identity = null
            recovery = null
            if (environmentReady) {
                status = "正在连接资料库…"
                request("describe", {})
            }
            return
        }
        loadLibrary()
    }
    function loadLibrary() {
        if (!active || !connected || !environmentReady) return
        if (requestBusy) {
            libraryRefreshPending = true
            return
        }
        libraryRefreshPending = false
        request("library", { "query": queryPayload() })
    }
    function selectFilter(nextFilter, nextCategory) {
        searchTimer.stop()
        cardCoverQueue = []
        if (pendingContext && pendingContext.cardCover) clearPending()
        filter = nextFilter === "uncategorized" ? "uncategorized" : "categories"
        categoryId = nextCategory !== undefined ? String(nextCategory || "") : ""
        offset = 0
        loadLibrary()
    }
    function setQuery(value) {
        const next = String(value || "").slice(0, 200)
        if (next === query) return
        cardCoverQueue = []
        if (pendingContext && pendingContext.cardCover) clearPending()
        query = next
        offset = 0
        if (connected && active) {
            searchTimer.restart()
        } else {
            libraryRefreshPending = true
        }
    }
    function changePage(direction) {
        if (!connected || requestBusy) return
        cardCoverQueue = []
        offset = Math.max(0, offset + direction * limit)
        loadLibrary()
    }
    function openEditor(kind, record) {
        const cardCoverPending = pendingContext && pendingContext.cardCover === true
        if (!connected || !identity || (requestBusy && !cardCoverPending) || !environmentReady) return
        if (cardCoverPending) {
            const coverKey = String(pendingContext.coverKey || "")
            clearPending()
            if (coverKey && !cardCoverSource(coverKey) && !cardCoverFailures[coverKey]
                    && !cardCoverQueue.includes(coverKey)) {
                const queue = asList(cardCoverQueue).slice()
                queue.unshift(coverKey)
                cardCoverQueue = queue
            }
        }
        const recordState = String((record && record.state) || "")
        if (kind !== "category" && (recordState === "missing" || recordState === "ambiguous"
                || (record && (record.missing === true || record.ambiguous === true)))) {
            notify(recordState === "ambiguous" || (record && record.ambiguous === true)
                   ? "多个根目录存在同名模型，请先整理目录后再编辑。"
                   : "模型文件缺失，无法打开编辑。")
            pumpCardCoverQueue()
            return
        }
        let base = clone(record || ({}))
        if (kind === "category" && !base.id)
            base.id = newId("category").replace(/[^a-zA-Z0-9]/g, "")
        base.revision = Number(base.revision || 0)
        editor = {
            "kind": kind,
            "base": base,
            "values": {
                "name": String(base.name || ""),
                "parent": base.parent ? String(base.parent) : "",
                "cover": base.cover || null,
                "trigger": String(base.trigger || ""),
                "notes": String(base.notes || ""),
                "categories": asList(base.categories).map(function(value) { return String(value) })
            },
            "editedFields": [],
            "refreshBeforeSave": false,
            "saving": false,
            "message": "填写完成后点击保存。"
        }
        resetCover()
        confirmDelete = false
        if (/^[a-f0-9]{64}\.png$/.test(String(base.cover || "")))
            request("cover", { "body": { "key": base.cover } })
        else
            pumpCardCoverQueue()
    }
    function createCategory() {
        openEditor("category", {
            "id": "",
            "name": "",
            "parent": filter === "categories" ? categoryId : "",
            "cover": null,
            "revision": 0
        })
    }
    function closeEditor() {
        if (editor && editor.saving) return
        if (pendingContext && pendingContext.operation === "cover") clearPending()
        if (recovery !== null) {
            clearPending()
            recovery = null
        }
        editor = null
        confirmDelete = false
        resetCover()
        pumpCardCoverQueue()
    }
    function resetCover() {
        localCoverData = ""
        localCoverName = ""
        localCoverError = ""
        existingCoverUrl = ""
    }
    function cardCoverSource(key) {
        return String(cardCoverSources[String(key || "")] || "")
    }
    function cardCoverState(key) {
        const coverKey = String(key || "")
        if (!coverKey) return "无封面"
        if (cardCoverFailures[coverKey]) return String(cardCoverFailures[coverKey])
        if (cardCoverSources[coverKey]) return ""
        if (!/^[a-f0-9]{64}\.png$/.test(coverKey)) return "封面标识无效"
        return "正在加载封面…"
    }
    function loadCardCover(key) {
        const coverKey = String(key || "")
        if (!/^[a-f0-9]{64}\.png$/.test(coverKey)
                || cardCoverSources[coverKey] || cardCoverFailures[coverKey]
                || cardCoverQueue.includes(coverKey)) return
        if (pendingContext && pendingContext.operation === "cover"
                && pendingContext.coverKey === coverKey) return
        const queue = asList(cardCoverQueue).slice()
        queue.push(coverKey)
        cardCoverQueue = queue
        pumpCardCoverQueue()
    }
    function pumpCardCoverQueue() {
        if (requestBusy || movePending || editor || !active || !connected || !environmentReady
                || cardCoverQueue.length === 0) return
        if (libraryRefreshPending) {
            Qt.callLater(loadLibrary)
            return
        }
        const queue = asList(cardCoverQueue).slice()
        let coverKey = ""
        while (queue.length > 0 && coverKey.length === 0) {
            const candidate = String(queue.shift() || "")
            if (!cardCoverSources[candidate] && !cardCoverFailures[candidate]) coverKey = candidate
        }
        cardCoverQueue = queue
        if (!coverKey) return
        request("cover", { "body": { "key": coverKey } }, { "cardCover": true })
    }
    function failCardCoverLoad(key, message) {
        const coverKey = String(key || "")
        if (!coverKey) return
        const nextSources = clone(cardCoverSources)
        delete nextSources[coverKey]
        cardCoverSources = nextSources
        const nextFailures = clone(cardCoverFailures)
        nextFailures[coverKey] = String(message || "封面读取失败，刷新可重试。")
        cardCoverFailures = nextFailures
        pumpCardCoverQueue()
    }
    function failCardCoverImage(key) {
        failCardCoverLoad(key, "封面图片无法显示，刷新可重试。")
    }
    function scheduleCardCoverLoads() {
        if (!active || !connected || !environmentReady) return
        if (filter === "categories") {
            for (let index = 0; index < visibleCategories.length; ++index)
                loadCardCover(visibleCategories[index].cover)
        }
        for (let index = 0; index < visibleItems.length; ++index)
            loadCardCover(visibleItems[index].cover)
    }
    function pickCover(url) {
        if (!editor || editor.saving || !active || !environmentReady) return
        const bridge = adapter.mediaBridge
        const result = bridge ? bridge.prepareCover(url) : { "error": "宿主未提供封面图片读取。" }
        localCoverError = String(result.error || "")
        if (localCoverError) return
        localCoverData = result.data
        localCoverName = result.name
        editor = Object.assign({}, editor, { "message": "封面已选择，保存时上传。" })
    }
    function clearCover() {
        if (pendingContext && pendingContext.operation === "cover") clearPending()
        resetCover()
        updateEditorField("cover", null)
        pumpCardCoverQueue()
    }
    function markEdited(field) {
        if (!editor) return []
        const fields = asList(editor.editedFields).slice()
        if (fields.indexOf(field) < 0) fields.push(field)
        return fields
    }
    function updateEditorField(field, value) {
        if (!editor || editor.saving) return
        const values = clone(editor.values)
        values[field] = value
        editor = Object.assign({}, editor, {
            "values": values,
            "editedFields": markEdited(field),
            "message": "有未保存修改。"
        })
    }
    function toggleEditorCategory(id) {
        if (!editor || editor.saving) return
        const values = clone(editor.values)
        const list = asList(values.categories).slice()
        const index = list.indexOf(String(id))
        if (index >= 0) list.splice(index, 1)
        else list.push(String(id))
        values.categories = list
        editor = Object.assign({}, editor, {
            "values": values,
            "editedFields": markEdited("categories"),
            "message": "有未保存修改。"
        })
    }
    function saveMetadata() {
        if (!editor || !editor.saving) return
        if (!canWrite) {
            failRequest("当前无法写入资料库，请刷新后重试。", "", false)
            return
        }
        const body = clone(editor.values)
        body.name = String(body.name || "").trim()
        body.revision = Number(editor.base.revision || 0)
        if (editor.base.id) body.id = String(editor.base.id)
        if (editor.kind === "category") {
            body.scope = categoryScope
            body.parent = String(body.parent || "").trim() || null
        }
        if (editor.kind === "lora") {
            body.file = String(editor.base.file || "")
            if (Object.prototype.hasOwnProperty.call(editor.base, "strength_model"))
                body.strength_model = editor.base.strength_model
            if (Object.prototype.hasOwnProperty.call(editor.base, "strength_clip"))
                body.strength_clip = editor.base.strength_clip
        }
        const operation = editor.kind === "category" ? "category" : scope === "lora" ? "lora" : "model"
        editor = Object.assign({}, editor, { "saving": true, "message": "正在保存…" })
        request(operation, { "body": body, "confirmed": true })
    }
    function beginSaveAfterRefresh() {
        if (!editor || !editor.saving) return
        if (localCoverData) {
            request("covers", { "body": { "data": localCoverData }, "confirmed": true })
        } else {
            saveMetadata()
        }
    }
    function saveEditor() {
        if (!editor || editor.saving || !canWrite) return
        if (!String(editor.values.name || "").trim()) {
            editor = Object.assign({}, editor, { "message": "请填写名称。" })
            return
        }
        editor = Object.assign({}, editor, {
            "saving": true,
            "message": editor.refreshBeforeSave ? "正在核对最新资料…"
                       : localCoverData ? "正在上传封面…" : "正在保存…"
        })
        if (editor.refreshBeforeSave)
            startConflictRecovery("save", editor.base.id)
        else
            beginSaveAfterRefresh()
    }
    function askDelete() {
        if (!editor || !canWrite) return
        const base = editor.base
        if (editor.kind === "category" && Number(base.revision || 0) <= 0) return
        if (editor.kind !== "category" && (scope !== "lora" || !base.file || base.legacy
                || base.missing || base.ambiguous)) return
        confirmDelete = true
    }
    function deleteConfirmed() {
        if (!editor || editor.saving || !confirmDelete || !canWrite) return
        confirmDelete = false
        if (editor.refreshBeforeSave) {
            editor = Object.assign({}, editor, { "saving": true, "message": "正在核对最新资料…" })
            startConflictRecovery("delete", editor.base.id)
            return
        }
        performDelete()
    }
    function performDelete() {
        if (!editor || editor.saving || !canWrite) return
        const category = editor.kind === "category"
        const body = category
                ? { "id": String(editor.base.id || ""), "revision": Number(editor.base.revision || 0) }
                : { "file": String(editor.base.file || ""), "revision": Number(editor.base.revision || 0) }
        editor = Object.assign({}, editor, { "saving": true, "message": "正在删除…" })
        request(category ? "delete-empty-category" : "delete-lora-file",
                { "body": body, "confirmed": true })
    }
    function startConflictRecovery(action, recordId) {
        if (!connected || !identity || requestBusy || !environmentReady || !editor) return
        const recoveryFilter = filter
        const recoveryQuery = query.trim()
        const recoveryCategory = categoryId
        recovery = {
            "action": action,
            "recordId": String(recordId || ""),
            "filter": recoveryFilter,
            "category": recoveryCategory,
            "query": recoveryQuery,
            "offset": 0,
            "attempt": 0
        }
        request("library", { "query": recoveryQueryPayload(recovery) }, { "recovery": true })
    }
    function validLibraryResult(result) {
        if (!result || typeof result !== "object") return false
        if (!isListLike(result.categories) || !isListLike(result.items)) return false
        const totalValue = Number(result.total)
        if (!Number.isFinite(totalValue) || totalValue < 0) return false
        if (result.offset !== undefined) {
            const offsetValue = Number(result.offset)
            if (!Number.isInteger(offsetValue) || offsetValue < 0) return false
        }
        if (result.limit !== undefined) {
            const limitValue = Number(result.limit)
            if (!Number.isInteger(limitValue) || limitValue < 1 || limitValue > 200) return false
        }
        return true
    }
    function applyLibraryResult(result) {
        if (!validLibraryResult(result)) return false
        const nextCategories = asList(result.categories).filter(function(category) {
            return String(category.scope || "") === categoryScope
        })
        const previousCategory = currentCategory
        categories = nextCategories
        items = asList(result.items)
        total = Math.max(0, Number(result.total) || 0)
        offset = result.offset !== undefined ? Number(result.offset) : offset
        limit = result.limit !== undefined ? Number(result.limit) : limit
        if (categoryId.length > 0 && filter === "categories"
                && !categories.some(function(category) { return String(category.id || "") === categoryId })) {
            categoryId = previousCategory ? String(previousCategory.parent || "") : ""
            offset = 0
            libraryRefreshPending = true
        } else if (offset >= total && offset > 0) {
            offset = Math.max(0, Math.floor(Math.max(0, total - 1) / Math.max(1, limit)) * limit)
            libraryRefreshPending = true
        }
        cardCoverFailures = ({})
        scheduleCardCoverLoads()
        return true
    }
    function findRecoveryMatch() {
        if (!recovery || !editor) return null
        const recordId = String(recovery.recordId || "")
        const wantedFile = String(editor.base.file || "")
        if (editor.kind === "category")
            return categories.find(category => String(category.id || "") === recordId) || null
        for (let index = 0; index < items.length; ++index) {
            const item = items[index]
            if (wantedFile && String(item.file || "") === wantedFile) return item
        }
        return null
    }
    function handleRecoveryResult(event) {
        const context = recovery
        clearPending()
        if (!context || !editor) {
            recovery = null
            return
        }
        if (!validLibraryResult(event.result)) {
            recovery = null
            status = "最新资料返回格式无效，草稿已保留。"
            editor = Object.assign({}, editor, { "saving": false, "message": status })
            return
        }
        categories = asList(event.result.categories).filter(function(category) {
            return String(category.scope || "") === categoryScope
        })
        items = asList(event.result.items)
        total = Math.max(0, Number(event.result.total) || 0)
        const match = findRecoveryMatch()
        if (!match) {
            const nextOffset = Number(event.result.offset || 0) + items.length
            const more = editor.kind !== "category" && nextOffset > context.offset && nextOffset < total
            if (more) {
                context.offset = nextOffset
                request("library", { "query": recoveryQueryPayload(context) }, { "recovery": true })
                return
            }
            recovery = null
            status = context.action === "delete"
                    ? "最新资料中已不存在该记录，无需重复删除；草稿已保留。"
                    : "原记录已不存在，请关闭编辑器后重新打开或重新关联。"
            editor = Object.assign({}, editor, {
                "saving": false,
                "refreshBeforeSave": true,
                "message": status
            })
            return
        }
        const editedFields = asList(editor.editedFields)
        const mergedBase = clone(match)
        const latestValues = {
            "name": String(mergedBase.name || ""),
            "parent": mergedBase.parent ? String(mergedBase.parent) : "",
            "cover": mergedBase.cover || null,
            "trigger": String(mergedBase.trigger || ""),
            "notes": String(mergedBase.notes || ""),
            "categories": asList(mergedBase.categories).map(function(value) { return String(value) })
        }
        const draftValues = clone(editor.values)
        for (let index = 0; index < editedFields.length; ++index) {
            const field = editedFields[index]
            if (Object.prototype.hasOwnProperty.call(draftValues, field))
                latestValues[field] = draftValues[field]
        }
        mergedBase.revision = Number(mergedBase.revision || 0)
        editor = Object.assign({}, editor, {
            "base": mergedBase,
            "values": latestValues,
            "refreshBeforeSave": false,
            "saving": true,
            "message": context.action === "delete" ? "正在核对后删除…" : "正在核对后保存…"
        })
        recovery = null
        if (context.action === "delete")
            Qt.callLater(performDelete)
        else
            Qt.callLater(beginSaveAfterRefresh)
    }
    function handleResult(event) {
        if (event.type !== resultType || !matchesPending(event)) return
        const context = pendingContext
        if (context.operation !== "describe" && event.identity != null
                && stableIdentity(event.identity) !== context.identity) {
            connected = false
            identity = null
            failRequest("资料库身份已变化，请重新连接。")
            return
        }
        if (event.ok !== true || event.mode === "conflict" || event.mode === "error") {
            const message = typeof event.error === "string"
                    ? event.error : (event.error && event.error.message ? event.error.message : "资料库操作失败。")
            const code = String(event.code || (event.error && event.error.code) || "")
            failRequest(message, code, event.uncertain === true)
            return
        }
        if (context.recovery) {
            handleRecoveryResult(event)
            return
        }
        clearPending()
        if (context.operation === "describe") {
            const candidate = event.identity || (event.result && event.result.identity) || event.result
            if (!candidate || typeof candidate !== "object"
                    || typeof candidate.comfyPath !== "string"
                    || typeof candidate.userDirectory !== "string"
                    || typeof candidate.userId !== "string"
                    || typeof candidate.libraryPath !== "string"
                    || !isListLike(candidate.roots) || asList(candidate.roots).length === 0) {
                status = "宿主未提供完整资料库身份，已停用编辑。"
                connected = false
                identity = null
                return
            }
            identity = clone(candidate)
            connected = true
            status = ""
            Qt.callLater(loadLibrary)
            return
        }
        if (context.operation === "library") {
            if (context.query !== JSON.stringify(queryPayload())) {
                Qt.callLater(loadLibrary)
                return
            }
            if (!applyLibraryResult(event.result)) {
                status = "资料库返回格式无效，请刷新重试。"
                return
            }
            status = readOnlyService ? "当前服务不支持跨进程锁，资料库仅供浏览。" : ""
            if (libraryRefreshPending) Qt.callLater(loadLibrary)
            return
        }
        if (context.operation === "covers") {
            if (!editor || !editor.saving) return
            if (!event.result || !/^[a-f0-9]{64}\.png$/.test(String(event.result.cover || ""))) {
                failRequest("封面上传未返回有效引用，资料未保存。")
                return
            }
            existingCoverUrl = "data:image/png;base64," + localCoverData
            const uploadedSources = clone(cardCoverSources)
            uploadedSources[String(event.result.cover)] = existingCoverUrl
            cardCoverSources = uploadedSources
            localCoverData = ""
            localCoverName = ""
            editor = Object.assign({}, editor, {
                "values": Object.assign({}, editor.values, { "cover": event.result.cover })
            })
            Qt.callLater(saveMetadata)
            return
        }
        if (context.operation === "cover") {
            if (context.cardCover) {
                const cardResult = event.result
                if (cardResult && cardResult.mime === "image/png"
                        && typeof cardResult.data === "string"
                        && cardResult.data.length > 0 && cardResult.data.length <= 3 * 1024 * 1024
                        && /^[A-Za-z0-9+/=\r\n]+$/.test(cardResult.data)) {
                    const loadedSources = clone(cardCoverSources)
                    loadedSources[String(context.coverKey)] = "data:image/png;base64," + cardResult.data
                    cardCoverSources = loadedSources
                } else {
                    failCardCoverLoad(context.coverKey, "资料库返回的封面数据无效。")
                }
                pumpCardCoverQueue()
                return
            }
            if (!editor || localCoverData || editor.values.cover !== context.coverKey) return
            const result = event.result
            if (result && result.mime === "image/png" && typeof result.data === "string"
                    && result.data.length > 0 && result.data.length <= 3 * 1024 * 1024
                    && /^[A-Za-z0-9+/=\r\n]+$/.test(result.data)) {
                existingCoverUrl = "data:image/png;base64," + result.data
                const loadedSources = clone(cardCoverSources)
                loadedSources[String(context.coverKey)] = existingCoverUrl
                cardCoverSources = loadedSources
            } else {
                localCoverError = "资料库返回的封面数据无效。"
            }
            pumpCardCoverQueue()
            return
        }
        if (context.operation === "delete-empty-category" || context.operation === "delete-lora-file") {
            if (editor) {
                editor = null
                confirmDelete = false
                resetCover()
            }
            Qt.callLater(loadLibrary)
            return
        }
        // Save mutation succeeded.
        if (editor) {
            editor = Object.assign({}, editor, {
                "base": event.result && typeof event.result === "object"
                        ? clone(event.result) : editor.base,
                "saving": false,
                "editedFields": [],
                "refreshBeforeSave": false,
                "message": "保存已完成。"
            })
        }
        Qt.callLater(loadLibrary)
    }

    function syncEnvironmentAndRefresh() {
        if (launcherState.switchingEnvironment) return
        if (synchronizedEnvironment !== environmentFingerprint) {
            synchronizedEnvironment = environmentFingerprint
            environmentId = String(launcherState.currentProfileId || "")
            clearPending()
            searchTimer.stop()
            movePending = null
            recovery = null
            libraryRefreshPending = false
            identity = null
            connected = false
            cardCoverSources = ({})
            cardCoverFailures = ({})
            cardCoverQueue = []
            categories = []
            items = []
            total = 0
            offset = 0
            categoryId = ""
            filter = "categories"
            query = ""
            editor = null
            confirmDelete = false
            resetCover()
            coverDialog.close()
            status = environmentId ? "正在连接资料库…" : "尚未选择环境，请先在启动器中选择环境。"
        }
        if (active && environmentId && (!editor || !editor.saving))
            refreshLibrary(true)
    }

    onActiveChanged: if (active) Qt.callLater(syncEnvironmentAndRefresh)
    onEnvironmentFingerprintChanged: Qt.callLater(syncEnvironmentAndRefresh)
    Component.onCompleted: Qt.callLater(syncEnvironmentAndRefresh)

    Connections {
        target: view.launcherState
        function onSwitchingEnvironmentChanged() {
            if (!view.launcherState.switchingEnvironment)
                Qt.callLater(view.syncEnvironmentAndRefresh)
        }
    }

    Timer {
        id: searchTimer
        interval: 300
        onTriggered: view.loadLibrary()
    }
    Timer {
        id: requestTimeout
        onTriggered: {
            if (view.movePending) {
                view.movePending = null
                view.status = "移动结果尚未确认，请核对文件并刷新。"
            } else {
                view.handleTimeout()
            }
        }
    }
    Connections {
        target: view.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            if (type === "toast" && event.severity === "error") {
                if (event.command === "lora.request" && view.pendingContext
                        && event.requestId === view.pendingContext.requestId) {
                    view.failRequest(String(event.message || "资料库请求失败。"), String(event.code || ""), false)
                } else if (event.command === "models.move" && view.movePending
                           && event.requestId === view.movePending.requestId) {
                    requestTimeout.stop()
                    view.movePending = null
                    view.status = String(event.message || "移动失败，请检查文件。")
                }
                return
            }
            if (type === "models.moved") {
                if (!view.environmentReady || String(event.environmentId || "") !== view.environmentId
                        || String(event.scope || "") !== view.scope) return
                if (view.movePending && event.requestId !== view.movePending.requestId) return
                if (view.movePending) requestTimeout.stop()
                view.movePending = null
                if (event.ok !== true) {
                    view.status = String(event.error || "部分模型未能移入，请核对文件。")
                    return
                }
                view.query = ""
                view.selectFilter("categories", String(event.category || ""))
                return
            }
            view.handleResult(event)
        }
    }

    FileDialog {
        id: coverDialog
        title: "选择封面图片"
        fileMode: FileDialog.OpenFile
        nameFilters: ["图片 (*.png *.jpg *.jpeg *.webp *.gif *.bmp *.avif)"]
        onAccepted: view.pickCover(selectedFile)
    }

    DropArea {
        anchors.fill: parent
        z: 30
        keys: ["text/uri-list"]
        onEntered: function(drag) {
            if (drag.hasUrls) drag.acceptProposedAction()
        }
        onDropped: function(drop) {
            if (!drop.hasUrls || drop.urls.length === 0) return
            if (!view.canWrite || !view.identity) {
                view.notify("资料库尚未连接或当前不可写入。")
                return
            }
            if (!view.adapter.submitFiles) {
                view.notify("当前宿主未提供本地文件通道。")
                return
            }
            const payload = {
                "requestId": view.newId("move"),
                "environmentId": view.environmentId,
                "scope": view.scope,
                "category": view.categoryId,
                "expectedIdentity": view.clone(view.identity)
            }
            view.movePending = payload
            requestTimeout.interval = 155000
            requestTimeout.restart()
            if (view.adapter.submitFiles("models.move", payload, drop.urls)) {
                drop.acceptProposedAction()
            } else {
                requestTimeout.stop()
                view.movePending = null
                view.status = "未能提交移动请求，请检查文件路径。"
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            Layout.topMargin: 12
            spacing: 8
            CjTextField {
                Layout.fillWidth: true
                theme: view.theme
                text: view.query
                placeholderText: "搜索" + view.itemLabel
                maximumLength: 200
                onTextEdited: view.setQuery(text)
            }
            CjButton {
                theme: view.theme
                compact: true
                text: "刷新"
                enabled: !view.requestBusy && view.environmentId.length > 0
                onClicked: view.refreshLibrary(true)
            }
            CjButton {
                theme: view.theme
                compact: true
                text: "创建分类"
                enabled: view.canWrite && (!view.editor || !view.editor.saving)
                onClicked: view.createCategory()
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            visible: view.status.length > 0 || view.requestBusy
            Layout.preferredHeight: visible ? statusColumn.implicitHeight + 20 : 0
            radius: 10
            color: view.connected || view.requestBusy ? view.theme.panelRaised : view.theme.dangerSoft
            border.color: view.connected || view.requestBusy ? view.theme.border : view.theme.danger
            border.width: 1

            RowLayout {
                id: statusColumn
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8
                Text {
                    Layout.fillWidth: true
                    text: view.requestBusy
                          ? (view.pendingContext.operation === "describe" ? "正在连接资料库…" : "正在处理资料库请求…")
                          : view.status
                    color: view.connected || view.requestBusy ? view.theme.textMuted : view.theme.danger
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
                CjButton {
                    visible: !view.connected
                    theme: view.theme
                    compact: true
                    text: "重试连接"
                    enabled: !view.requestBusy && view.environmentId.length > 0
                    onClicked: view.refreshLibrary(true)
                }
            }
        }

        CjSectionTabs {
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            theme: view.theme
            items: [
                { "id": "categories", "label": "全部分类" },
                { "id": "uncategorized", "label": "未分类" + view.itemLabel }
            ]
            current: view.filter
            onSelected: function(id) { view.selectFilter(id, "") }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            visible: view.filter === "categories" && view.categoryId.length > 0
            spacing: 8
            CjButton {
                theme: view.theme
                compact: true
                text: "返回上一级"
                onClicked: {
                    const parent = view.currentCategory ? String(view.currentCategory.parent || "") : ""
                    view.selectFilter("categories", parent)
                }
            }
            Text {
                Layout.fillWidth: true
                text: view.categoryPath(view.categoryId)
                color: view.theme.textMuted
                font.pixelSize: 11
                elide: Text.ElideMiddle
            }
        }

        ScrollView {

            id: pageScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            clip: true
            contentWidth: pageScroll.availableWidth
            ScrollBar.vertical.policy: ScrollBar.AsNeeded

            ColumnLayout {

                width: pageScroll.availableWidth
                spacing: 12

                GridLayout {
                    Layout.fillWidth: true
                    visible: view.filter === "categories" && view.visibleCategories.length > 0
                    columns: view.width >= 1000 ? 4 : 3
                    columnSpacing: 10
                    rowSpacing: 10

                    Repeater {
                        model: view.visibleCategories
                        delegate: Rectangle {
                            id: categoryCard
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.preferredHeight: 210
                            radius: 10
                            color: view.theme.surface
                            border.color: view.theme.border
                            border.width: 1
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: view.selectFilter("categories", String(categoryCard.modelData.id || ""))
                            }
                            ColumnLayout {
                                anchors.fill: parent
                                spacing: 0
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    Layout.minimumHeight: 120
                                    color: view.theme.panelRaised
                                    clip: true
                                    Image {
                                        anchors.fill: parent
                                        anchors.margins: 5
                                        source: view.cardCoverSource(categoryCard.modelData.cover)
                                        visible: source.toString().length > 0
                                        fillMode: Image.PreserveAspectFit
                                        asynchronous: true
                                        cache: true
                                        onStatusChanged: {
                                            if (status === Image.Error && categoryCard.modelData.cover)
                                                view.failCardCoverImage(categoryCard.modelData.cover)
                                        }
                                    }
                                    Text {
                                        anchors.centerIn: parent
                                        text: "▧"
                                        color: view.theme.textFaint
                                        font.pixelSize: 32
                                        visible: view.cardCoverSource(categoryCard.modelData.cover).length === 0
                                    }
                                    Text {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        anchors.margins: 10
                                        horizontalAlignment: Text.AlignHCenter
                                        text: view.cardCoverState(categoryCard.modelData.cover)
                                        color: view.theme.textMuted
                                        font.pixelSize: 10
                                        elide: Text.ElideRight
                                        visible: text.length > 0
                                    }
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 42
                                    Layout.leftMargin: 10
                                    Layout.rightMargin: 8
                                    spacing: 6
                                    Text {
                                        Layout.fillWidth: true
                                        text: String(categoryCard.modelData.name || "")
                                        color: view.theme.text
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                    }
                                    CjButton {
                                        theme: view.theme
                                        compact: true
                                        text: "编辑"
                                        enabled: view.connected && (!view.editor || !view.editor.saving)
                                        onClicked: view.openEditor("category", categoryCard.modelData)
                                    }
                                }
                            }
                        }
                    }
                }

                GridLayout {
                    Layout.fillWidth: true
                    visible: view.visibleItems.length > 0
                    columns: view.width >= 1000 ? 4 : 3
                    columnSpacing: 10
                    rowSpacing: 10

                    Repeater {
                        model: view.visibleItems
                        delegate: Rectangle {
                            id: itemCard
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.preferredHeight: 190
                            radius: 10
                            color: view.theme.surface
                            border.color: view.theme.border
                            border.width: 1

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 9
                                spacing: 6
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    Layout.minimumHeight: 110
                                    radius: 8
                                    color: view.theme.panelRaised
                                    border.color: view.theme.border
                                    border.width: 1
                                    clip: true
                                    Image {
                                        anchors.fill: parent
                                        anchors.margins: 5
                                        source: view.cardCoverSource(itemCard.modelData.cover)
                                        visible: source.toString().length > 0
                                        fillMode: Image.PreserveAspectFit
                                        asynchronous: true
                                        cache: true
                                        onStatusChanged: {
                                            if (status === Image.Error && itemCard.modelData.cover)
                                                view.failCardCoverImage(itemCard.modelData.cover)
                                        }
                                    }
                                    Text {
                                        anchors.centerIn: parent
                                        text: "▧"
                                        color: view.theme.textFaint
                                        font.pixelSize: 28
                                        visible: view.cardCoverSource(itemCard.modelData.cover).length === 0
                                    }
                                    Text {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        anchors.margins: 8
                                        horizontalAlignment: Text.AlignHCenter
                                        text: view.cardCoverState(itemCard.modelData.cover)
                                        color: view.theme.textMuted
                                        font.pixelSize: 9
                                        elide: Text.ElideRight
                                        visible: text.length > 0
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: view.openEditor("lora", itemCard.modelData)
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: String(itemCard.modelData.name || "未命名" + view.itemLabel)
                                    color: view.theme.text
                                    font.pixelSize: 11
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: !!itemCard.modelData.missing
                                    text: "文件缺失"
                                    color: view.theme.danger
                                    font.pixelSize: 9
                                }
                            }
                        }
                    }
                }

                Text {
                    Layout.fillWidth: true
                    visible: view.connected && !view.requestBusy && !view.status && view.visibleItems.length === 0
                             && view.visibleCategories.length === 0
                    text: view.categoryOverview ? "暂无分类，点击“创建分类”开始。"
                          : "没有匹配的" + view.itemLabel + "。可调整搜索或分类。"
                    color: view.theme.textMuted
                    font.pixelSize: 12
                    horizontalAlignment: Text.AlignHCenter
                    topPadding: 34
                    bottomPadding: 34
                }

                Text {
                    Layout.fillWidth: true
                    visible: !view.connected && !view.requestBusy
                    text: view.environmentId.length > 0
                          ? "资料库尚未连接，点击“重试连接”或刷新。"
                          : "请先在启动器中选择或添加 ComfyUI 环境。"
                    color: view.theme.textMuted
                    font.pixelSize: 12
                    horizontalAlignment: Text.AlignHCenter
                    topPadding: 34
                    bottomPadding: 34
                }

                RowLayout {
                    Layout.fillWidth: true
                    visible: view.connected && !(view.categoryOverview && view.total === 0)
                    spacing: 8
                    CjButton {
                        theme: view.theme
                        compact: true
                        text: "上一页"
                        enabled: view.connected && view.offset > 0 && !view.requestBusy
                        onClicked: view.changePage(-1)
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "共 " + view.total + " 个" + view.itemLabel
                              + " · 第 " + (Math.floor(view.offset / view.limit) + 1) + " 页"
                        color: view.theme.textMuted
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                    }
                    CjButton {
                        theme: view.theme
                        compact: true
                        text: "下一页"
                        enabled: view.connected && view.offset + view.limit < view.total
                                 && !view.requestBusy
                        onClicked: view.changePage(1)
                    }
                }
            }
        }
    }

    Dialog {
        id: editorDialog
        objectName: "modelLibraryEditorDialog"
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: Math.min(650, Overlay.overlay ? Overlay.overlay.width - 48 : 650)
        modal: true
        focus: true
        closePolicy: view.editor && view.editor.saving ? Popup.NoAutoClose : Popup.CloseOnEscape
        padding: 20
        visible: view.editor !== null
        title: view.editor
               ? (view.editor.kind === "category"
                  ? (view.editor.base.revision > 0 ? "编辑分类" : "创建分类")
                  : "编辑" + view.itemLabel + "资料")
               : ""

        onClosed: if (view.editor && !view.editor.saving) view.closeEditor()

        background: Rectangle {
            radius: 14
            color: view.theme.surface
            border.color: view.theme.borderStrong
            border.width: 1
        }

        contentItem: ScrollView {
            id: editorScroll
            implicitHeight: Math.min(editorForm.implicitHeight,
                                     Math.max(0, Overlay.overlay ? Overlay.overlay.height - 92 : 600))
            contentWidth: availableWidth
            contentHeight: editorForm.implicitHeight
            clip: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            ColumnLayout {
            id: editorForm
            width: editorScroll.availableWidth
            spacing: 11
            RowLayout {
                Layout.fillWidth: true
                Text {
                    Layout.fillWidth: true
                    text: editorDialog.title
                    color: view.theme.text
                    font.pixelSize: 17
                    font.weight: Font.DemiBold
                }
                Text {
                    text: view.editor ? String(view.editor.message || "") : ""
                    color: view.theme.textMuted
                    font.pixelSize: 10
                    Layout.maximumWidth: 260
                    elide: Text.ElideRight
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: view.editor !== null && view.editor.kind !== "category"
                spacing: 4
                Text { text: "本地权重文件"; color: view.theme.textMuted; font.pixelSize: 11 }
                Text {
                    Layout.fillWidth: true
                    text: view.editor ? String(view.editor.base.file || "") : ""
                    color: view.theme.textFaint
                    font.family: "Cascadia Mono"
                    font.pixelSize: 10
                    elide: Text.ElideMiddle
                }
            }

            Text { text: "显示名称"; color: view.theme.textMuted; font.pixelSize: 11 }
            CjTextField {
                Layout.fillWidth: true
                theme: view.theme
                enabled: !!view.editor && !view.editor.saving
                text: view.editor ? String(view.editor.values.name || "") : ""
                maximumLength: 256
                onTextEdited: view.updateEditorField("name", text)
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: view.editor !== null && view.editor.kind !== "category" && view.scope === "lora"
                spacing: 4
                Text { text: "触发词"; color: view.theme.textMuted; font.pixelSize: 11 }
                TextArea {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 66
                    enabled: !!view.editor && !view.editor.saving
                    text: view.editor ? String(view.editor.values.trigger || "") : ""
                    color: view.theme.text
                    placeholderTextColor: view.theme.textFaint
                    font.pixelSize: 11
                    wrapMode: TextEdit.Wrap
                    background: Rectangle {
                        radius: 8
                        color: view.theme.field
                        border.color: view.theme.border
                        border.width: 1
                    }
                    onTextChanged: if (view.editor && text !== view.editor.values.trigger)
                        view.updateEditorField("trigger", text.slice(0, 32000))
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: view.editor !== null && view.editor.kind !== "category"
                spacing: 4
                Text { text: "备注"; color: view.theme.textMuted; font.pixelSize: 11 }
                TextArea {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 82
                    enabled: !!view.editor && !view.editor.saving
                    text: view.editor ? String(view.editor.values.notes || "") : ""
                    color: view.theme.text
                    placeholderTextColor: view.theme.textFaint
                    font.pixelSize: 11
                    wrapMode: TextEdit.Wrap
                    background: Rectangle {
                        radius: 8
                        color: view.theme.field
                        border.color: view.theme.border
                        border.width: 1
                    }
                    onTextChanged: if (view.editor && text !== view.editor.values.notes)
                        view.updateEditorField("notes", text.slice(0, 32000))
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: view.editor !== null && view.editor.kind !== "category"
                spacing: 5
                Text {
                    text: view.scope === "lora" ? "分类（支持多选）" : "分类（按首个选中的分类移动文件）"
                    color: view.theme.textMuted
                    font.pixelSize: 11
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: 8
                    Repeater {
                        model: view.categories
                        delegate: RowLayout {
                            id: categoryCheckRow
                            required property var modelData
                            spacing: 4
                            CjSwitch {
                                theme: view.theme
                                accessibleLabel: view.categoryPath(categoryCheckRow.modelData.id)
                                checked: !!view.editor && view.asList(view.editor.values.categories)
                                         .includes(String(categoryCheckRow.modelData.id))
                                enabled: !!view.editor && !view.editor.saving
                                onToggled: view.toggleEditorCategory(String(categoryCheckRow.modelData.id))
                            }
                            Text {
                                text: view.categoryPath(categoryCheckRow.modelData.id)
                                color: view.theme.text
                                font.pixelSize: 10
                            }
                        }
                    }
                }
                Text {
                    visible: view.categories.length === 0
                    text: "暂无分类，保存后可创建分类再分配。"
                    color: view.theme.textFaint
                    font.pixelSize: 10
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                CjButton {
                    theme: view.theme
                    compact: true
                    text: "选择封面图片"
                    enabled: !!view.editor && !view.editor.saving
                    onClicked: coverDialog.open()
                }
                CjButton {
                    theme: view.theme
                    compact: true
                    text: "清除封面"
                    enabled: !!view.editor && !view.editor.saving
                             && (!!view.localCoverData || !!view.editor.values.cover)
                    onClicked: view.clearCover()
                }
                Text {
                    Layout.fillWidth: true
                    text: view.localCoverName ? view.localCoverName
                          : view.editor && view.editor.values.cover ? "已有封面"
                          : "无封面"
                    color: view.theme.textFaint
                    font.pixelSize: 10
                    elide: Text.ElideMiddle
                }
            }
            Image {
                id: coverPreview
                source: view.localCoverData ? "data:image/png;base64," + view.localCoverData : view.existingCoverUrl
                visible: source.toString().length > 0
                Layout.fillWidth: true
                Layout.preferredHeight: 132
                fillMode: Image.PreserveAspectFit
                cache: false
                Accessible.name: "封面预览"
                onStatusChanged: if (coverPreview.status === Image.Error) view.localCoverError = "无法显示封面预览。"
            }
            Text {
                Layout.fillWidth: true
                visible: view.localCoverError.length > 0
                text: view.localCoverError
                color: view.theme.danger
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            Text {
                Layout.fillWidth: true
                visible: view.blockedByHost
                text: view.launcherState.running
                      ? "ComfyUI 正在运行，资料库当前为只读；停止环境后可保存修改。"
                      : "宿主正在执行任务，请稍后保存。"
                color: view.theme.textMuted
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                CjButton {
                    visible: !!view.editor
                           && (view.editor.kind === "category" ? view.editor.base.revision > 0
                               : view.scope === "lora" && !!view.editor.base.file
                                 && !view.editor.base.legacy && !view.editor.base.missing && !view.editor.base.ambiguous)
                    theme: view.theme
                    compact: true
                    destructive: true
                    text: view.editor && view.editor.kind === "category" ? "删除分类" : "删除" + view.itemLabel
                    enabled: view.canWrite && !!view.editor && !view.editor.saving
                    onClicked: view.askDelete()
                }
                Item { Layout.fillWidth: true }
                CjButton {
                    theme: view.theme
                    text: "取消"
                    enabled: !!view.editor && !view.editor.saving
                    onClicked: view.closeEditor()
                }
                CjButton {
                    theme: view.theme
                    tone: "primary"
                    text: view.editor && view.editor.saving ? "保存中…" : "保存"
                    enabled: view.canWrite && !!view.editor && !view.editor.saving
                    onClicked: view.saveEditor()
                }
            }
            }
        }
    }

    CjConfirmDialog {
        id: deleteDialog
        theme: view.theme
        title: "确认删除"
        message: view.editor
                 ? (view.editor.kind === "category"
                    ? "是否删除分类“" + String(view.editor.base.name || "") + "”？仅可删除空分类。"
                    : "是否删除" + view.itemLabel + "“" + String(view.editor.base.name || "")
                      + "”及其本地文件和专属附件？\n" + String(view.editor.base.file || ""))
                 : ""
        confirmText: "确认删除"
        destructive: true
        visible: view.confirmDelete
        onConfirmed: view.deleteConfirmed()
        onClosed: view.confirmDelete = false
    }
}
