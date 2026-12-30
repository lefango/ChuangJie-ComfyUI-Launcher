pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Controls 6.12
import QtQuick.Layouts 6.12

Item {
    id: picker
    objectName: "themePicker"

    required property Theme theme
    property bool compact: false
    property bool popupOpen: false
    signal themeSelected(string name)

    readonly property var choices: [
        { "key": "gold", "label": "黑曜鎏金", "art": "qrc:/qt/qml/ChuangJie/Launcher/scenery/gold.webp" },
        { "key": "aurora", "label": "极光冰境", "art": "qrc:/qt/qml/ChuangJie/Launcher/scenery/aurora.webp" },
        { "key": "nebula", "label": "绮紫星轨", "art": "qrc:/qt/qml/ChuangJie/Launcher/scenery/nebula.webp" }
    ]

    implicitWidth: trigger.implicitWidth
    implicitHeight: 36

    Rectangle {
        id: trigger
        objectName: "themeSelector"
        anchors.fill: parent
        implicitWidth: triggerRow.implicitWidth + 24
        implicitHeight: picker.compact ? 26 : 36
        activeFocusOnTab: true
        Accessible.role: Accessible.Button
        Accessible.name: "界面主题：" + picker.theme.displayName
        Accessible.onPressAction: picker.popupOpen = !picker.popupOpen
        Keys.onSpacePressed: picker.popupOpen = !picker.popupOpen
        Keys.onReturnPressed: picker.popupOpen = !picker.popupOpen
        radius: 9
        color: picker.popupOpen || triggerMouse.containsMouse
               ? picker.theme.hover : picker.theme.surface
        border.color: picker.popupOpen || activeFocus ? picker.theme.accent : picker.theme.border
        border.width: 1

        Row {
            id: triggerRow
            anchors.centerIn: parent
            spacing: 8
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: "◈"
                color: picker.theme.accent
                font.family: "Segoe UI Symbol"
                font.pixelSize: 14
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: picker.theme.displayName
                color: picker.theme.text
                font.family: "Segoe UI"
                font.pixelSize: 12
                font.weight: Font.Medium
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: picker.popupOpen ? "⌃" : "⌄"
                color: picker.theme.textMuted
                font.family: "Segoe UI Symbol"
                font.pixelSize: 12
            }
        }

        MouseArea {
            id: triggerMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: picker.popupOpen = !picker.popupOpen
        }
    }

    Popup {
        id: menu
        objectName: "themeMenu"
        parent: picker
        x: picker.width - width
        y: picker.height + 10
        width: 450
        padding: 14
        modal: false
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        visible: picker.popupOpen
        onClosed: picker.popupOpen = false

        background: Rectangle {
            radius: 14
            color: picker.theme.field
            border.color: picker.theme.border
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 12

            Text {
                text: "界面主题"
                color: picker.theme.text
                font.family: "Segoe UI"
                font.pixelSize: 15
                font.weight: Font.DemiBold
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 3
                columnSpacing: 10
                rowSpacing: 10

                Repeater {
                    model: picker.choices
                    delegate: Rectangle {
                        id: choiceCard
                        required property var modelData
                        objectName: "themeChoice_" + modelData.key
                        activeFocusOnTab: true
                        Accessible.role: Accessible.Button
                        Accessible.name: String(modelData.label)
                        Accessible.onPressAction: selectTheme()
                        Keys.onSpacePressed: selectTheme()
                        Keys.onReturnPressed: selectTheme()
                        function selectTheme() {
                            picker.themeSelected(modelData.key)
                            picker.popupOpen = false
                        }
                        Layout.fillWidth: true
                        Layout.preferredHeight: 112
                        radius: 10
                        color: choiceMouse.containsMouse ? picker.theme.hover : picker.theme.surface
                        border.width: picker.theme.normalizedName === modelData.key ? 2 : 1
                        border.color: activeFocus || choiceMouse.containsMouse || picker.theme.normalizedName === modelData.key
                                      ? picker.theme.accent : picker.theme.border
                        clip: true

                        Image {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            height: 72
                            source: choiceCard.modelData.art
                            sourceSize.width: 360
                            sourceSize.height: 160
                            fillMode: Image.PreserveAspectCrop
                        }
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 40
                            color: choiceCard.color
                            Text {
                                anchors.left: parent.left
                                anchors.leftMargin: 10
                                anchors.verticalCenter: parent.verticalCenter
                                text: choiceCard.modelData.label
                                color: picker.theme.normalizedName === choiceCard.modelData.key
                                       ? picker.theme.accent : picker.theme.text
                                font.family: "Segoe UI"
                                font.pixelSize: 12
                                font.weight: Font.Medium
                            }
                            Text {
                                visible: picker.theme.normalizedName === choiceCard.modelData.key
                                anchors.right: parent.right
                                anchors.rightMargin: 10
                                anchors.verticalCenter: parent.verticalCenter
                                text: "✓"
                                color: picker.theme.accent
                                font.family: "Segoe UI Symbol"
                                font.pixelSize: 14
                            }
                        }
                        MouseArea {
                            id: choiceMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: choiceCard.selectTheme()
                        }
                    }
                }
            }
        }
    }
}
