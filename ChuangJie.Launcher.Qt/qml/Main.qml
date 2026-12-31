import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12
import QtQuick.Window 6.12

ApplicationWindow {
    id: launcherWindow
    objectName: "launcherWindow"

    required property LauncherAdapter adapter

    width: 1280
    height: 800
    minimumWidth: 1040
    minimumHeight: 680
    flags: Qt.Window | Qt.FramelessWindowHint
    visible: true
    color: appTheme.background
    title: "创界 ComfyUI 启动器 " + launcherWindow.resolvedAppVersion

    property string currentPage: "dashboard"
    property string currentRoute: "home"
    property var canvasHostObject: null
    property bool navigationExpanded: true
    readonly property bool narrowWindow: width <= 1050
    onNarrowWindowChanged: navigationExpanded = !narrowWindow
    property string toastText: ""
    property bool toastError: false
    property int toastToken: 0
    property bool geometryRestored: false
    property bool restoringGeometry: false
    property bool geometrySavePending: false
    property var normalGeometry: null
    readonly property string resolvedAppVersion: String(adapter.snapshot.appVersion || "C++23")
    readonly property var windowStore: adapter.localStore
    readonly property bool maximized: visibility === Window.Maximized
    readonly property real screenLeft: Screen.virtualX
    readonly property real screenTop: Screen.virtualY
    readonly property real screenRight: Screen.virtualX + Screen.desktopAvailableWidth
    readonly property real screenBottom: Screen.virtualY + Screen.desktopAvailableHeight
    readonly property real resizeMargin: maximized ? 0 : 6

    Theme {
        id: appTheme
        themeName: launcherWindow.adapter.theme
    }

    function canonicalRoute(route) {
        const aliases = {
            "dashboard": "home",
            "logs": "console",
            "mirrors": "settings",
            "lora": "model-lora",
            "plugin-install": "plugins",
            "packages": "environment",
            "dependencies": "environment"
        }
        const value = String(route || "home")
        return aliases[value] || value
    }

    function navigateTo(route) {
        const next = canonicalRoute(route)
        launcherWindow.currentRoute = next
        if (next === "home") launcherWindow.currentPage = "dashboard"
        else if (next === "console") launcherWindow.currentPage = "logs"
        else if (next === "settings") launcherWindow.currentPage = "settings"
        else launcherWindow.currentPage = next
        if (route === "mirrors")
            Qt.callLater(function() { settingsPage.scrollToMirrors(true) })
        else if (next === "settings")
            Qt.callLater(function() { settingsPage.scrollToTop() })
    }

    function groupRoute(route) {
        if (route === "model-lora" || route === "model-clip" || route === "model-vae")
            return "models"
        if (route === "material-output")
            return "materials"
        if (route === "python" || route === "torch" || route === "git" || route === "environment")
            return "versions"
        if (route === "ai" || route === "advanced" || route === "patches")
            return "settings"
        return route
    }

    function routeTitle(route) {
        const names = {
            "home": "启动台", "canvas": "工作画布", "agents": "智能体",
            "models": "模型管理", "materials": "素材管理",
            "plugins": "插件管理", "versions": "环境管理",
            "console": "控制台", "settings": "设置"
        }
        return names[groupRoute(route)] || "启动台"
    }

    function showToast(message, error) {
        const text = String(message || "")
        if (!text.length) return
        launcherWindow.toastText = text
        launcherWindow.toastError = error === true
        launcherWindow.toastToken += 1
        toastTimer.restart()
    }

    function clampGeometry(xValue, yValue, widthValue, heightValue) {
        const availableWidth = Math.max(minimumWidth, Screen.desktopAvailableWidth)
        const availableHeight = Math.max(minimumHeight, Screen.desktopAvailableHeight)
        const nextWidth = Math.max(minimumWidth, Math.min(availableWidth, Math.round(widthValue)))
        const nextHeight = Math.max(minimumHeight, Math.min(availableHeight, Math.round(heightValue)))
        const fallbackX = screenLeft + Math.round((Screen.desktopAvailableWidth - nextWidth) / 2)
        const fallbackY = screenTop + Math.round((Screen.desktopAvailableHeight - nextHeight) / 2)
        const nextX = isFinite(Number(xValue))
            ? Math.max(screenLeft, Math.min(screenRight - nextWidth, Math.round(Number(xValue))))
            : fallbackX
        const nextY = isFinite(Number(yValue))
            ? Math.max(screenTop, Math.min(screenBottom - nextHeight, Math.round(Number(yValue))))
            : fallbackY
        return { "x": nextX, "y": nextY, "width": nextWidth, "height": nextHeight }
    }

    function captureNormalGeometry() {
        if (restoringGeometry || maximized || width <= 0 || height <= 0) return
        const fillsScreen = width >= Screen.desktopAvailableWidth && height >= Screen.desktopAvailableHeight
                           && x <= screenLeft && y <= screenTop
        if (fillsScreen) return
        normalGeometry = clampGeometry(x, y, width, height)
    }

    function restoreWindowGeometry() {
        if (geometryRestored) return
        geometryRestored = true
        let saved
        if (windowStore) {
            try {
                saved = windowStore.read("chuangjie.window.geometry.v1")
            } catch (error) {
                saved = null
            }
        }
        let restored = null
        if (saved && typeof saved === "object") {
            const savedWidth = Number(saved.width)
            const savedHeight = Number(saved.height)
            if (isFinite(savedWidth) && isFinite(savedHeight))
                restored = clampGeometry(saved.x, saved.y, savedWidth, savedHeight)
        }
        if (!restored)
            restored = clampGeometry(x, y, width, height)
        restoringGeometry = true
        width = restored.width
        height = restored.height
        x = restored.x
        y = restored.y
        normalGeometry = restored
        restoringGeometry = false
        if (saved && typeof saved === "object" && saved.maximized === true)
            Qt.callLater(function() { launcherWindow.showMaximized() })
    }

    function writeWindowGeometry(payload) {
        if (!windowStore || !payload) return
        try {
            windowStore.write("chuangjie.window.geometry.v1", payload)
        } catch (error) {
        }
    }

    function scheduleGeometryPersist() {
        if (!geometryRestored || restoringGeometry) return
        if (!maximized) captureNormalGeometry()
        geometrySavePending = true
        geometrySaveTimer.restart()
    }

    function persistWindowGeometry() {
        if (!geometryRestored) return
        if (maximized) {
            if (normalGeometry) {
                const payload = Object.assign({}, normalGeometry)
                payload.maximized = true
                writeWindowGeometry(payload)
            }
            return
        }
        const geometry = clampGeometry(x, y, width, height)
        normalGeometry = geometry
        writeWindowGeometry(Object.assign({}, geometry, { "maximized": false }))
    }

    function toggleMaximized() {
        if (maximized) {
            showNormal()
        } else {
            captureNormalGeometry()
            if (normalGeometry) {
                const payload = Object.assign({}, normalGeometry)
                payload.maximized = true
                writeWindowGeometry(payload)
            }
            showMaximized()
        }
    }

    Component.onCompleted: {
        restoreWindowGeometry()
    }

    onXChanged: scheduleGeometryPersist()
    onYChanged: scheduleGeometryPersist()
    onWidthChanged: scheduleGeometryPersist()
    onHeightChanged: scheduleGeometryPersist()
    onVisibilityChanged: function() {
        if (launcherWindow.visibility === Window.Maximized) {
            if (geometryRestored && normalGeometry) {
                const payload = Object.assign({}, normalGeometry)
                payload.maximized = true
                writeWindowGeometry(payload)
            }
            geometrySavePending = false
            geometrySaveTimer.stop()
        } else if (geometryRestored) {
            scheduleGeometryPersist()
        }
    }

    Timer {
        id: geometrySaveTimer
        interval: 280
        repeat: false
        onTriggered: {
            if (!launcherWindow.geometrySavePending) return
            launcherWindow.geometrySavePending = false
            launcherWindow.persistWindowGeometry()
        }
    }

    Connections {
        target: launcherWindow.adapter
        function onEventReceived(event) {
            const type = String(event.type || "")
            if (type === "toast") {
                launcherWindow.showToast(String(event.message || ""), String(event.severity || "") !== "info")
            } else if (type === "navigate" && typeof event.page === "string") {
                launcherWindow.navigateTo(event.page)
            }
        }
    }

    Timer {
        id: toastTimer
        interval: 3200
        repeat: false
        onTriggered: {
            launcherWindow.toastText = ""
            launcherWindow.toastError = false
        }
    }

    onClosing: function(closeEvent) {
        geometrySaveTimer.stop()
        persistWindowGeometry()
        if (adapter.shutdownComplete) {
            closeEvent.accepted = true
            return
        }

        closeEvent.accepted = false
        if (!adapter.closing) {
            adapter.requestShutdown()
        }
    }

    Connections {
        target: launcherWindow.adapter
        function onShutdownCompleteChanged() {
            if (launcherWindow.adapter.shutdownComplete) {
                Qt.callLater(function() { launcherWindow.close() })
            }
        }
    }

    Shortcut {
        sequence: "Ctrl+1"
        onActivated: launcherWindow.navigateTo("home")
    }
    Shortcut {
        sequence: "Ctrl+2"
        onActivated: launcherWindow.navigateTo("console")
    }
    Shortcut {
        sequence: "Ctrl+3"
        onActivated: launcherWindow.navigateTo("settings")
    }

    Row {
        anchors.fill: parent
        spacing: 0

        NavRail {
            id: navigationRail
            width: expanded ? Math.max(190, Math.min(244, launcherWindow.width * 0.156)) : 72
            height: parent.height
            theme: appTheme
            environmentName: launcherWindow.adapter.environmentName
            backendLabel: launcherWindow.adapter.backendLabel
            currentPage: appTheme.isGold ? launcherWindow.groupRoute(launcherWindow.currentRoute) : launcherWindow.currentRoute
            expanded: !appTheme.isGold || launcherWindow.navigationExpanded
            appVersion: launcherWindow.resolvedAppVersion
            onNavigate: function(targetPage) { launcherWindow.navigateTo(targetPage) }
        }

        Item {
            width: parent.width - navigationRail.width
            height: parent.height

            Column {
                anchors.fill: parent
                spacing: 0

                Rectangle {
                    id: titlebar
                    objectName: "windowDragRegion"
                    width: parent.width
                    height: Math.max(60, Math.min(80, launcherWindow.height * 0.083))
                    color: appTheme.background

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 22
                        anchors.rightMargin: 10
                        spacing: 14

                        Button {
                            id: navToggle
                            objectName: "navigationToggle"
                            Layout.preferredWidth: 32
                            Layout.preferredHeight: 32
                            visible: appTheme.isGold
                            padding: 0
                            text: navigationRail.expanded ? "收起导航" : "展开导航"
                            onClicked: launcherWindow.navigationExpanded = !launcherWindow.navigationExpanded
                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                            background: Rectangle {
                                radius: 7
                                color: navToggle.hovered ? appTheme.hover : "transparent"
                                border.width: navToggle.visualFocus ? 2 : 0
                                border.color: appTheme.focusRing
                            }
                            contentItem: Item {
                                Image {
                                    anchors.centerIn: parent
                                    width: 19
                                    height: 19
                                    sourceSize.width: 38
                                    sourceSize.height: 38
                                    source: visible ? navigationRail.iconSource("panel", navToggle.hovered ? appTheme.text : appTheme.textMuted) : ""
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: launcherWindow.routeTitle(launcherWindow.currentRoute)
                            color: appTheme.text
                            font.family: "Segoe UI"
                            font.pixelSize: 18
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }

                        ThemePicker {
                            id: titleThemePicker
                            objectName: "workspaceTheme"
                            theme: appTheme
                            onThemeSelected: function(name) { launcherWindow.adapter.sendCommand("settings.setTheme", { "theme": name }) }
                        }

                        Rectangle {
                            Layout.preferredWidth: 1
                            Layout.preferredHeight: 18
                            color: appTheme.border
                        }

                        Row {
                            Layout.alignment: Qt.AlignVCenter
                            spacing: 2

                            WindowControlButton {
                                objectName: "windowMinimizeButton"
                                glyph: "—"
                                label: "最小化窗口"
                                theme: appTheme
                                onClicked: launcherWindow.showMinimized()
                            }
                            WindowControlButton {
                                objectName: "windowMaximizeButton"
                                glyph: launcherWindow.maximized ? "❐" : "□"
                                label: launcherWindow.maximized ? "还原窗口" : "最大化窗口"
                                theme: appTheme
                                onClicked: launcherWindow.toggleMaximized()
                            }
                            WindowControlButton {
                                objectName: "windowCloseButton"
                                glyph: "×"
                                label: "关闭窗口"
                                dangerHover: true
                                theme: appTheme
                                onClicked: launcherWindow.close()
                            }
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        z: -1
                        acceptedButtons: Qt.LeftButton
                        onPressed: function(mouse) {
                            if (mouse.button === Qt.LeftButton)
                                launcherWindow.startSystemMove()
                        }
                        onDoubleClicked: launcherWindow.toggleMaximized()
                    }
                }

                Item {
                    id: pageHost
                    objectName: "currentPage"
                    width: parent.width
                    height: parent.height - titlebar.height - statusbar.height
                    clip: true

                    StackLayout {
                        anchors.fill: parent
                        currentIndex: launcherWindow.currentRoute === "console"
                                      ? 1
                                      : launcherWindow.currentRoute === "settings"
                                        ? 2
                                        : launcherWindow.currentRoute === "home"
                                          ? 0
                                          : 3

                        DashboardPage {
                            adapter: launcherWindow.adapter
                            theme: appTheme
                              launcherState: appState
                            active: launcherWindow.currentRoute === "home"
                            currentRoute: launcherWindow.currentRoute
                            onNavigate: function(route) {
                                if (route === "canvas") pageRegistry.selectCanvasTab("comfy")
                                launcherWindow.navigateTo(route)
                            }
                            onNotify: function(message) { launcherWindow.showToast(message, false) }
                        }

                        LogsPage {
                            adapter: launcherWindow.adapter
                            theme: appTheme
                            active: launcherWindow.currentRoute === "console"
                            currentRoute: launcherWindow.currentRoute
                            onNavigate: function(route) { launcherWindow.navigateTo(route) }
                            onNotify: function(message) { launcherWindow.showToast(message, false) }
                        }

                        SettingsPage {
                            id: settingsPage
                            adapter: launcherWindow.adapter
                            theme: appTheme
                            launcherState: appState
                            active: launcherWindow.currentRoute === "settings"
                            currentRoute: launcherWindow.currentRoute
                            onNavigate: function(route) { launcherWindow.navigateTo(route) }
                            onNotify: function(message) { launcherWindow.showToast(message, false) }
                        }

                        PageRegistry {
                            id: pageRegistry
                            adapter: launcherWindow.adapter
                            theme: appTheme
                            launcherState: appState
                            currentRoute: launcherWindow.currentRoute
                            canvasHost: launcherWindow.canvasHostObject
                            onNavigate: function(route) { launcherWindow.navigateTo(route) }
                            onNotify: function(message) { launcherWindow.showToast(message, false) }
                        }
                    }
                }

                Rectangle {
                    id: statusbar
                    objectName: "statusBar"
                    width: parent.width
                    height: 34
                    color: appTheme.background
                    border.color: appTheme.border
                    border.width: 0

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        height: 1
                        color: appTheme.border
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 22
                        anchors.rightMargin: 18
                        spacing: 8

                        Rectangle {
                            Layout.preferredWidth: 7
                            Layout.preferredHeight: 7
                            radius: 4
                            color: launcherWindow.adapter.launchState === "Failed" ? appTheme.danger
                                   : launcherWindow.adapter.running ? appTheme.success
                                   : launcherWindow.adapter.launchState === "Starting"
                                     || launcherWindow.adapter.launchState === "Stopping" ? appTheme.accent
                                   : appTheme.textMuted
                        }
                        Text {
                            objectName: "statusText"
                            Layout.fillWidth: true
                            text: launcherWindow.adapter.status
                            textFormat: Text.PlainText
                            color: appTheme.textMuted
                            font.family: "Segoe UI"
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                        Rectangle {
                            visible: launcherWindow.adapter.comfyAddress.length > 0
                            Layout.preferredHeight: 22
                            Layout.preferredWidth: addressText.implicitWidth + 16
                            radius: 6
                            color: appTheme.accentSoft
                            Text {
                                id: addressText
                                anchors.centerIn: parent
                                text: launcherWindow.adapter.comfyAddress
                                color: appTheme.accent
                                font.family: "Cascadia Mono"
                                font.pixelSize: 10
                            }
                        }
                        Rectangle {
                            id: logLink
                            objectName: "statusLogLink"
                            Layout.preferredHeight: 26
                            Layout.preferredWidth: logLinkRow.implicitWidth + 14
                            radius: 6
                            color: logLinkArea.containsMouse ? appTheme.hover : "transparent"
                            Row {
                                id: logLinkRow
                                anchors.centerIn: parent
                                spacing: 5
                                Text {
                                    text: "≡"
                                    color: appTheme.textMuted
                                    font.family: "Segoe UI Symbol"
                                    font.pixelSize: 13
                                }
                                Text {
                                    text: "运行日志"
                                    color: appTheme.textMuted
                                    font.family: "Segoe UI"
                                    font.pixelSize: 12
                                }
                            }
                            MouseArea {
                                id: logLinkArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: launcherWindow.navigateTo("console")
                            }
                        }
                    }
                }
            }
        }
    }

    Rectangle {
        id: toast
        objectName: "toast"
        visible: opacity > 0
        opacity: launcherWindow.toastText.length > 0 ? 1 : 0
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 52
        width: Math.min(600, Math.max(180, toastText.implicitWidth + 42))
        height: Math.max(44, toastText.implicitHeight + 24)
        radius: 12
        color: appTheme.surface
        border.color: launcherWindow.toastError ? appTheme.danger : appTheme.borderStrong
        border.width: 1
        z: 100

        Behavior on opacity { NumberAnimation { duration: 160 } }

        Text {
            id: toastText
            anchors.centerIn: parent
            width: Math.min(implicitWidth, 548)
            text: launcherWindow.toastText
            textFormat: Text.PlainText
            color: appTheme.text
            font.family: "Segoe UI"
            font.pixelSize: 13
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            maximumLineCount: 2
            elide: Text.ElideRight
        }
    }

    LauncherState {
        id: appState
        adapter: launcherWindow.adapter
        theme: appTheme
    }

    Item {
        id: resizeHandles
        objectName: "windowResizeHandles"
        anchors.fill: parent
        visible: !launcherWindow.maximized
        z: 200

        MouseArea {
            objectName: "resizeTopLeft"
            x: 0
            y: 0
            width: launcherWindow.resizeMargin
            height: launcherWindow.resizeMargin
            cursorShape: Qt.SizeFDiagCursor
            onPressed: launcherWindow.startSystemResize(Qt.LeftEdge | Qt.TopEdge)
        }
        MouseArea {
            objectName: "resizeTop"
            x: launcherWindow.resizeMargin
            y: 0
            width: Math.max(0, launcherWindow.width - launcherWindow.resizeMargin * 2)
            height: launcherWindow.resizeMargin
            cursorShape: Qt.SizeVerCursor
            onPressed: launcherWindow.startSystemResize(Qt.TopEdge)
        }
        MouseArea {
            objectName: "resizeTopRight"
            x: launcherWindow.width - launcherWindow.resizeMargin
            y: 0
            width: launcherWindow.resizeMargin
            height: launcherWindow.resizeMargin
            cursorShape: Qt.SizeBDiagCursor
            onPressed: launcherWindow.startSystemResize(Qt.RightEdge | Qt.TopEdge)
        }
        MouseArea {
            objectName: "resizeLeft"
            x: 0
            y: launcherWindow.resizeMargin
            width: launcherWindow.resizeMargin
            height: Math.max(0, launcherWindow.height - launcherWindow.resizeMargin * 2)
            cursorShape: Qt.SizeHorCursor
            onPressed: launcherWindow.startSystemResize(Qt.LeftEdge)
        }
        MouseArea {
            objectName: "resizeRight"
            x: launcherWindow.width - launcherWindow.resizeMargin
            y: launcherWindow.resizeMargin
            width: launcherWindow.resizeMargin
            height: Math.max(0, launcherWindow.height - launcherWindow.resizeMargin * 2)
            cursorShape: Qt.SizeHorCursor
            onPressed: launcherWindow.startSystemResize(Qt.RightEdge)
        }
        MouseArea {
            objectName: "resizeBottomLeft"
            x: 0
            y: launcherWindow.height - launcherWindow.resizeMargin
            width: launcherWindow.resizeMargin
            height: launcherWindow.resizeMargin
            cursorShape: Qt.SizeBDiagCursor
            onPressed: launcherWindow.startSystemResize(Qt.LeftEdge | Qt.BottomEdge)
        }
        MouseArea {
            objectName: "resizeBottom"
            x: launcherWindow.resizeMargin
            y: launcherWindow.height - launcherWindow.resizeMargin
            width: Math.max(0, launcherWindow.width - launcherWindow.resizeMargin * 2)
            height: launcherWindow.resizeMargin
            cursorShape: Qt.SizeVerCursor
            onPressed: launcherWindow.startSystemResize(Qt.BottomEdge)
        }
        MouseArea {
            objectName: "resizeBottomRight"
            x: launcherWindow.width - launcherWindow.resizeMargin
            y: launcherWindow.height - launcherWindow.resizeMargin
            width: launcherWindow.resizeMargin
            height: launcherWindow.resizeMargin
            cursorShape: Qt.SizeFDiagCursor
            onPressed: launcherWindow.startSystemResize(Qt.RightEdge | Qt.BottomEdge)
        }
    }
}



