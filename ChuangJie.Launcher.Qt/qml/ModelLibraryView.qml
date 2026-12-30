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
    property string synchronizedEnvironment: ""
    property string environmentId: ""
    property var identity: null
    property bool connected: false
    property string status: "尚未选择环境，请先在启动器中选择环境。"
    readonly property bool requestBusy: pendingContext !== null
    property string filter: "categories"
    property string categoryId: ""
    property string query: ""
    property int offset: 0
    property int limit: 24
    property int total: 0
    property var categories: []
    property var items: []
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
    readonly property bool canWrite: connected && !!identity && !blockedByHost && !requestBusy
                                     && environmentReady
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
            return !Array.isArray(item.categories) || item.categories.length === 0
        })
    }
    readonly property string environmentFingerprint: JSON.stringify([
        String(launcherState.currentProfileId || ""),
        launcherState.environment ? String(launcherState.environment.comfyPath || "") : "",
        launcherState.environment ? String(launcherState.environment.pythonPath || "") : "",
        launcherState.launch ? String(launcherState.launch.extraModelPaths || "") : ""
    ])

    function newId(prefix) {
        return prefix + "-" + Date.now() + "-" + Math.floor(Math.random() * 1000000000)
    }
    function clone(value) {
        return JSON.parse(JSON.stringify(value === undefined ? null : value))
    }
    function stableIdentity(value) {
        if (Array.isArray(value)) return "[" + value.map(stableIdentity).join(",") + "]"
        if (value && typeof value === "object") {
            return "{" + Object.keys(value).sort().map(function(key) {
                return JSON.stringify(key) + ":" + stableIdentity(value[key])
            }).join(",") + "}"
        }
        return JSON.stringify(value)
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
        return {
            "category": filter === "uncategorized" ? "uncategorized"
                        : filter === "categories" ? categoryId : "",
            "q": query.trim(),
            "offset": offset,
            "limit": limit,
            "refresh": true
        }
    }
    function request(operation, options) {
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
            "query": operation === "library" ? JSON.stringify(payload.query) : "",
            "coverKey": operation === "cover" ? payload.body.key : ""
        }
        const read = ["describe", "library", "cover"].includes(operation)
        requestTimeout.interval = read ? (scope === "lora" ? 45000 : 55000)
                                       : (scope === "lora" ? 130000 : 155000)
        requestTimeout.restart()
        if (!adapter.sendCommand("lora.request", payload)) {
            if (pendingContext && pendingContext.requestId === requestIdValue)
                failRequest("宿主未接受资料库请求，请刷新后重试。")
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
    function failRequest(message) {
        const operation = pendingContext ? pendingContext.operation : ""
        clearPending()
        if (operation === "cover") {
            if (editor && !localCoverData) localCoverError = message
            return
        }
        if (operation === "describe") {
            connected = false
            identity = null
        }
        status = message
        if (editor && editor.saving)
            editor = Object.assign({}, editor, { "saving": false, "message": message })
    }
    function refreshLibrary(force) {
        if (!environmentId || requestBusy) return
        if (!connected || force === true) {
            connected = false
            identity = null
            if (environmentReady) {
                status = "正在连接资料库…"
                request("describe", {})
            }
            return
        }
        loadLibrary()
    }
    function loadLibrary() {
        if (active && connected && !requestBusy)
            request("library", { "query": queryPayload() })
    }
    function selectFilter(nextFilter, nextCategory) {
        filter = nextFilter === "uncategorized" ? "uncategorized" : "categories"
        categoryId = nextCategory !== undefined ? String(nextCategory || "") : ""
        offset = 0
        loadLibrary()
    }
    function setQuery(value) {
        const next = String(value || "").slice(0, 200)
        if (next === query) return
        query = next
        offset = 0
        loadLibrary()
    }
    function changePage(direction) {
        if (!connected) return
        offset = Math.max(0, offset + direction * limit)
        loadLibrary()
    }
    function openEditor(kind, record) {
        if (!connected || !identity || requestBusy || !environmentReady) return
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
                "categories": Array.isArray(base.categories) ? base.categories.slice() : []
            },
            "saving": false,
            "message": "填写完成后点击保存。"
        }
        resetCover()
        confirmDelete = false
        if (/^[a-f0-9]{64}\.png$/.test(String(base.cover || "")))
            request("cover", { "body": { "key": base.cover } })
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
        editor = null
        confirmDelete = false
        resetCover()
    }
    function resetCover() {
        localCoverData = ""
        localCoverName = ""
        localCoverError = ""
        existingCoverUrl = ""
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
    }
    function updateEditorField(field, value) {
        if (!editor || editor.saving) return
        const values = clone(editor.values)
        values[field] = value
        editor = Object.assign({}, editor, { "values": values, "message": "有未保存修改。" })
    }
    function toggleEditorCategory(id) {
        if (!editor || editor.saving) return
        const values = clone(editor.values)
        const list = Array.isArray(values.categories) ? values.categories.slice() : []
        const index = list.indexOf(String(id))
        if (index >= 0) list.splice(index, 1)
        else list.push(String(id))
        values.categories = list
        editor = Object.assign({}, editor, { "values": values, "message": "有未保存修改。" })
    }
    function saveMetadata() {
        if (!editor || !editor.saving) return
        if (!canWrite) {
            failRequest("当前无法写入资料库，请刷新后重试。")
            return
        }
        const body = clone(editor.values)
        body.name = String(body.name || "").trim()
        body.revision = Number(editor.base.revision || 0)
        if (editor.base.id) body.id = String(editor.base.id)
        if (editor.kind === "category") body.scope = categoryScope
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
    function saveEditor() {
        if (!editor || editor.saving || !canWrite) return
        if (!String(editor.values.name || "").trim()) {
            editor = Object.assign({}, editor, { "message": "请填写名称。" })
            return
        }
        editor = Object.assign({}, editor, { "saving": true, "message": localCoverData ? "正在上传封面…" : "正在保存…" })
        if (localCoverData)
            request("covers", { "body": { "data": localCoverData }, "confirmed": true })
        else saveMetadata()
    }
    function askDelete() {
        if (!editor || editor.saving || !canWrite) return
        const base = editor.base
        if (editor.kind === "category" && Number(base.revision || 0) <= 0) return
        if (editor.kind !== "category" && (scope !== "lora" || !base.file || base.legacy || base.missing)) return
        confirmDelete = true
    }
    function deleteConfirmed() {
        if (!editor || editor.saving || !confirmDelete || !canWrite) return
        const category = editor.kind === "category"
        const body = category
                ? { "id": String(editor.base.id || ""), "revision": Number(editor.base.revision || 0) }
                : { "file": String(editor.base.file || ""), "revision": Number(editor.base.revision || 0) }
        editor = Object.assign({}, editor, { "saving": true, "message": "正在删除…" })
        confirmDelete = false
        request(category ? "delete-empty-category" : "delete-lora-file", { "body": body, "confirmed": true })
    }
    function applyLibraryResult(result) {
        if (!result || typeof result !== "object") return
        if (Array.isArray(result.categories))
            categories = result.categories.filter(function(category) {
                return String(category.scope || "") === categoryScope
            })
        if (Array.isArray(result.items)) items = result.items
        total = Math.max(0, Number(result.total) || 0)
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
            failRequest(message)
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
                    || !Array.isArray(candidate.roots)) {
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
            applyLibraryResult(event.result)
            status = ""
            return
        }
        if (context.operation === "covers") {
            if (!editor || !editor.saving) return
            if (!event.result || !/^[a-f0-9]{64}\.png$/.test(String(event.result.cover || ""))) {
                failRequest("封面上传未返回有效引用，资料未保存。")
                return
            }
            existingCoverUrl = "data:image/png;base64," + localCoverData
            localCoverData = ""
            localCoverName = ""
            editor = Object.assign({}, editor, {
                "values": Object.assign({}, editor.values, { "cover": event.result.cover })
            })
            Qt.callLater(saveMetadata)
            return
        }
        if (context.operation === "cover") {
            if (!editor || localCoverData || editor.values.cover !== context.coverKey) return
            const result = event.result
            if (result && result.mime === "image/png" && typeof result.data === "string"
                    && result.data.length > 0 && result.data.length <= 3 * 1024 * 1024
                    && /^[A-Za-z0-9+/=\r\n]+$/.test(result.data)) {
                existingCoverUrl = "data:image/png;base64," + result.data
            } else {
                localCoverError = "资料库返回的封面数据无效。"
            }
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
            identity = null
            connected = false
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
        id: requestTimeout
        onTriggered: view.failRequest("资料库请求超时，请刷新后核对结果。")
    }

    Connections {
        target: view.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            if (type === "toast" && event.command === "lora.request" && view.matchesPending(event)
                    && ["unsupported_command", "invalid_payload", "identity_mismatch",
                        "environment_switching"].includes(String(event.code || ""))) {
                view.failRequest(String(event.message || "当前宿主未接受资料库请求。"))
                return
            }
            if (type === "models.moved") {
                if (view.active && view.environmentReady && String(event.environmentId || "") === view.environmentId
                        && String(event.scope || "") === view.scope) {
                    view.query = ""
                    view.selectFilter("categories", String(event.category || ""))
                }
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
                "environmentId": view.environmentId,
                "scope": view.scope,
                "category": view.categoryId,
                "expectedIdentity": view.clone(view.identity)
            }
            if (view.adapter.submitFiles("models.move", payload, drop.urls))
                drop.acceptProposedAction()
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
                            Layout.preferredHeight: 116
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
                                anchors.margins: 12
                                spacing: 4
                                RowLayout {
                                    Layout.fillWidth: true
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
                                Text {
                                    Layout.fillWidth: true
                                    text: "进入分类"
                                    color: view.theme.textMuted
                                    font.pixelSize: 10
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
                            Layout.preferredHeight: 134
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
                                    Layout.preferredHeight: 78
                                    radius: 8
                                    color: view.theme.panelRaised
                                    border.color: view.theme.border
                                    border.width: 1
                                    clip: true
                                    ColumnLayout {
                                        anchors.centerIn: parent
                                        spacing: 2
                                        Text {
                                            Layout.alignment: Qt.AlignHCenter
                                            text: "▧"
                                            color: view.theme.textFaint
                                            font.pixelSize: 22
                                        }
                                        Text {
                                            Layout.alignment: Qt.AlignHCenter
                                            text: itemCard.modelData.cover ? "封面需媒体桥" : "无封面"
                                            color: view.theme.textMuted
                                            font.pixelSize: 9
                                        }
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
                                checked: view.editor && Array.isArray(view.editor.values.categories)
                                         && view.editor.values.categories.indexOf(String(categoryCheckRow.modelData.id)) >= 0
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
                                 && !view.editor.base.legacy && !view.editor.base.missing)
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
