import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

ApplicationWindow {
    id: window
    objectName: "launcherQmlPrototype"

    required property MockLauncher adapter

    width: 1180
    height: 760
    minimumWidth: 940
    minimumHeight: 600
    visible: true
    color: appTheme.window
    title: "创界 · ComfyUI 启动器（QML 原型）"

    property string currentPage: "dashboard"

    Theme {
        id: appTheme
        dark: true
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 13

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 14

            NavRail {
                id: navigation
                Layout.preferredWidth: 216
                Layout.fillHeight: true
                theme: appTheme
                environmentName: window.adapter.environmentName
                currentPage: window.currentPage
                onNavigate: window.currentPage = page
            }

            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: window.currentPage === "logs"
                              ? 1
                              : window.currentPage === "settings" ? 2 : 0

                DashboardPage {
                    adapter: window.adapter
                    theme: appTheme
                }

                LogsPage {
                    adapter: window.adapter
                    theme: appTheme
                }

                SettingsPage {
                    adapter: window.adapter
                    theme: appTheme
                }
            }
        }
    }
}
