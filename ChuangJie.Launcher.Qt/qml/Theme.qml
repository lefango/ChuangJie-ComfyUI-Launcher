import QtQuick 6.12

QtObject {
    id: theme

    required property bool dark

    readonly property color window: dark ? "#172431" : "#F2F5F3"
    readonly property color sidebar: dark ? "#203743" : "#FFFFFF"
    readonly property color panel: dark ? "#203743" : "#FFFFFF"
    readonly property color panelRaised: dark ? "#1A3039" : "#E8EFEC"
    readonly property color border: dark ? "#2D4A53" : "#D5E2DD"
    readonly property color borderStrong: dark ? "#3F7377" : "#A7C9BE"
    readonly property color text: dark ? "#D9E7E5" : "#172431"
    readonly property color textMuted: dark ? "#93B1B3" : "#536C6B"
    readonly property color textFaint: dark ? "#6F969B" : "#5A716E"
    readonly property color accent: dark ? "#64C8B1" : "#147A67"
    readonly property color accentSoft: dark ? "#2B4C54" : "#D9F0E9"
    readonly property color gold: dark ? "#C9A86A" : "#8B6727"
    readonly property color danger: dark ? "#E77D6E" : "#B13E35"
    readonly property color dangerSoft: dark ? "#4A2E36" : "#FCE9E6"
    readonly property color focusRing: dark ? "#B6F4E3" : "#237A69"

    function stateColor(state) {
        if (state === "Failed") return danger
        if (state === "Running") return accent
        if (state === "Starting" || state === "Stopping") return gold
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
