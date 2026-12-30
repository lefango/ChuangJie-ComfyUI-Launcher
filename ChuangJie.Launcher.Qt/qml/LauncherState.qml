pragma ComponentBehavior: Bound
import QtQuick 6.12

QtObject {
    id: model

    required property LauncherAdapter adapter
    required property Theme theme
    property var localStore: adapter.localStore

    readonly property var snapshot: adapter.snapshot
    readonly property string currentProfileId: adapter.currentProfileId
    readonly property string environmentName: adapter.environmentName
    readonly property string themeName: adapter.theme
    readonly property bool running: adapter.running
    readonly property string launchState: adapter.launchState
    readonly property bool taskBusy: adapter.taskBusy
    readonly property string status: adapter.status
    readonly property string comfyAddress: adapter.comfyAddress
    readonly property var progress: adapter.progress
    readonly property string errorText: adapter.errorText
    readonly property string backendLabel: adapter.backendLabel
    readonly property var settingsTabs: [
        { "id": "settings", "label": "常规设置" },
        { "id": "ai", "label": "AI 设置" },
        { "id": "advanced", "label": "高级选项" }
    ]
    readonly property var advancedTabs: [
        { "id": "advanced", "label": "启动参数" },
        { "id": "patches", "label": "补丁管理" }
    ]
    readonly property var materialTabs: [
        { "id": "materials", "label": "图片库" },
        { "id": "material-output", "label": "输出媒体" }
    ]

    readonly property string appVersion: String(snapshot.appVersion || "C++23")
    readonly property var settings: snapshot.settings && typeof snapshot.settings === "object"
                                      ? snapshot.settings
                                      : ({ "autoOpenBrowser": true, "autoUpdatePlugins": true,
                                           "browserPath": "", "launchDestination": "canvas", "network": {} })
    readonly property var launch: snapshot.launch && typeof snapshot.launch === "object"
                                  ? snapshot.launch : ({})
    readonly property var environment: snapshot.environment && typeof snapshot.environment === "object"
                                        ? snapshot.environment : null
    readonly property var profiles: asList(snapshot.profiles)
    readonly property var mirrors: snapshot.mirrors && typeof snapshot.mirrors === "object"
                                   ? snapshot.mirrors : ({})
    readonly property var componentPages: snapshot.componentPages && typeof snapshot.componentPages === "object"
                                           ? snapshot.componentPages : ({})
    readonly property var tela: snapshot.tela && typeof snapshot.tela === "object"
                                 ? snapshot.tela : ({})
    readonly property var versions: asList(snapshot.versions)
    readonly property var plugins: asList(snapshot.plugins)
    readonly property var packages: asList(snapshot.packages)
    readonly property var diagnostics: asList(snapshot.diagnostics)
    readonly property var extensions: asList(snapshot.extensions)
    readonly property var logs: asList(snapshot.logs)
    readonly property var launcherUpdate: snapshot.launcherUpdate && typeof snapshot.launcherUpdate === "object"
                                          ? snapshot.launcherUpdate : ({ "message": "尚未检查", "busy": false })
    readonly property var attention: snapshot.attention && typeof snapshot.attention === "object"
                                     ? snapshot.attention : null
    readonly property bool canRollbackComponents: snapshot.canRollbackComponents === true
    readonly property string requiredPluginName: String(snapshot.requiredPluginName || "ComfyUI-ChuangJie")
    readonly property bool switchingEnvironment: snapshot.switchingEnvironment === true

    readonly property bool environmentBlocked: !environment || switchingEnvironment || taskBusy || running
                                               || launchState === "Starting" || launchState === "Stopping"

    property string toastMessage: ""
    property bool toastError: false
    property int toastRevision: 0

    signal navigate(string route)
    signal themeChangeRequested(string name)

    function asList(value) {
        // C++ lists can be exposed to QML as indexed sequences.
        return value && typeof value === "object" && typeof value.length === "number"
                ? Array.from(value) : []
    }

    function send(command, payload) {
        return adapter.sendCommand(String(command), payload || ({}))
    }

    function setTheme(name) {
        const normalized = theme.normalized(name)
        themeChangeRequested(normalized)
        return adapter.sendCommand("settings.setTheme", { "theme": normalized })
    }

    function setSetting(scope, name, value, editId) {
        const payload = { "scope": scope, "name": name, "value": value }
        if (editId !== undefined && editId !== null && String(editId).length > 0)
            payload.editId = String(editId)
        if (scope === "launch" && currentProfileId.length > 0)
            payload.profileId = currentProfileId
        return adapter.sendCommand("settings.setValue", payload)
    }

    function showToast(message, error) {
        const text = String(message || "")
        if (!text.length) return
        toastMessage = text
        toastError = error === true
        toastRevision += 1
    }

    function resetToast() {
        toastMessage = ""
        toastError = false
    }

    function snapshotValue(path, fallback) {
        const keys = String(path || "").split(".")
        let current = model.snapshot
        for (let index = 0; index < keys.length; ++index) {
            if (current === null || current === undefined || typeof current !== "object")
                return fallback
            current = current[keys[index]]
        }
        return current === undefined || current === null ? fallback : current
    }

    function readLocal(key, fallback) {
        return model.localStore ? (model.localStore.read(key) ?? fallback) : fallback
    }

    function writeLocal(key, value) {
        return model.localStore ? model.localStore.write(key, value) : false
    }
}
