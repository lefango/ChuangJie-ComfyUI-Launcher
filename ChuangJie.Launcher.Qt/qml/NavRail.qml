pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Rectangle {
    id: rail
    objectName: "navigationRail"

    required property Theme theme
    required property string environmentName
    required property string backendLabel
    property string currentPage: "home"
    property bool expanded: true
    property string appVersion: "C++23"
    signal navigate(string page)

    color: rail.theme.window
    border.color: rail.theme.border
    border.width: 0

    readonly property color inactiveText: theme.isGold
                                          ? Qt.tint(theme.textMuted, Qt.alpha(theme.text, 0.24))
                                          : Qt.lighter(theme.textMuted, 1.08)
    readonly property real buttonHeight: Math.max(43, Math.min(54, height * 0.0555))
    readonly property real groupGap: theme.isGold ? Math.max(22, Math.min(45, height * 0.04)) : 34

    // The same Lucide 1.88.0 outlines used in the original rail. Licenses in frontend/THIRD_PARTY_NOTICES.txt.
    readonly property var icons: ({
        home: '<path d="M15 21v-8a1 1 0 0 0-1-1h-4a1 1 0 0 0-1 1v8 '
              + 'M3 10a2 2 0 0 1 .709-1.528l7-6a2 2 0 0 1 2.582 0l7 6A2 2 0 0 1 21 10v9a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/>',
        canvas: '<rect x="3" y="3" width="8" height="8" rx="2"/><path d="M7 11v4a2 2 0 0 0 2 2h4"/>'
                + '<rect x="13" y="13" width="8" height="8" rx="2"/>',
        agents: '<path d="M11.017 2.814a1 1 0 0 1 1.966 0l1.051 5.558a2 2 0 0 0 1.594 1.594l5.558 1.051'
                + 'a1 1 0 0 1 0 1.966l-5.558 1.051a2 2 0 0 0-1.594 1.594l-1.051 5.558a1 1 0 0 1-1.966 0'
                + 'l-1.051-5.558a2 2 0 0 0-1.594-1.594l-5.558-1.051a1 1 0 0 1 0-1.966l5.558-1.051'
                + 'a2 2 0 0 0 1.594-1.594z M20 2v4 M22 4h-4"/><circle cx="4" cy="20" r="2"/>',
        models: '<path d="M21 8a2 2 0 0 0-1-1.73l-7-4a2 2 0 0 0-2 0l-7 4A2 2 0 0 0 3 8v8a2 2 0 0 0 1 1.73'
                + 'l7 4a2 2 0 0 0 2 0l7-4A2 2 0 0 0 21 16Z M3.3 7l8.7 5 8.7-5 M12 22V12"/>',
        materials: '<path d="M22 11l-1.296-1.296a2.4 2.4 0 0 0-3.408 0L11 16 M4 8a2 2 0 0 0-2 2v10a2 2 0 0 0 2 2h10a2 2 0 0 0 2-2"/>'
                   + '<circle cx="13" cy="7" r="1"/><rect x="8" y="2" width="14" height="14" rx="2"/>',
        plugins: '<path d="M15.39 4.39a1 1 0 0 0 1.68-.474 2.5 2.5 0 1 1 3.014 3.015 1 1 0 0 0-.474 1.68'
                 + 'l1.683 1.682a2.414 2.414 0 0 1 0 3.414L19.61 15.39a1 1 0 0 1-1.68-.474 2.5 2.5 0 1 0-3.014 3.015'
                 + ' 1 1 0 0 1 .474 1.68l-1.683 1.682a2.414 2.414 0 0 1-3.414 0L8.61 19.61a1 1 0 0 0-1.68.474'
                 + ' 2.5 2.5 0 1 1-3.014-3.015 1 1 0 0 0 .474-1.68l-1.683-1.682a2.414 2.414 0 0 1 0-3.414L4.39 8.61'
                 + 'a1 1 0 0 1 1.68.474 2.5 2.5 0 1 0 3.014-3.015 1 1 0 0 1-.474-1.68l1.683-1.682a2.414 2.414 0 0 1 3.414 0z"/>',
        versions: '<path d="M2.97 12.92A2 2 0 0 0 2 14.63v3.24a2 2 0 0 0 .97 1.71l3 1.8a2 2 0 0 0 2.06 0L12 19v-5.5l-5-3z '
                  + 'M7 16.5l-4.74-2.85 M7 16.5l5-3 M7 16.5v5.17 M12 13.5V19l3.97 2.38a2 2 0 0 0 2.06 0l3-1.8'
                  + 'a2 2 0 0 0 .97-1.71v-3.24a2 2 0 0 0-.97-1.71L17 10.5z M17 16.5l-5-3 M17 16.5l4.74-2.85 M17 16.5v5.17 '
                  + 'M7.97 4.42A2 2 0 0 0 7 6.13v4.37l5 3 5-3V6.13a2 2 0 0 0-.97-1.71l-3-1.8a2 2 0 0 0-2.06 0z '
                  + 'M12 8 7.26 5.15 M12 8l4.74-2.85 M12 13.5V8"/>',
        console: '<path d="M12 19h8 M4 17l6-6-6-6"/>',
        settings: '<path d="M9.671 4.136a2.34 2.34 0 0 1 4.659 0 2.34 2.34 0 0 0 3.319 1.915 2.34 2.34 0 0 1 2.33 4.033'
                  + ' 2.34 2.34 0 0 0 0 3.831 2.34 2.34 0 0 1-2.33 4.033 2.34 2.34 0 0 0-3.319 1.915 2.34 2.34 0 0 1-4.659 0'
                  + ' 2.34 2.34 0 0 0-3.32-1.915 2.34 2.34 0 0 1-2.33-4.033 2.34 2.34 0 0 0 0-3.831A2.34 2.34 0 0 1 6.35 6.051'
                  + 'a2.34 2.34 0 0 0 3.319-1.915"/><circle cx="12" cy="12" r="3"/>',
        panel: '<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M9 3v18"/>'
    })

    function iconSource(name: string, stroke: color): string {
        const svg = '<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none"'
                    + ' stroke="' + stroke + '" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round">'
                    + rail.icons[name] + '</svg>'
        return "data:image/svg+xml," + encodeURIComponent(svg)
    }

    ListModel {
        id: navItems
        ListElement { route: "home"; label: "启动台"; glyph: "⌂" }
        ListElement { route: "canvas"; label: "工作画布"; glyph: "◫" }
        ListElement { route: "agents"; label: "智能体"; glyph: "✦" }
        ListElement { route: "models"; label: "模型管理"; glyph: "▣" }
        ListElement { route: "materials"; label: "素材管理"; glyph: "▧" }
        ListElement { route: "plugins"; label: "插件管理"; glyph: "⬡" }
        ListElement { route: "versions"; label: "环境管理"; glyph: "◫" }
        ListElement { route: "console"; label: "控制台"; glyph: "≡" }
        ListElement { route: "settings"; label: "设置"; glyph: "⚙" }
    }

    Rectangle {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 1
        color: rail.theme.border
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(84, Math.min(120, rail.height * 0.12))
            activeFocusOnTab: rail.theme.isGold
            Accessible.role: Accessible.Button
            Accessible.name: "创界启动台"
            Accessible.ignored: !rail.theme.isGold
            Accessible.onPressAction: rail.navigate("home")
            Keys.onReturnPressed: rail.navigate("home")
            Keys.onSpacePressed: rail.navigate("home")

            MouseArea {
                visible: rail.theme.isGold
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: rail.navigate("home")
            }

            Rectangle {
                visible: rail.theme.isGold && parent.activeFocus
                anchors.fill: parent
                anchors.margins: 8
                radius: 11
                color: "transparent"
                border.color: rail.theme.focusRing
                border.width: 2
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: !rail.expanded ? 14
                                    : Math.max(20, Math.min(34, rail.theme.isGold ? rail.Window.width * 0.019 : rail.width * 0.14))
                anchors.rightMargin: rail.expanded ? 12 : 0
                spacing: 13

                Image {
                    Layout.preferredWidth: 43
                    Layout.preferredHeight: 43
                    Layout.alignment: Qt.AlignVCenter
                    source: "qrc:/qt/qml/ChuangJie/Launcher/chuangjie.svg"
                    sourceSize.width: 86
                    sourceSize.height: 86
                    fillMode: Image.PreserveAspectFit
                    visible: rail.expanded || rail.theme.isGold
                }
                Rectangle {
                    visible: !rail.expanded && !rail.theme.isGold
                    Layout.preferredWidth: 40
                    Layout.preferredHeight: 40
                    radius: 11
                    color: rail.theme.accentSoft
                    Text {
                        anchors.centerIn: parent
                        text: "创"
                        color: rail.theme.accent
                        font.family: "Segoe UI"
                        font.pixelSize: 20
                        font.bold: true
                    }
                }

                ColumnLayout {
                    visible: rail.expanded
                    Layout.fillWidth: true
                    spacing: 0
                    Text {
                        Layout.fillWidth: true
                        text: "创界"
                        color: rail.theme.text
                        font.family: rail.theme.isGold ? "Microsoft YaHei UI" : "Segoe UI"
                        font.pixelSize: 23
                        font.weight: Font.Bold
                        font.letterSpacing: rail.theme.isGold ? 3 : 0
                        elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "ComfyUI 启动器"
                        color: rail.theme.textMuted
                        font.family: "Segoe UI"
                        font.pixelSize: 12
                        font.letterSpacing: rail.theme.isGold ? 0.35 : 0
                        elide: Text.ElideRight
                    }
                }
            }
        }

        Flickable {
            id: navFlick
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: navColumn.implicitHeight + 12
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: navColumn
                readonly property real freeSpace: Math.max(0, navFlick.height - 12 - rail.groupGap
                                                           - navItems.count * rail.buttonHeight - (navItems.count - 1) * spacing)
                x: 13
                y: 6
                width: navFlick.width - 26
                spacing: 6

                Repeater {
                    model: navItems
                    delegate: Item {
                        id: navDelegate
                        required property string route
                        required property string label
                        required property string glyph
                        readonly property bool selected: rail.currentPage === route
                        readonly property color foreground: selected ? rail.theme.accent
                                                            : navSurface.hovered ? rail.theme.text : rail.inactiveText
                        readonly property string compatibilityName: route === "home"
                                                                   ? "navdashboard"
                                                                   : route === "console" ? "navlogs"
                                                                   : route === "settings" ? "navsettings"
                                                                   : "nav" + route
                        width: navColumn.width
                        height: {
                            if (route === "models") return rail.buttonHeight + rail.groupGap
                            if (rail.theme.isGold && route === "console") return rail.buttonHeight + navColumn.freeSpace
                            return rail.buttonHeight
                        }

                        Rectangle {
                            visible: navDelegate.route === "models"
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.topMargin: rail.theme.isGold ? rail.groupGap - Math.max(14, Math.min(26, rail.height * 0.022)) : 8
                            anchors.leftMargin: rail.theme.isGold ? 11 : 0
                            anchors.rightMargin: rail.theme.isGold ? 11 : 0
                            height: 1
                            color: rail.theme.border
                        }

                        Button {
                            id: navSurface
                            objectName: navDelegate.compatibilityName
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: rail.buttonHeight
                            padding: 0
                            text: navDelegate.label
                            onClicked: rail.navigate(navDelegate.route)
                            ToolTip.visible: rail.theme.isGold && !rail.expanded && hovered
                            ToolTip.text: navDelegate.label
                            ToolTip.delay: 350
                            background: Rectangle {
                                radius: 11
                                border.width: navSurface.visualFocus ? 2 : 0
                                border.color: rail.theme.focusRing
                                color: navDelegate.selected ? rail.theme.accentSoft
                                       : navSurface.hovered ? rail.theme.field : "transparent"

                                Rectangle {
                                    visible: rail.theme.isGold && navDelegate.selected
                                    anchors.fill: parent
                                    anchors.margins: navSurface.visualFocus ? 2 : 0
                                    radius: 11
                                    gradient: Gradient {
                                        orientation: Gradient.Horizontal
                                        GradientStop { position: 0; color: rail.theme.accentSoft }
                                        GradientStop {
                                            position: 1
                                            color: Qt.tint(rail.theme.window, Qt.alpha(rail.theme.accentSoft, 0.55))
                                        }
                                    }
                                    border.width: 1
                                    border.color: Qt.alpha(rail.theme.accent, 0.1)
                                }
                                Rectangle {
                                    visible: navDelegate.selected
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 3
                                    height: parent.height * 0.42
                                    radius: 2
                                    color: rail.theme.accent
                                }
                            }
                            contentItem: Item {
                                Row {
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: parent.left
                                    anchors.leftMargin: !rail.expanded ? Math.round((parent.width - 19) / 2)
                                                        : Math.max(16, Math.min(26, rail.theme.isGold ? rail.Window.width * 0.0148 : rail.width * 0.1))
                                    spacing: 15

                                    Image {
                                        visible: rail.theme.isGold
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 19
                                        height: 19
                                        sourceSize.width: 38
                                        sourceSize.height: 38
                                        source: visible ? rail.iconSource(navDelegate.route, navDelegate.foreground) : ""
                                    }
                                    Text {
                                        visible: !rail.theme.isGold
                                        width: 20
                                        height: 22
                                        text: navDelegate.glyph
                                        color: navDelegate.selected ? rail.theme.accent : rail.inactiveText
                                        font.family: "Segoe UI Symbol"
                                        font.pixelSize: 18
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    Text {
                                        visible: rail.expanded
                                        text: navDelegate.label
                                        color: navDelegate.foreground
                                        font.family: rail.theme.isGold ? "Microsoft YaHei UI" : "Segoe UI"
                                        font.pixelSize: 15
                                        font.weight: navDelegate.selected ? Font.DemiBold : Font.Normal
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            Layout.topMargin: rail.theme.isGold ? 10 : 0
            Layout.leftMargin: rail.expanded ? 25 : rail.theme.isGold ? 8 : 12
            Layout.rightMargin: Layout.leftMargin
            color: rail.theme.border
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: rail.theme.isGold ? 18 : rail.expanded ? 72 : 62
            Layout.leftMargin: !rail.expanded ? 0 : rail.theme.isGold ? 34 : 25
            Layout.rightMargin: Layout.leftMargin
            Layout.topMargin: rail.theme.isGold ? 17 : 10
            Layout.bottomMargin: rail.theme.isGold ? 20 : 12
            spacing: 2

            Text {
                Layout.alignment: rail.expanded ? Qt.AlignLeft : Qt.AlignHCenter
                text: rail.expanded || rail.theme.isGold ? "v" + rail.appVersion : "v"
                color: rail.theme.textMuted
                font.family: "Segoe UI"
                font.pixelSize: rail.expanded ? 12 : 11
                ToolTip.visible: rail.theme.isGold && versionHover.hovered
                ToolTip.text: (rail.environmentName || "未选择环境") + " · " + rail.backendLabel
                ToolTip.delay: 350
                HoverHandler { id: versionHover }
            }
            Text {
                visible: rail.expanded && !rail.theme.isGold
                Layout.fillWidth: true
                text: rail.environmentName.length > 0 ? rail.environmentName : "未选择环境"
                color: rail.theme.text
                font.family: "Segoe UI"
                font.pixelSize: 12
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Text {
                visible: rail.expanded && !rail.theme.isGold
                Layout.fillWidth: true
                text: rail.backendLabel
                color: rail.theme.accent
                font.family: "Segoe UI"
                font.pixelSize: 10
                elide: Text.ElideRight
            }
        }
    }
}
