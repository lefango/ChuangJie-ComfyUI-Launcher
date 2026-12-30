import QtQuick 6.12

QtObject {
    id: theme

    property string themeName: "gold"

    readonly property string normalizedName: normalized(themeName)
    readonly property bool isGold: normalizedName === "gold"
    readonly property bool isAurora: normalizedName === "aurora"
    readonly property bool isNebula: normalizedName === "nebula"

    readonly property color window: isAurora ? "#091522" : isNebula ? "#140f20" : "#080808"
    readonly property color background: isAurora ? "#060e19" : isNebula ? "#0f0a19" : "#000000"
    readonly property color panel: background
    readonly property color sidebar: window
    readonly property color surface: isAurora ? "#0d1e2d" : isNebula ? "#1c152c" : "#101010"
    readonly property color panelRaised: isAurora ? "#122738" : isNebula ? "#241c34" : "#191919"
    readonly property color field: panelRaised
    readonly property color hover: isAurora ? "#173342" : isNebula ? "#302444" : "#22211f"
    readonly property color border: isAurora ? "#203949" : isNebula ? "#382a50" : "#292929"
    readonly property color line: border
    readonly property color borderStrong: isAurora ? "#2d6074" : isNebula ? "#5b417d" : "#504630"
    readonly property color text: isAurora ? "#ecfbff" : isNebula ? "#faf3ff" : "#f7f5f1"
    readonly property color ink: text
    readonly property color textMuted: isAurora ? "#9cb5c8" : isNebula ? "#c1b0d0" : "#aaa9a6"
    readonly property color muted: textMuted
    readonly property color textFaint: isAurora ? "#7898af" : isNebula ? "#9d89b3" : "#7f7e7b"
    readonly property color accent: isAurora ? "#61e5dc" : isNebula ? "#d1afff" : "#ebc781"
    readonly property color highlight: isAurora ? "#a9f8d3" : isNebula ? "#fbc9ed" : "#ffe6ad"
    readonly property color shade: isAurora ? "#3a9ed7" : isNebula ? "#9a6bfa" : "#c88b42"
    readonly property color accentText: isAurora ? "#05282d" : isNebula ? "#250e40" : "#211704"
    readonly property color accentSoft: isAurora ? "#10343f" : isNebula ? "#35254e" : "#2a2216"
    readonly property color gold: accent
    readonly property color success: "#69d6a4"
    readonly property color danger: "#ff9188"
    readonly property color dangerSoft: isAurora ? "#16303d" : isNebula ? "#3a2446" : "#3a2222"
    readonly property color focusRing: accent
    readonly property color overlay: Qt.rgba(0, 0, 0, 0.67)
    readonly property color shadow: Qt.rgba(0, 0, 0, 0.27)

    readonly property string scenerySource: {
        if (isAurora) return "qrc:/qt/qml/ChuangJie/Launcher/scenery/aurora.webp"
        if (isNebula) return "qrc:/qt/qml/ChuangJie/Launcher/scenery/nebula.webp"
        return "qrc:/qt/qml/ChuangJie/Launcher/scenery/gold.webp"
    }

    readonly property string displayName: {
        if (isAurora) return "极光冰境"
        if (isNebula) return "绮紫星轨"
        return "黑曜鎏金"
    }

    function normalized(value) {
        const candidate = String(value || "gold").toLowerCase()
        return candidate === "aurora" || candidate === "nebula" ? candidate : "gold"
    }

    function stateColor(state) {
        if (state === "Failed") return danger
        if (state === "Running") return success
        if (state === "Starting" || state === "Stopping") return accent
        return textMuted
    }

    function stateLabel(state) {
        if (state === "Starting") return "正在启动"
        if (state === "Running") return "运行中"
        if (state === "Stopping") return "正在停止"
        if (state === "Failed") return "启动失败"
        return "已停止"
    }
}
