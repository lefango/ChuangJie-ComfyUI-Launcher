import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

ApplicationWindow {
    id: launcherWindow
    objectName: "launcherWindow"

    required property LauncherAdapter adapter

    width: 1180
    height: 760
    minimumWidth: 940
    minimumHeight: 600
    visible: true
    color: appTheme.window
    title: "创界 · ComfyUI 启动器"

    property string currentPage: "dashboard"
    property var canvasHostObject: canvasHost

    Theme {
        id: appTheme
        dark: launcherWindow.adapter.theme !== "light"
    }

    onClosing: function(closeEvent) {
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
        onActivated: launcherWindow.currentPage = "dashboard"
    }
    Shortcut {
        sequence: "Ctrl+2"
        onActivated: launcherWindow.currentPage = "logs"
    }
    Shortcut {
        sequence: "Ctrl+3"
        onActivated: launcherWindow.currentPage = "settings"
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 14

        NavRail {
            Layout.preferredWidth: 216
            Layout.fillHeight: true
            theme: appTheme
            environmentName: launcherWindow.adapter.environmentName
            backendLabel: launcherWindow.adapter.backendLabel
            currentPage: launcherWindow.currentPage
            onNavigate: function(targetPage) { launcherWindow.currentPage = targetPage }
        }

        StackLayout {
            objectName: "currentPage"
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: launcherWindow.currentPage === "logs"
                          ? 1
                          : launcherWindow.currentPage === "settings" ? 2 : 0

            DashboardPage {
                adapter: launcherWindow.adapter
                theme: appTheme
                canvasHost: launcherWindow.canvasHostObject
            }

            LogsPage {
                adapter: launcherWindow.adapter
                theme: appTheme
            }

            SettingsPage {
                adapter: launcherWindow.adapter
                theme: appTheme
            }
        }
    }
}



