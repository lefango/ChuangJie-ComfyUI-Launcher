import QtQuick 6.12

QtObject {
    id: theme

    property bool dark: true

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
        if (state === MockLauncher.Failed) {
            return danger
        }
        if (state === MockLauncher.Running) {
            return accent
        }
        if (state === MockLauncher.Starting || state === MockLauncher.Stopping) {
            return gold
        }
        return textMuted
    }

    function stateLabel(state) {
        if (state === MockLauncher.Starting) {
            return "正在启动"
        }
        if (state === MockLauncher.Running) {
            return "运行中"
        }
        if (state === MockLauncher.Stopping) {
            return "正在停止"
        }
        if (state === MockLauncher.Failed) {
            return "启动失败"
        }
        return "等待启动"
    }

    function stateDescription(state) {
        if (state === MockLauncher.Starting) {
            return "正在准备环境并启动服务"
        }
        if (state === MockLauncher.Running) {
            return "模拟服务已就绪，可查看运行日志"
        }
        if (state === MockLauncher.Stopping) {
            return "停止请求正在处理"
        }
        if (state === MockLauncher.Failed) {
            return "查看错误原因后可以再次启动"
        }
        return "选择启动方式，查看状态和进度变化"
    }
}
