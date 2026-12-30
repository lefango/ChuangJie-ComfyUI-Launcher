import QtQuick 6.12
import QtQuick.Controls 6.12

FocusScope {
    id: root

    property Theme theme
    property LauncherAdapter adapter
    property LauncherState launcherState
    property string value: ""
    property string placeholder: ""
    property string label: ""
    property string settingName: ""
    property string profileId: ""
    property string scope: "launch"
    property bool multiline: false
    property bool compact: false
    property int maximumLength: 32000
    property string draft: value
    property bool dirty: false
    property bool editing: false
    property int revision: 0
    property string savedValue: value
    property string submittedEditId: ""
    property int submittedRevision: 0
    property string submittedValue: ""
    property string feedback: ""
    property bool rejected: false

    implicitHeight: multiline ? 104 : (compact ? 32 : 38)

    function normalizedValue(raw) {
        if (raw && typeof raw === "object" && typeof raw.length === "number")
            return launcherState.asList(raw).join("\n")
        return raw === undefined || raw === null ? "" : String(raw)
    }

    function resetFromAuthoritative(raw) {
        const normalized = normalizedValue(raw)
        savedValue = normalized
        draft = normalized
        dirty = false
        submittedEditId = ""
        rejected = false
        feedback = ""
    }

    function commit() {
        if (!adapter || !dirty) return
        if (draft === savedValue && submittedEditId.length === 0) {
            dirty = false
            return
        }
        if (submittedEditId.length > 0 && submittedValue === draft) return
        const editId = "edit-" + Date.now() + "-" + Math.floor(Math.random() * 1000000000)
        submittedEditId = editId
        submittedRevision = revision
        submittedValue = draft
        rejected = false
        feedback = ""
        const payload = {
            "scope": scope,
            "name": settingName,
            "value": draft,
            "editId": editId
        }
        if (scope === "launch" && profileId.length > 0) payload.profileId = profileId
        if (!adapter.sendCommand("settings.setValue", payload)) {
            submittedEditId = ""
            feedback = "设置未能提交。"
            rejected = true
        }
    }

    onValueChanged: {
        const normalized = normalizedValue(value)
        if (savedValue !== normalized) savedValue = normalized
        if (!dirty && !editing && submittedEditId.length === 0) draft = normalized
    }
    onProfileIdChanged: {
        editing = false
        resetFromAuthoritative(value)
    }
    onDraftChanged: {
        if (singleLine.text !== draft) singleLine.text = draft
        if (multiLine.text !== draft) multiLine.text = draft
    }

    Connections {
        target: root.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            if (type === "toast" && root.submittedEditId.length > 0
                    && ["unsupported_command", "invalid_payload", "identity_mismatch",
                        "environment_switching"].indexOf(String(event.code || "")) >= 0) {
                root.submittedEditId = ""
                root.rejected = true
                root.feedback = String(event.message || "当前宿主未接受设置保存请求。")
                return
            }
            if (type === "settingRejected" && event.editId === root.submittedEditId) {
                root.submittedEditId = ""
                root.rejected = true
                root.feedback = String(event.message || "设置保存失败。")
                return
            }
            if (type === "settingSaved" && event.editId === root.submittedEditId) {
                root.submittedEditId = ""
                root.savedValue = root.normalizedValue(event.value)
                root.rejected = false
                root.feedback = ""
                if (root.revision === root.submittedRevision) {
                    root.dirty = false
                    root.draft = root.savedValue
                }
                return
            }
            if (type === "launchSettingsReset" && root.scope === "launch"
                    && (event.profileId === undefined || event.profileId === root.profileId)) {
                root.submittedEditId = ""
                const reset = root.launcherState && root.launcherState.launch
                              ? root.launcherState.launch[root.settingName] : ""
                root.resetFromAuthoritative(reset)
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: 8
        color: root.enabled ? (root.theme ? root.theme.field : "#1b1b1b")
                           : (root.theme ? root.theme.panelRaised : "#222222")
        border.color: root.rejected ? (root.theme ? root.theme.danger : "#dd5555")
                      : root.activeFocus ? (root.theme ? root.theme.focusRing : "#88aaff")
                      : (root.theme ? root.theme.border : "#444444")
        border.width: root.activeFocus || root.rejected ? 2 : 1
    }

    TextField {
        id: singleLine
        visible: !root.multiline
        anchors.fill: parent
        anchors.leftMargin: 11
        anchors.rightMargin: 11
        text: root.draft
        placeholderText: root.placeholder
        placeholderTextColor: root.theme ? root.theme.textFaint : "#888888"
        color: root.enabled ? (root.theme ? root.theme.text : "#ffffff")
                           : (root.theme ? root.theme.textFaint : "#777777")
        selectionColor: root.theme ? root.theme.accentSoft : "#335577"
        selectedTextColor: root.theme ? root.theme.text : "#ffffff"
        font.family: "Segoe UI"
        font.pixelSize: root.compact ? 11 : 12
        selectByMouse: true
        maximumLength: root.maximumLength
        Accessible.name: root.label
        background: Item {}
        onActiveFocusChanged: {
            if (activeFocus) {
                root.editing = true
            } else if (root.editing) {
                root.editing = false
                root.commit()
            }
        }
        onTextEdited: {
            root.revision += 1
            root.dirty = true
            root.draft = text
            root.rejected = false
            root.feedback = ""
        }
        Keys.onPressed: function(event) {
            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                root.commit()
                event.accepted = true
            }
        }
    }

    TextArea {
        id: multiLine
        visible: root.multiline
        anchors.fill: parent
        anchors.margins: 7
        text: root.draft
        placeholderText: root.placeholder
        placeholderTextColor: root.theme ? root.theme.textFaint : "#888888"
        color: root.enabled ? (root.theme ? root.theme.text : "#ffffff")
                           : (root.theme ? root.theme.textFaint : "#777777")
        selectionColor: root.theme ? root.theme.accentSoft : "#335577"
        selectedTextColor: root.theme ? root.theme.text : "#ffffff"
        font.family: "Segoe UI"
        font.pixelSize: root.compact ? 11 : 12
        wrapMode: TextEdit.Wrap
        selectByMouse: true
        Accessible.name: root.label
        background: Item {}
        onActiveFocusChanged: {
            if (activeFocus) {
                root.editing = true
            } else if (root.editing) {
                root.editing = false
                root.commit()
            }
        }
        onTextChanged: {
            if (activeFocus && text !== root.draft) {
                root.revision += 1
                root.dirty = true
                root.draft = text
                root.rejected = false
                root.feedback = ""
            }
        }
    }
}
