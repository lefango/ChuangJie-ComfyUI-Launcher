pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12
import QtQuick.Dialogs 6.12

Item {
    id: page
    objectName: "materialsPage"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string currentRoute: "materials"
    property bool active: false
    signal navigate(string route)
    signal notify(string message)

    property var confirmedLibrary: ({
        "version": 1, "revision": 0, "categories": [], "materials": [],
        "legacyImported": false
    })
    property var library: ({
        "version": 1, "revision": 0, "categories": [], "materials": [],
        "legacyImported": false
    })
    property var operationQueue: []
    property var pendingRequests: ({})
    property bool initializing: false
    property bool initialized: false
    property bool flushing: false
    property bool retrying: false
    property string syncError: ""
    property string storageWarning: ""
    property string rootPath: ""
    property string statusMessage: ""
    property string query: ""
    property string categoryId: ""
    property string localImageName: ""
    property string localImageError: ""
    property var pendingUploadUrls: []
    property string pendingUploadCategory: ""
    property var categoryDraft: null
    property var materialDraft: null
    property var deleteDraft: null
    property var shareState: null
    property var shareSelection: null
    property var editingShare: null
    property bool shareSettingsOpen: false
    property bool shareManagerOpen: false
    property bool shareBusy: false
    property string shareError: ""
    property string shareFilter: "全部"
    property string shareConfirmToken: ""
    property string shareConfirmAction: ""
    property string shareDuration: "30"
    property string shareUnit: "minutes"
    property string shareNote: ""
    property bool shareProtect: false
    property string sharePassword: ""
    property bool shareReusePassword: false
    property string copiedShareToken: ""
    readonly property var mediaResolver: adapter.mediaBridge

    readonly property var categories: launcherState.asList(library.categories)
    readonly property var materials: launcherState.asList(library.materials)
    readonly property bool ready: initialized && !initializing
    readonly property bool pendingWork: operationQueue.length > 0
    readonly property var currentCategory: {
        for (let index = 0; index < categories.length; ++index)
            if (String(categories[index].id || "") === categoryId) return categories[index]
        return null
    }
    readonly property var rootCategories: {
        const result = categories.filter(function(item) { return !item.parent })
        result.sort(function(left, right) { return String(left.name || "").localeCompare(String(right.name || "")) })
        return result
    }
    readonly property var childCategories: {
        const result = categories.filter(function(item) { return String(item.parent || "") === categoryId })
        result.sort(function(left, right) { return String(left.name || "").localeCompare(String(right.name || "")) })
        return result
    }
    readonly property var visibleCategories: {
        if (query.trim().length > 0) return []
        return categoryId ? childCategories : rootCategories
    }
    readonly property var visibleMaterials: {
        const term = query.trim().toLowerCase()
        let items = materials
        if (term.length > 0) {
            items = materials.filter(function(item) {
                return (String(item.name || "") + "\n" + String(item.note || "") + "\n"
                        + page.categoryPath(item.categoryId)).toLowerCase().indexOf(term) >= 0
            })
        } else {
            items = materials.filter(function(item) { return String(item.categoryId || "") === categoryId })
        }
        return items.slice().sort(function(left, right) {
            return String(left.name || "").localeCompare(String(right.name || ""))
        })
    }
    readonly property var categoryChain: {
        const chain = []
        let current = currentCategory
        const seen = {}
        while (current && !seen[String(current.id)]) {
            seen[String(current.id)] = true
            chain.unshift(current)
            let parent = null
            for (let index = 0; index < categories.length; ++index)
                if (String(categories[index].id || "") === String(current.parent || "")) parent = categories[index]
            current = parent
        }
        return chain
    }
    readonly property var shareList: {
        if (!shareState) return []
        const items = launcherState.asList(shareState.shares).reverse()
        if (shareFilter === "全部") return items
        return items.filter(function(share) {
            const ended = share.cancelled === true || new Date(String(share.expiresAt || "")).getTime() <= Date.now()
            return shareFilter === "有效" ? !ended : ended
        })
    }
    readonly property int selectedShareCount: {
        if (!shareSelection) return 0
        if (shareSelection.all === true) {
            let excluded = 0
            const materialsMap = shareSelection.materials || ({})
            for (const key in materialsMap) if (materialsMap[key] === false) excluded += 1
            return Math.max(0, materials.length - excluded)
        }
        let count = 0
        for (let index = 0; index < materials.length; ++index)
            if (page.materialSelected(shareSelection, materials[index])) count += 1
        return count
    }
    readonly property string activeMaterialDraftCover: {
        if (materialDraft && materialDraft.cover) return String(materialDraft.cover)
        return ""
    }
    readonly property string activeCategoryDraftCover: {
        if (categoryDraft && categoryDraft.cover) return String(categoryDraft.cover)
        return ""
    }

    function newId(prefix) {
        return prefix + "-" + Date.now() + "-" + Math.floor(Math.random() * 1000000000)
    }
    function clone(value) {
        return JSON.parse(JSON.stringify(value === undefined ? null : value))
    }
    function resolvedMediaUrl(url) {
        if (!url) return ""
        const source = String(url)
        if (/^data:image\/(png|jpeg|webp|gif|bmp|avif);base64,/.test(source)) return source
        if (!mediaResolver) return ""
        const resolved = mediaResolver.resolveUrl(source)
        return resolved ? String(resolved) : ""
    }
    function categoryById(id) {
        for (let index = 0; index < categories.length; ++index)
            if (String(categories[index].id || "") === String(id || "")) return categories[index]
        return null
    }
    function categoryPath(id) {
        const parts = []
        let current = categoryById(id)
        const seen = {}
        while (current && !seen[String(current.id)]) {
            seen[String(current.id)] = true
            parts.unshift(String(current.name || ""))
            current = categoryById(current.parent)
        }
        return parts.join(" / ")
    }
    function categoryScopeIds(id) {
        const result = [String(id || "")]
        let changed = true
        while (changed) {
            changed = false
            for (let index = 0; index < categories.length; ++index) {
                const candidate = String(categories[index].id || "")
                if (result.indexOf(String(categories[index].parent || "")) >= 0
                        && result.indexOf(candidate) < 0) {
                    result.push(candidate)
                    changed = true
                }
            }
        }
        return result
    }
    function categoryMaterialCount(id) {
        const scope = categoryScopeIds(id)
        let count = 0
        for (let index = 0; index < materials.length; ++index)
            if (scope.indexOf(String(materials[index].categoryId || "")) >= 0) count += 1
        return count
    }
    function applyOperation(next, operation, body) {
        if (operation === "category.save") {
            next.categories = next.categories.filter(function(item) { return String(item.id) !== String(body.id) })
            next.categories.push({
                "id": String(body.id || ""),
                "name": String(body.name || ""),
                "parent": String(body.parent || ""),
                "cover": body.cover ? String(body.cover) : null
            })
        } else if (operation === "category.delete") {
            const scope = categoryScopeIdsFor(next.categories, body.id)
            next.categories = next.categories.filter(function(item) { return scope.indexOf(String(item.id)) < 0 })
            next.materials = next.materials.filter(function(item) { return scope.indexOf(String(item.categoryId || "")) < 0 })
        } else if (operation === "material.save") {
            next.materials = next.materials.filter(function(item) { return String(item.id) !== String(body.id) })
            next.materials.push({
                "id": String(body.id || ""),
                "name": String(body.name || ""),
                "categoryId": String(body.categoryId || ""),
                "note": String(body.note || ""),
                "cover": body.cover ? String(body.cover) : null,
                "updatedAt": new Date().toISOString()
            })
        } else if (operation === "material.delete") {
            next.materials = next.materials.filter(function(item) { return String(item.id) !== String(body.id) })
        }
    }
    function categoryScopeIdsFor(list, id) {
        const result = [String(id || "")]
        let changed = true
        while (changed) {
            changed = false
            for (let index = 0; index < list.length; ++index) {
                const candidate = String(list[index].id || "")
                if (result.indexOf(String(list[index].parent || "")) >= 0
                        && result.indexOf(candidate) < 0) {
                    result.push(candidate)
                    changed = true
                }
            }
        }
        return result
    }
    function rebuildLibrary() {
        const next = clone(confirmedLibrary)
        for (let index = 0; index < operationQueue.length; ++index) {
            const item = operationQueue[index]
            applyOperation(next, item.operation, item.body)
        }
        library = next
    }
    function sendRequest(operation, body, revision, callback) {
        const requestId = newId("materials")
        const pending = Object.assign({}, pendingRequests)
        pending[requestId] = { "callback": callback, "command": "materials.request",
                               "resultType": "materials.result", "expires": Date.now() + 120000 }
        pendingRequests = pending
        const payload = {
            "requestId": requestId,
            "operation": operation,
            "body": body || ({})
        }
        if (revision !== undefined && revision !== null) payload.revision = revision
        if (!adapter.sendCommand("materials.request", payload)) {
            const next = Object.assign({}, pendingRequests)
            if (Object.prototype.hasOwnProperty.call(next, requestId)) {
                delete next[requestId]
                pendingRequests = next
                callback(false, null, "未能提交素材库请求。")
            }
            return false
        }
        return true
    }
    function requestLibrary(callback) {
        return sendRequest("library", {}, null, function(ok, result, error) {
            if (ok) {
                confirmedLibrary = clone(result.library)
                rootPath = String(result.rootPath || rootPath)
                rebuildLibrary()
            }
            if (callback) callback(ok, result, error)
        })
    }
    function importLegacyIfNeeded() {
        const store = launcherState.localStore || (adapter.localStore ? adapter.localStore : null)
        if (!store || confirmedLibrary.legacyImported === true) return
        let legacy = null
        try {
            legacy = store.read("chuangjie.materials.library.v1")
        } catch (error) {
            legacy = null
        }
        if (!legacy || typeof legacy !== "object" || legacy.version !== 1
                || !Array.isArray(legacy.categories) || !Array.isArray(legacy.materials))
            return
        sendRequest("import", legacy, null, function(ok, result, error) {
            if (ok) {
                confirmedLibrary = clone(result.library)
                rootPath = String(result.rootPath || rootPath)
                rebuildLibrary()
                storageWarning = ""
            } else {
                storageWarning = "旧版素材缓存导入失败，原缓存已保留：" + String(error || "未知错误")
            }
        })
    }
    function initializeMaterials() {
        if (initializing) return
        initializing = true
        storageWarning = ""
        syncError = ""
        requestLibrary(function(ok, result, error) {
            initializing = false
            initialized = ok
            if (!ok) {
                storageWarning = String(error || "素材库读取失败，请刷新重试。")
                return
            }
            importLegacyIfNeeded()
        })
    }
    function enqueue(operation, body) {
        if (!ready) {
            notify("素材库正在读取，请稍后再操作。")
            return false
        }
        operationQueue = operationQueue.concat([{ "operation": operation, "body": body }])
        syncError = ""
        statusMessage = ""
        rebuildLibrary()
        flushQueue()
        return true
    }
    function flushQueue() {
        if (flushing || retrying || syncError.length > 0 || operationQueue.length === 0) return
        flushing = true
        const current = operationQueue[0]
        sendRequest(current.operation, current.body, Number(confirmedLibrary.revision) || 0,
                    function(ok, result, error) {
            flushing = false
            if (ok) {
                confirmedLibrary = clone(result.library)
                rootPath = String(result.rootPath || rootPath)
                operationQueue = operationQueue.slice(1)
                rebuildLibrary()
                flushQueue()
            } else {
                syncError = String(error || "素材库后台同步失败。")
                rebuildLibrary()
            }
        })
    }
    function retrySync() {
        if (retrying || flushing) return
        retrying = true
        syncError = ""
        requestLibrary(function(ok, result, error) {
            retrying = false
            if (!ok) {
                syncError = String(error || "素材库读取失败，待同步修改仍保留在本页。")
                return
            }
            const remaining = []
            for (let index = 0; index < operationQueue.length; ++index) {
                const command = operationQueue[index]
                if (command.operation === "category.delete") {
                    let exists = false
                    for (let categoryIndex = 0; categoryIndex < confirmedLibrary.categories.length; ++categoryIndex)
                        if (String(confirmedLibrary.categories[categoryIndex].id) === String(command.body.id)) exists = true
                    if (!exists) continue
                }
                if (command.operation === "material.delete") {
                    let exists = false
                    for (let materialIndex = 0; materialIndex < confirmedLibrary.materials.length; ++materialIndex)
                        if (String(confirmedLibrary.materials[materialIndex].id) === String(command.body.id)) exists = true
                    if (!exists) continue
                }
                remaining.push(command)
            }
            operationQueue = remaining
            rebuildLibrary()
            flushQueue()
        })
    }
    function discardPending() {
        if (retrying || flushing) return
        retrying = true
        syncError = ""
        requestLibrary(function(ok, result, error) {
            retrying = false
            if (ok) {
                operationQueue = []
                rebuildLibrary()
            } else {
                syncError = String(error || "无法核对素材库，待同步修改仍保留在本页。")
            }
        })
    }
    function openCreateCategory() {
        categoryDraft = {
            "id": newId("category"),
            "name": "",
            "parent": categoryId,
            "cover": null,
            "editing": false
        }
        localImageName = ""
        localImageError = ""
    }
    function openEditCategory(category) {
        if (!category) return
        categoryDraft = {
            "id": String(category.id || ""),
            "name": String(category.name || ""),
            "parent": String(category.parent || ""),
            "cover": category.cover || null,
            "editing": true
        }
        localImageName = ""
        localImageError = ""
    }
    function saveCategory() {
        if (!categoryDraft) return
        const name = String(categoryDraft.name || "").trim()
        if (!name) {
            notify("请输入分类名称。")
            return
        }
        for (let index = 0; index < categories.length; ++index) {
            const item = categories[index]
            if (String(item.id) !== String(categoryDraft.id)
                    && String(item.parent || "") === String(categoryDraft.parent || "")
                    && String(item.name || "").toLowerCase() === name.toLowerCase()) {
                notify("同一层级已存在同名分类。")
                return
            }
        }
        const body = {
            "id": String(categoryDraft.id || ""),
            "name": name,
            "parent": String(categoryDraft.parent || ""),
            "cover": categoryDraft.cover ? String(categoryDraft.cover) : ""
        }
        if (enqueue("category.save", body)) categoryDraft = null
    }
    function openMaterial(item) {
        if (!item) return
        materialDraft = {
            "id": String(item.id || ""),
            "name": String(item.name || ""),
            "categoryId": String(item.categoryId || ""),
            "note": String(item.note || ""),
            "cover": item.cover || null,
            "editing": true
        }
        localImageName = ""
        localImageError = ""
    }
    function openUploadMaterial(destination) {
        materialDraft = {
            "id": newId("material"),
            "name": "",
            "categoryId": destination === undefined ? categoryId : destination,
            "note": "",
            "cover": null,
            "editing": false
        }
        localImageName = ""
        localImageError = ""
    }
    function applyLocalImage(selection, forMaterial) {
        const draft = forMaterial ? materialDraft : categoryDraft
        if (!draft) return
        localImageError = String(selection.error || "")
        if (!selection.dataUrl) return
        localImageName = String(selection.name)
        const next = Object.assign({}, draft, { "cover": selection.dataUrl })
        if (forMaterial) {
            if (!next.editing && !String(next.name || "").trim())
                next.name = localImageName.replace(/\.[^.]+$/, "").slice(0, 120).trim() || "未命名素材"
            materialDraft = next
        } else {
            categoryDraft = next
        }
    }
    function clearCategoryCover() {
        if (!categoryDraft) return
        categoryDraft = Object.assign({}, categoryDraft, { "cover": null })
        localImageName = ""
        localImageError = ""
    }
    function openNextDroppedImage() {
        const files = pendingUploadUrls
        for (let index = 0; index < files.length; ++index) {
            const selection = mediaResolver.prepareMaterialImage(files[index])
            if (!selection.dataUrl) {
                notify(String(selection.error))
                continue
            }
            pendingUploadUrls = files.slice(index + 1)
            openUploadMaterial(pendingUploadCategory)
            applyLocalImage(selection, true)
            return true
        }
        pendingUploadUrls = []
        return false
    }
    function saveMaterial() {
        if (!materialDraft) return
        if (!materialDraft.editing && !materialDraft.cover) {
            notify(localImageError || "请选择要上传的图片。")
            return
        }
        const name = String(materialDraft.name || "").trim()
        if (!name) {
            notify("请输入素材名称。")
            return
        }
        for (let index = 0; index < materials.length; ++index) {
            const item = materials[index]
            if (String(item.id) !== String(materialDraft.id)
                    && String(item.categoryId || "") === String(materialDraft.categoryId || "")
                    && String(item.name || "").toLowerCase() === name.toLowerCase()) {
                notify("当前分类已存在同名素材。")
                return
            }
        }
        const body = {
            "id": String(materialDraft.id || ""),
            "name": name,
            "categoryId": String(materialDraft.categoryId || ""),
            "note": String(materialDraft.note || ""),
            "cover": materialDraft.cover ? String(materialDraft.cover) : ""
        }
        if (enqueue("material.save", body) && !openNextDroppedImage()) materialDraft = null
    }
    function askDeleteCategory(category) {
        if (!category) return
        deleteDraft = { "kind": "category", "id": String(category.id), "name": String(category.name || "") }
    }
    function askDeleteMaterial(item) {
        if (!item) return
        deleteDraft = { "kind": "material", "id": String(item.id), "name": String(item.name || "") }
    }
    function confirmDelete() {
        if (!deleteDraft) return
        const draft = deleteDraft
        if (draft.kind === "category") {
            const scope = categoryScopeIds(draft.id)
            const parent = categoryById(draft.id) ? String(categoryById(draft.id).parent || "") : ""
            if (enqueue("category.delete", { "id": draft.id })) {
                if (scope.indexOf(categoryId) >= 0) categoryId = parent
            }
        } else {
            enqueue("material.delete", { "id": draft.id })
        }
        deleteDraft = null
        materialDraft = null
        categoryDraft = null
    }

    // Share helpers
    function emptySelection(all) {
        return { "all": all === true, "categories": {}, "materials": {} }
    }
    function categorySelected(selection, id) {
        if (!selection) return false
        let current = String(id || "")
        const seen = {}
        while (current && !seen[current]) {
            seen[current] = true
            const map = selection.categories || ({})
            if (Object.prototype.hasOwnProperty.call(map, current)) return map[current] === true
            const category = categoryById(current)
            current = category ? String(category.parent || "") : ""
        }
        return selection.all === true
    }
    function materialSelected(selection, item) {
        if (!selection || !item) return false
        const map = selection.materials || ({})
        if (Object.prototype.hasOwnProperty.call(map, String(item.id)))
            return map[String(item.id)] === true
        return categorySelected(selection, item.categoryId)
    }
    function toggleShareMaterial(item) {
        if (!shareSelection || !item) return
        const next = clone(shareSelection)
        const desired = !materialSelected(next, item)
        if (desired === categorySelected(next, item.categoryId)) delete next.materials[String(item.id)]
        else next.materials[String(item.id)] = desired
        shareSelection = next
    }
    function toggleShareCategory(category) {
        if (!shareSelection || !category) return
        const next = clone(shareSelection)
        const desired = !categorySelected(next, category.id)
        const scope = categoryScopeIdsFor(categories, category.id)
        for (const id in next.categories)
            if (scope.indexOf(id) >= 0) delete next.categories[id]
        for (const id in next.materials) {
            let inScope = false
            for (let index = 0; index < materials.length; ++index)
                if (String(materials[index].id) === id && scope.indexOf(String(materials[index].categoryId || "")) >= 0)
                    inScope = true
            if (inScope) delete next.materials[id]
        }
        const parentSelected = category.parent ? categorySelected(next, category.parent) : (next.all === true)
        if (desired !== parentSelected) next.categories[String(category.id)] = desired
        shareSelection = next
    }
    function selectAllShare() {
        if (!shareSelection) return
        shareSelection = emptySelection(shareSelection.all !== true)
    }
    function runShare(action, body, callback) {
        if (shareBusy) return
        shareBusy = true
        shareError = ""
        const requestId = newId("share")
        const pending = Object.assign({}, pendingRequests)
        pending[requestId] = {
            "expires": Date.now() + 180000,
            "callback": function(ok, result, error) {
                page.shareBusy = false
                if (ok) {
                    page.shareState = {
                        "defaults": result.defaults || {},
                        "shares": page.launcherState.asList(result.shares),
                        "networkError": result.networkError || ""
                    }
                    page.shareError = String(result.networkError || "")
                    if (callback) callback(result)
                } else {
                    page.shareError = String(error || "分享操作失败。")
                    if (callback) callback(null)
                }
            },
            "command": "shares.request",
            "resultType": "shares.result"
        }
        pendingRequests = pending
        if (!adapter.sendCommand("shares.request", {
                "requestId": requestId,
                "action": action,
                "body": body || ({})
            }) && Object.prototype.hasOwnProperty.call(pendingRequests, requestId)) {
            const next = Object.assign({}, pendingRequests)
            delete next[requestId]
            pendingRequests = next
            shareBusy = false
            shareError = "未能提交分享请求。"
        }
    }
    function startShareSelection() {
        runShare("list", {}, function(result) {
            if (!result) return
            const defaults = result.defaults || {}
            page.shareSelection = defaults.selection
                    ? clone(defaults.selection) : page.emptySelection(false)
            page.editingShare = null
        })
    }
    function openShareManager() {
        shareManagerOpen = true
        runShare("list", {}, null)
    }
    function beginShareSettings() {
        if (!shareSelection) return
        const defaults = shareState && shareState.defaults ? shareState.defaults : ({})
        shareDuration = String(defaults.duration || 30)
        shareUnit = String(defaults.unit || "minutes")
        shareNote = String(defaults.note || "")
        shareProtect = defaults.hasPassword === true
        shareReusePassword = defaults.hasPassword === true
        sharePassword = ""
        shareError = ""
        shareSettingsOpen = true
    }
    function beginEditShare(share) {
        if (!share) return
        shareManagerOpen = false
        editingShare = share
        shareSelection = share.selection ? clone(share.selection) : emptySelection(false)
        beginShareSettings()
    }
    function submitShareSettings() {
        if (!shareSelection || shareBusy) return
        if (editingShare) {
            runShare("edit", {
                "token": String(editingShare.token || ""),
                "selection": shareSelection
            }, function(result) {
                if (!result) return
                page.shareSettingsOpen = false
                page.editingShare = null
                page.shareSelection = null
                page.openShareManager()
            })
            return
        }
        const duration = Number(shareDuration)
        if (!Number.isFinite(duration) || duration < 1) {
            shareError = "分享时间必须为正整数。"
            return
        }
        if (shareProtect && !shareReusePassword && sharePassword.trim().length === 0) {
            shareError = "请填写下载密码，或选择沿用上次密码。"
            return
        }
        runShare("create", {
            "selection": shareSelection,
            "duration": Math.round(duration),
            "unit": shareUnit === "hours" ? "hours" : "minutes",
            "note": shareNote,
            "password": shareProtect && !shareReusePassword ? sharePassword : "",
            "reusePassword": shareProtect && shareReusePassword
        }, function(result) {
            if (!result) return
            page.shareSettingsOpen = false
            page.shareSelection = null
            page.editingShare = null
            page.openShareManager()
        })
    }
    function requestShareChange(action, share) {
        if (!share) return
        runShare(action, { "token": String(share.token || "") }, null)
    }
    function copyShareUrl(share) {
        if (!share || !share.url) return
        shareClipboard.text = String(share.url)
        shareClipboard.selectAll()
        shareClipboard.copy()
        shareClipboard.clear()
        copiedShareToken = String(share.token || "")
        notify("分享地址已复制。")
    }
    TextEdit {
        id: shareClipboard
        visible: false
        textFormat: TextEdit.PlainText
    }
    function formatUpdatedAt(value) {
        const time = new Date(String(value || ""))
        return isNaN(time.getTime()) ? "未知" : Qt.formatDateTime(time, "yyyy-MM-dd HH:mm")
    }
    function validList(value) {
        return !!value && typeof value === "object" && typeof value.length === "number"
    }
    Timer {
        interval: 1000
        repeat: true
        running: page.initializing || page.flushing || page.retrying || page.shareBusy
                 || Object.keys(page.pendingRequests).length > 0
        onTriggered: {
            const now = Date.now()
            for (const id of Object.keys(page.pendingRequests)) {
                const entry = page.pendingRequests[id]
                if (entry && entry.expires <= now) {
                    const next = Object.assign({}, page.pendingRequests)
                    delete next[id]
                    page.pendingRequests = next
                    entry.callback(false, null, "请求超时，请刷新后重试。")
                }
            }
        }
    }
    function shareScopeText(share) {
        if (!share || !share.selection) return ""
        if (share.selection.all === true) return "全部素材"
        const ids = Object.keys(share.selection.materials || {})
        let selected = 0
        for (const id in (share.selection.materials || {}))
            if (share.selection.materials[id] === true) selected += 1
        return selected > 0 ? selected + " 张单独选择" : "按分类选择"
    }

    function initializeIfActive() {
        if (active && !initialized) initializeMaterials()
    }
    onActiveChanged: if (active) Qt.callLater(page.initializeIfActive)
    Component.onCompleted: if (active) Qt.callLater(page.initializeIfActive)

    Connections {
        target: page.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            const requestId = String(event.requestId || "")
            if (!Object.prototype.hasOwnProperty.call(page.pendingRequests, requestId)) return
            const entry = page.pendingRequests[requestId]
            const rejected = type === "toast" && event.severity !== "info"
                && (!event.command || event.command === entry.command)
            if (type !== entry.resultType && !rejected) return
            const pending = Object.assign({}, page.pendingRequests)
            delete pending[requestId]
            page.pendingRequests = pending
            if (typeof entry.callback !== "function") return
            if (rejected || event.ok !== true) {
                entry.callback(false, null, String(event.error || event.message
                    || (entry.resultType === "shares.result" ? "分享操作失败。" : "素材库操作失败。")))
                return
            }
            const valid = type === "shares.result" ? page.validList(event.shares)
                : event.library && page.validList(event.library.categories)
                  && page.validList(event.library.materials) && Number.isInteger(event.library.revision)
                  && event.library.revision >= 0
            if (!valid) {
                entry.callback(false, null, "服务返回的数据不完整，请刷新后重试。")
                return
            }
            entry.callback(true, event, "")
        }
    }

    FileDialog {
        id: materialImageDialog
        title: "选择素材图片"
        fileMode: FileDialog.OpenFile
        nameFilters: ["图片 (*.png *.jpg *.jpeg *.webp *.gif *.bmp *.avif)", "所有文件 (*)"]
        onAccepted: page.applyLocalImage(page.mediaResolver.prepareMaterialImage(selectedFile), true)
    }

    FileDialog {
        id: categoryImageDialog
        title: "选择分类封面"
        fileMode: FileDialog.OpenFile
        nameFilters: ["图片 (*.png *.jpg *.jpeg *.webp *.gif *.bmp *.avif)", "所有文件 (*)"]
        onAccepted: page.applyLocalImage(page.mediaResolver.prepareMaterialImage(selectedFile), false)
    }

    DropArea {
        objectName: "materialsFileDropArea"
        anchors.fill: parent
        z: 40
        enabled: page.active && !page.materialDraft && !page.categoryDraft
        onEntered: function(drag) {
            if (drag.hasUrls && (drag.supportedActions & Qt.CopyAction))
                drag.accept(Qt.CopyAction)
            else
                drag.accepted = false
        }
        onDropped: function(drop) {
            if (!drop.hasUrls || drop.urls.length === 0 || !(drop.supportedActions & Qt.CopyAction)) return
            if (!page.ready) {
                page.notify("素材库正在读取，请稍后再导入图片。")
                return
            }
            drop.accept(Qt.CopyAction)
            page.pendingUploadUrls = Array.from(drop.urls)
            page.pendingUploadCategory = page.categoryId
            page.openNextDroppedImage()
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
                Layout.preferredWidth: 240
                theme: page.theme
                items: page.launcherState.materialTabs
                current: "materials"
                onSelected: function(id) { page.navigate(id) }
            }

            CjPageHeader {
                Layout.fillWidth: true
                theme: page.theme
                eyebrow: "素材管理"
                title: "素材库"
                description: "管理图片素材、分类与分享；素材原图由启动器受限媒体服务提供。"
            }

            CjCard {
                Layout.fillWidth: true
                theme: page.theme

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    CjTextField {
                        Layout.fillWidth: true
                        theme: page.theme
                        text: page.query
                        placeholderText: "搜索素材名称、备注或分类"
                        onTextEdited: page.query = text
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "刷新素材库"
                        enabled: !page.initializing && !page.pendingWork
                        onClicked: page.initializeMaterials()
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "上传素材"
                        enabled: page.ready && !page.pendingWork
                        onClicked: page.openUploadMaterial()
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "创建分类"
                        enabled: page.ready && !page.pendingWork
                        onClicked: page.openCreateCategory()
                    }
                    CjButton {
                        theme: page.theme
                        compact: true
                        text: "分享管理"
                        enabled: page.ready && !page.shareBusy
                        onClicked: page.openShareManager()
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: page.shareSelection !== null
                Layout.preferredHeight: visible ? selectionColumn.implicitHeight + 22 : 0
                radius: 11
                color: page.theme.accentSoft
                border.color: page.theme.borderStrong
                border.width: 1

                ColumnLayout {
                    id: selectionColumn
                    anchors.fill: parent
                    anchors.margins: 11
                    spacing: 8
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Text {
                                text: page.editingShare ? "编辑分享范围" : "选择要分享的素材"
                                color: page.theme.text
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                            }
                            Text {
                                Layout.fillWidth: true
                                text: page.shareSelection && page.shareSelection.all === true
                                      ? "当前已选择全部素材（包含之后新增的素材），可点选单张排除。"
                                      : "点击分类或图片切换选择；已选 " + page.selectedShareCount + " 张。"
                                color: page.theme.textMuted
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                            }
                        }
                        CjButton {
                            theme: page.theme
                            compact: true
                            text: page.shareSelection && page.shareSelection.all === true ? "取消全选" : "全部分享"
                            enabled: !page.shareBusy
                            onClicked: page.selectAllShare()
                        }
                        CjButton {
                            theme: page.theme
                            compact: true
                            tone: "primary"
                            text: page.editingShare ? "设置并保存" : "下一步"
                            enabled: !page.shareBusy
                            onClicked: page.beginShareSettings()
                        }
                        CjButton {
                            theme: page.theme
                            compact: true
                            text: "取消分享"
                            enabled: !page.shareBusy
                            onClicked: {
                                page.shareSelection = null
                                page.editingShare = null
                                page.shareError = ""
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: page.storageWarning.length > 0 || page.syncError.length > 0
                           || page.statusMessage.length > 0 || page.pendingWork
                Layout.preferredHeight: visible ? statusColumn.implicitHeight + 22 : 0
                radius: 10
                color: page.syncError.length > 0 ? page.theme.dangerSoft : page.theme.panelRaised
                border.color: page.syncError.length > 0 ? page.theme.danger : page.theme.border
                border.width: 1

                ColumnLayout {
                    id: statusColumn
                    anchors.fill: parent
                    anchors.margins: 11
                    spacing: 7
                    Text {
                        Layout.fillWidth: true
                        text: page.storageWarning || page.syncError || page.statusMessage
                              || ("后台同步 " + page.operationQueue.length + " 项，可继续操作。")
                        color: page.syncError.length > 0 ? page.theme.danger : page.theme.textMuted
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                    RowLayout {
                        visible: page.syncError.length > 0
                        spacing: 8
                        CjButton {
                            theme: page.theme
                            compact: true
                            text: "重试同步"
                            enabled: !page.retrying
                            onClicked: page.retrySync()
                        }
                        CjButton {
                            theme: page.theme
                            compact: true
                            text: "撤回待同步修改"
                            enabled: !page.retrying
                            onClicked: page.discardPending()
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                visible: page.categoryId.length > 0
                spacing: 8
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "返回上一级"
                    onClicked: {
                        const parent = page.currentCategory ? String(page.currentCategory.parent || "") : ""
                        page.categoryId = parent
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: page.categoryChain.map(function(item) { return String(item.name || "") }).join(" / ")
                    color: page.theme.textMuted
                    font.pixelSize: 11
                    elide: Text.ElideMiddle
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "新建子分类"
                    enabled: page.ready && !page.pendingWork
                    onClicked: page.openCreateCategory()
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "上传到此分类"
                    enabled: page.ready && !page.pendingWork
                    onClicked: page.openUploadMaterial()
                }
            }

            Text {
                Layout.fillWidth: true
                visible: page.visibleCategories.length === 0 && page.visibleMaterials.length === 0
                         && page.ready
                text: page.query.trim().length > 0 ? "没有匹配的素材。"
                      : page.categoryId.length > 0 ? "当前分类暂无素材。" : "素材库为空，点击“创建分类”或“上传素材”开始。"
                color: page.theme.textMuted
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                topPadding: 34
                bottomPadding: 34
            }

            GridLayout {
                Layout.fillWidth: true
                visible: page.visibleCategories.length > 0 || page.visibleMaterials.length > 0
                columns: pageScroll.availableWidth >= 1060 ? 4 : 3
                columnSpacing: 12
                rowSpacing: 12

                Repeater {
                    model: page.visibleCategories
                    delegate: Rectangle {
                        id: categoryCard
                        required property var modelData
                        readonly property bool shareChosen: page.shareSelection !== null
                                                           && page.categorySelected(page.shareSelection, modelData.id)
                        Layout.fillWidth: true
                        Layout.preferredHeight: 186
                        radius: 11
                        color: page.theme.surface
                        border.color: categoryCard.shareChosen ? page.theme.accent : page.theme.border
                        border.width: categoryCard.shareChosen ? 2 : 1

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 9
                            spacing: 6

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 122
                                radius: 8
                                color: page.theme.panelRaised
                                border.color: page.theme.border
                                border.width: 1
                                clip: true

                                Image {
                                    id: categoryCover
                                    anchors.fill: parent
                                    anchors.margins: 1
                                    source: page.resolvedMediaUrl(categoryCard.modelData.cover)
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                    visible: source.toString().length > 0 && status !== Image.Error
                                }
                                ColumnLayout {
                                    anchors.centerIn: parent
                                    visible: page.resolvedMediaUrl(categoryCard.modelData.cover).length === 0
                                             || categoryCover.status === Image.Error
                                    spacing: 2
                                    Text {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: "▱"
                                        color: page.theme.textFaint
                                        font.pixelSize: 26
                                    }
                                    Text {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: categoryCard.modelData.cover
                                              ? (page.resolvedMediaUrl(categoryCard.modelData.cover).length === 0
                                                 ? "封面地址未解析" : "封面无法解码")
                                              : "分类"
                                        color: page.theme.textMuted
                                        font.pixelSize: 10
                                    }
                                }
                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.bottom: parent.bottom
                                    anchors.margins: 7
                                    width: countText.implicitWidth + 14
                                    height: 22
                                    radius: 6
                                    color: page.theme.surface
                                    border.color: page.theme.border
                                    border.width: 1
                                    Text {
                                        id: countText
                                        anchors.centerIn: parent
                                        text: page.categoryMaterialCount(categoryCard.modelData.id) + " 个素材"
                                        color: page.theme.textMuted
                                        font.pixelSize: 10
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        if (page.shareSelection) page.toggleShareCategory(categoryCard.modelData)
                                        else page.categoryId = String(categoryCard.modelData.id || "")
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 4
                                Text {
                                    Layout.fillWidth: true
                                    text: String(categoryCard.modelData.name || "")
                                    color: page.theme.text
                                    font.pixelSize: 11
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                                Text {
                                    visible: categoryCard.shareChosen
                                    text: "✓ 已选"
                                    color: page.theme.accent
                                    font.pixelSize: 10
                                }
                                CjButton {
                                    visible: page.shareSelection === null
                                    theme: page.theme
                                    compact: true
                                    text: "编辑"
                                    onClicked: page.openEditCategory(categoryCard.modelData)
                                }
                            }
                        }
                    }
                }

                Repeater {
                    model: page.visibleMaterials
                    delegate: Rectangle {
                        id: materialCard
                        required property var modelData
                        readonly property bool shareChosen: page.shareSelection !== null
                                                           && page.materialSelected(page.shareSelection, modelData)
                        Layout.fillWidth: true
                        Layout.preferredHeight: 186
                        radius: 11
                        color: page.theme.surface
                        border.color: materialCard.shareChosen ? page.theme.accent : page.theme.border
                        border.width: materialCard.shareChosen ? 2 : 1

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 9
                            spacing: 6

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 122
                                radius: 8
                                color: page.theme.panelRaised
                                border.color: page.theme.border
                                border.width: 1
                                clip: true

                                Image {
                                    id: materialCover
                                    anchors.fill: parent
                                    anchors.margins: 1
                                    source: page.resolvedMediaUrl(materialCard.modelData.cover)
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                    visible: source.toString().length > 0 && status !== Image.Error
                                }
                                ColumnLayout {
                                    anchors.centerIn: parent
                                    visible: page.resolvedMediaUrl(materialCard.modelData.cover).length === 0
                                             || materialCover.status === Image.Error
                                    spacing: 2
                                    Text {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: "▧"
                                        color: page.theme.textFaint
                                        font.pixelSize: 26
                                    }
                                    Text {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: materialCard.modelData.cover
                                              ? (page.resolvedMediaUrl(materialCard.modelData.cover).length === 0
                                                 ? "原图地址未解析" : "原图无法解码")
                                              : "无封面"
                                        color: page.theme.textMuted
                                        font.pixelSize: 10
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        if (page.shareSelection) page.toggleShareMaterial(materialCard.modelData)
                                        else page.openMaterial(materialCard.modelData)
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 4
                                Text {
                                    Layout.fillWidth: true
                                    text: String(materialCard.modelData.name || "")
                                    color: page.theme.text
                                    font.pixelSize: 11
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                                Text {
                                    visible: materialCard.shareChosen
                                    text: "✓ 已选"
                                    color: page.theme.accent
                                    font.pixelSize: 10
                                }
                            }
                        }
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                text: page.rootPath.length > 0 ? "素材库目录：" + page.rootPath : ""
                color: page.theme.textFaint
                font.family: "Cascadia Mono"
                font.pixelSize: 10
                elide: Text.ElideMiddle
            }
        }
    }

    Dialog {
        id: categoryDialog
        objectName: "materialCategoryDialog"
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: Math.min(560, Overlay.overlay ? Overlay.overlay.width - 48 : 560)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 20
        visible: page.categoryDraft !== null
        title: page.categoryDraft && page.categoryDraft.editing ? "编辑分类" : "创建分类"

        onClosed: {
            page.categoryDraft = null
            page.localImageName = ""
            page.localImageError = ""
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
                text: page.categoryDraft && page.categoryDraft.editing ? "编辑分类" : "创建分类"
                color: page.theme.text
                font.pixelSize: 17
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                text: "分类名称会成为素材库中的目录名称，不能包含 Windows 非法字符。"
                color: page.theme.textMuted
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            Text { text: "分类名称"; color: page.theme.textMuted; font.pixelSize: 11 }
            CjTextField {
                Layout.fillWidth: true
                theme: page.theme
                text: page.categoryDraft ? String(page.categoryDraft.name || "") : ""
                placeholderText: "例如：风景、角色、风格"
                maximumLength: 80
                onTextEdited: if (page.categoryDraft) page.categoryDraft.name = text
            }
            RowLayout {
                spacing: 8
                Image {
                    id: categoryCoverPreview
                    objectName: "materialCategoryCoverPreview"
                    Layout.preferredWidth: 64
                    Layout.preferredHeight: 64
                    visible: page.activeCategoryDraftCover.length > 0
                    source: page.resolvedMediaUrl(page.activeCategoryDraftCover)
                    sourceSize.width: 128
                    sourceSize.height: 128
                    fillMode: Image.PreserveAspectFit
                    cache: false
                    asynchronous: true
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "选择封面图片"
                    onClicked: categoryImageDialog.open()
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    visible: page.activeCategoryDraftCover.length > 0
                    text: "移除封面"
                    onClicked: page.clearCategoryCover()
                }
                Text {
                    Layout.fillWidth: true
                    text: categoryCoverPreview.status === Image.Loading ? "正在加载预览…"
                          : page.localImageName.length > 0 ? page.localImageName
                          : page.categoryDraft && page.categoryDraft.cover ? "已有封面"
                          : "未设置封面"
                    color: page.theme.textFaint
                    font.pixelSize: 10
                    elide: Text.ElideMiddle
                }
            }
            Text {
                Layout.fillWidth: true
                visible: text.length > 0
                text: page.localImageError || (categoryCoverPreview.status === Image.Error ? "无法显示封面预览。" : "")
                color: page.theme.danger
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                CjButton {
                    visible: page.categoryDraft && page.categoryDraft.editing
                    theme: page.theme
                    destructive: true
                    text: "删除分类"
                    onClicked: {
                        const target = page.categoryById(page.categoryDraft.id)
                        if (target) {
                            page.categoryDraft = null
                            page.askDeleteCategory(target)
                        }
                    }
                }
                Item { Layout.fillWidth: true }
                CjButton {
                    theme: page.theme
                    text: "取消"
                    onClicked: categoryDialog.close()
                }
                CjButton {
                    theme: page.theme
                    tone: "primary"
                    text: page.categoryDraft && page.categoryDraft.editing ? "保存分类" : "创建分类"
                    onClicked: page.saveCategory()
                }
            }
        }
    }

    Dialog {
        id: materialDialog
        objectName: "materialEditorDialog"
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: Math.min(640, Overlay.overlay ? Overlay.overlay.width - 48 : 640)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 20
        visible: page.materialDraft !== null
        title: page.materialDraft && page.materialDraft.editing ? "编辑素材" : "上传素材"

        onClosed: {
            page.materialDraft = null
            page.pendingUploadUrls = []
            page.localImageName = ""
            page.localImageError = ""
        }

        background: Rectangle {
            radius: 14
            color: page.theme.surface
            border.color: page.theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 11
            Text {
                Layout.fillWidth: true
                text: page.materialDraft && page.materialDraft.editing ? "编辑素材" : "上传素材"
                color: page.theme.text
                font.pixelSize: 17
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                text: "素材名称与提示词会同步写入素材目录；原图由启动器受限媒体服务读取。"
                color: page.theme.textMuted
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 12
                rowSpacing: 9
                Text { text: "素材名称"; color: page.theme.textMuted; font.pixelSize: 11 }
                CjTextField {
                    Layout.fillWidth: true
                    theme: page.theme
                    text: page.materialDraft ? String(page.materialDraft.name || "") : ""
                    placeholderText: "素材名称"
                    maximumLength: 120
                    onTextEdited: if (page.materialDraft) page.materialDraft.name = text
                }
                Text { text: "所属分类"; color: page.theme.textMuted; font.pixelSize: 11 }
                CjComboBox {
                    Layout.fillWidth: true
                    theme: page.theme
                    model: ["未分类"].concat(page.categories.map(function(item) {
                        return page.categoryPath(item.id)
                    }))
                    currentIndex: {
                        if (!page.materialDraft || !page.materialDraft.categoryId) return 0
                        for (let index = 0; index < page.categories.length; ++index)
                            if (String(page.categories[index].id) === String(page.materialDraft.categoryId)) return index + 1
                        return 0
                    }
                    onActivated: function(index) {
                        if (!page.materialDraft) return
                        page.materialDraft.categoryId = index > 0 && index - 1 < page.categories.length
                                ? String(page.categories[index - 1].id) : ""
                    }
                }
            }
            Text { text: "提示词 / 备注"; color: page.theme.textMuted; font.pixelSize: 11 }
            TextArea {
                Layout.fillWidth: true
                Layout.preferredHeight: 118
                text: page.materialDraft ? String(page.materialDraft.note || "") : ""
                placeholderText: "填写提示词、用途或备注…"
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
                onTextChanged: if (page.materialDraft && text !== page.materialDraft.note)
                    page.materialDraft.note = text.slice(0, 100000)
            }
            RowLayout {
                spacing: 8
                Image {
                    id: materialPreview
                    objectName: "materialImagePreview"
                    Layout.preferredWidth: 96
                    Layout.preferredHeight: 96
                    visible: page.activeMaterialDraftCover.length > 0
                    source: page.resolvedMediaUrl(page.activeMaterialDraftCover)
                    sourceSize.width: 192
                    sourceSize.height: 192
                    fillMode: Image.PreserveAspectFit
                    cache: false
                    asynchronous: true
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "选择本地图片"
                    onClicked: materialImageDialog.open()
                }
                Text {
                    Layout.fillWidth: true
                    text: materialPreview.status === Image.Loading ? "正在加载预览…"
                          : page.localImageName.length > 0 ? page.localImageName
                          : page.materialDraft && page.materialDraft.cover ? "已有封面"
                          : "未选择图片"
                    color: page.theme.textFaint
                    font.pixelSize: 10
                    elide: Text.ElideMiddle
                }
            }
            Text {
                Layout.fillWidth: true
                visible: text.length > 0
                text: page.localImageError || page.syncError
                      || (materialPreview.status === Image.Error ? "无法显示图片预览。" : "")
                color: page.theme.danger
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                CjButton {
                    visible: page.materialDraft && page.materialDraft.editing
                    theme: page.theme
                    destructive: true
                    text: "删除素材"
                    onClicked: {
                        const target = page.materialDraft
                        page.materialDraft = null
                        page.askDeleteMaterial(target)
                    }
                }
                Item { Layout.fillWidth: true }
                CjButton {
                    theme: page.theme
                    text: page.pendingUploadUrls.length > 0 ? "取消剩余" : "取消"
                    onClicked: materialDialog.close()
                }
                CjButton {
                    theme: page.theme
                    tone: "primary"
                    text: page.pendingUploadUrls.length > 0 ? "保存并下一张（剩余 " + page.pendingUploadUrls.length + "）"
                          : page.materialDraft && page.materialDraft.editing ? "保存素材" : "保存到素材库"
                    onClicked: page.saveMaterial()
                }
            }
        }
    }

    CjConfirmDialog {
        id: deleteDialog
        theme: page.theme
        title: page.deleteDraft && page.deleteDraft.kind === "category" ? "删除分类" : "删除素材"
        message: page.deleteDraft
                 ? (page.deleteDraft.kind === "category"
                    ? "将删除分类“" + page.deleteDraft.name + "”及其全部子分类与素材文件。此操作会移动原文件，无法撤销。"
                    : "将删除素材“" + page.deleteDraft.name + "”及其原图目录。此操作会移动原文件，无法撤销。")
                 : ""
        confirmText: "确认删除"
        destructive: true
        visible: page.deleteDraft !== null
        onConfirmed: page.confirmDelete()
        onClosed: page.deleteDraft = null
    }

    Dialog {
        id: shareSettingsDialog
        objectName: "shareSettingsDialog"
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: Math.min(560, Overlay.overlay ? Overlay.overlay.width - 48 : 560)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 20
        visible: page.shareSettingsOpen
        title: "设置分享"

        onClosed: { page.shareSettingsOpen = false; page.sharePassword = "" }

        background: Rectangle {
            radius: 14
            color: page.theme.surface
            border.color: page.theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 11
            Text {
                Layout.fillWidth: true
                text: "设置分享"
                color: page.theme.text
                font.pixelSize: 17
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                text: page.editingShare
                      ? "本次只调整图片范围；原有备注、访问期限、下载密码和链接保持不变。"
                      : "设置访问期限与下载方式。分享链接将在确认后生成。"
                color: page.theme.textMuted
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: !page.editingShare
                spacing: 8
                Text { text: "访问期限"; color: page.theme.textMuted; font.pixelSize: 11 }
                RowLayout {
                    spacing: 8
                    CjTextField {
                        Layout.preferredWidth: 140
                        theme: page.theme
                        text: page.shareDuration
                        validator: IntValidator { bottom: 1; top: 2147483647 }
                        onTextEdited: page.shareDuration = text
                    }
                    CjComboBox {
                        Layout.preferredWidth: 130
                        theme: page.theme
                        model: ["分钟", "小时"]
                        currentIndex: page.shareUnit === "hours" ? 1 : 0
                        onActivated: function(index) { page.shareUnit = index === 1 ? "hours" : "minutes" }
                    }
                    CjButton { theme: page.theme; compact: true; text: "30 分钟"; onClicked: { page.shareDuration = "30"; page.shareUnit = "minutes" } }
                    CjButton { theme: page.theme; compact: true; text: "2 小时"; onClicked: { page.shareDuration = "2"; page.shareUnit = "hours" } }
                    CjButton { theme: page.theme; compact: true; text: "24 小时"; onClicked: { page.shareDuration = "24"; page.shareUnit = "hours" } }
                }
                RowLayout {
                    spacing: 8
                    CjSwitch {
                        theme: page.theme
                        accessibleLabel: "下载需要密码"
                        checked: page.shareProtect
                        onToggled: page.shareProtect = checked
                    }
                    Text { text: "下载需要密码"; color: page.theme.text; font.pixelSize: 11 }
                }
                RowLayout {
                    visible: page.shareProtect && page.shareState && page.shareState.defaults
                             && page.shareState.defaults.hasPassword === true
                    spacing: 8
                    CjSwitch {
                        theme: page.theme
                        accessibleLabel: "沿用上次密码"
                        checked: page.shareReusePassword
                        onToggled: page.shareReusePassword = checked
                    }
                    Text { text: "沿用上次分享的密码"; color: page.theme.textMuted; font.pixelSize: 11 }
                }
                CjTextField {
                    Layout.fillWidth: true
                    visible: page.shareProtect && !page.shareReusePassword
                    theme: page.theme
                    text: page.sharePassword
                    placeholderText: "设置一个仅用于下载的密码"
                    echoMode: TextInput.Password
                    maximumLength: 256
                    onTextEdited: page.sharePassword = text
                }
                Text { text: "分享备注（选填）"; color: page.theme.textMuted; font.pixelSize: 11 }
                TextArea {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 82
                    text: page.shareNote
                    placeholderText: "说明这组素材适合什么场景或用途"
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
                    onTextChanged: if (text !== page.shareNote) page.shareNote = text.slice(0, 4000)
                }
            }

            Text {
                Layout.fillWidth: true
                visible: page.shareError.length > 0
                text: page.shareError
                color: page.theme.danger
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }
                CjButton {
                    theme: page.theme
                    text: "返回素材"
                    enabled: !page.shareBusy
                    onClicked: shareSettingsDialog.close()
                }
                CjButton {
                    theme: page.theme
                    tone: "primary"
                    text: page.shareBusy ? "正在保存…" : page.editingShare ? "保存素材范围" : "创建分享链接"
                    enabled: !page.shareBusy
                    onClicked: page.submitShareSettings()
                }
            }
        }
    }

    Dialog {
        id: shareManagerDialog
        objectName: "shareManagerDialog"
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: Math.min(760, Overlay.overlay ? Overlay.overlay.width - 56 : 760)
        height: Math.min(660, Overlay.overlay ? Overlay.overlay.height - 56 : 660)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 18
        visible: page.shareManagerOpen
        title: "分享管理"

        onClosed: page.shareManagerOpen = false

        background: Rectangle {
            radius: 14
            color: page.theme.surface
            border.color: page.theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 11
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        text: "素材分享"
                        color: page.theme.text
                        font.pixelSize: 17
                        font.weight: Font.DemiBold
                    }
                    Text {
                        text: (page.shareState ? page.shareState.shares.length : 0) + " 条记录"
                        color: page.theme.textMuted
                        font.pixelSize: 11
                    }
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: page.shareState && page.shareState.networkError ? "重试连接" : "刷新记录"
                    enabled: !page.shareBusy
                    onClicked: page.runShare(page.shareState && page.shareState.networkError ? "retry" : "list", {}, null)
                }
                CjButton {
                    theme: page.theme
                    compact: true
                    text: "完成"
                    onClicked: shareManagerDialog.close()
                }
            }

            CjSectionTabs {
                Layout.fillWidth: true
                theme: page.theme
                items: [
                    { "id": "全部", "label": "全部" },
                    { "id": "有效", "label": "有效" },
                    { "id": "已结束", "label": "已结束" }
                ]
                current: page.shareFilter
                onSelected: function(id) { page.shareFilter = id }
            }

            Text {
                Layout.fillWidth: true
                visible: page.shareError.length > 0
                text: page.shareError
                color: page.theme.danger
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }

            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 8
                model: page.shareList
                boundsBehavior: Flickable.StopAtBounds

                delegate: Rectangle {
                    id: shareRow
                    required property var modelData
                    width: ListView.view.width
                    height: shareContent.implicitHeight + 24
                    radius: 10
                    color: page.theme.panelRaised
                    border.color: page.theme.border
                    border.width: 1

                    ColumnLayout {
                        id: shareContent
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 6

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                Layout.fillWidth: true
                                text: String(shareRow.modelData.note || "") || "与您分享一组图片素材"
                                color: page.theme.text
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text {
                                text: shareRow.modelData.cancelled === true ? "已取消" : "有效"
                                color: shareRow.modelData.cancelled === true ? page.theme.textMuted : page.theme.success
                                font.pixelSize: 10
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: page.shareScopeText(shareRow.modelData)
                                  + " · 有效至 " + page.formatUpdatedAt(shareRow.modelData.expiresAt)
                                  + (shareRow.modelData.hasPassword ? " · 密码保护" : "")
                            color: page.theme.textMuted
                            font.pixelSize: 10
                            elide: Text.ElideRight
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: !!shareRow.modelData.url
                            text: String(shareRow.modelData.url || "")
                            color: page.theme.accent
                            font.family: "Cascadia Mono"
                            font.pixelSize: 10
                            elide: Text.ElideMiddle
                            textFormat: Text.PlainText
                        }
                        RowLayout {
                            spacing: 7
                            CjButton {
                                visible: !!shareRow.modelData.url
                                theme: page.theme
                                compact: true
                                text: "打开链接"
                                onClicked: Qt.openUrlExternally(String(shareRow.modelData.url || ""))
                            }
                            CjButton {
                                visible: !!shareRow.modelData.url
                                theme: page.theme
                                compact: true
                                text: page.copiedShareToken === String(shareRow.modelData.token || "") ? "已复制" : "复制链接"
                                onClicked: page.copyShareUrl(shareRow.modelData)
                            }
                            CjButton {
                                visible: !shareRow.modelData.cancelled
                                theme: page.theme
                                compact: true
                                text: "编辑范围"
                                enabled: !page.shareBusy
                                onClicked: page.beginEditShare(shareRow.modelData)
                            }
                            CjButton {
                                visible: !shareRow.modelData.cancelled
                                theme: page.theme
                                compact: true
                                text: "取消分享"
                                enabled: !page.shareBusy
                                onClicked: page.requestShareChange("cancel", shareRow.modelData)
                            }
                            CjButton {
                                theme: page.theme
                                compact: true
                                destructive: true
                                text: "删除"
                                enabled: !page.shareBusy
                                onClicked: page.requestShareChange("delete", shareRow.modelData)
                            }
                        }
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                visible: page.shareList.length === 0 && !page.shareBusy
                text: "这里还没有分享记录。"
                color: page.theme.textMuted
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
            }
        }
    }
}
