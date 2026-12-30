pragma ComponentBehavior: Bound
import QtQuick 6.12
import QtQuick.Layouts 6.12

Item {
    id: modelPage
    objectName: "modelPage_" + scope

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string scope: "model"
    property string currentRoute: "models"
    property bool active: false
    signal navigate(string route)
    signal notify(string message)

    readonly property var tabs: [
        { "id": "model-lora", "label": "LoRA", "folder": "loras" },
        { "id": "models", "label": "扩散模型", "folder": "diffusion_models" },
        { "id": "model-clip", "label": "CLIP 文本编码器", "folder": "text_encoders" },
        { "id": "model-vae", "label": "VAE", "folder": "vae" }
    ]
    readonly property var selectedTab: tabs.find(function(tab) { return tab.id === currentRoute }) || tabs[1]

    RowLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 8

        CjCard {
            Layout.preferredWidth: 224
            Layout.fillHeight: true
            theme: modelPage.theme
            title: "模型分类"

            Repeater {
                model: modelPage.tabs
                delegate: CjButton {
                    required property var modelData
                    Layout.fillWidth: true
                    theme: modelPage.theme
                    tone: modelPage.currentRoute === modelData.id ? "primary" : "ghost"
                    text: String(modelData.label)
                    onClicked: modelPage.navigate(String(modelData.id))
                }
            }
            Item { Layout.fillHeight: true }
            Text {
                Layout.fillWidth: true
                text: "本地模型目录"
                color: modelPage.theme.textMuted
                font.pixelSize: 12
            }
            CjButton {
                Layout.fillWidth: true
                theme: modelPage.theme
                compact: true
                text: "打开模型文件夹"
                onClicked: modelPage.adapter.sendCommand("folder.open", {
                    "folder": "mods\\" + modelPage.selectedTab.folder
                })
            }
            Text {
                Layout.fillWidth: true
                text: "mods/" + modelPage.selectedTab.folder
                color: modelPage.theme.textFaint
                font.pixelSize: 11
                elide: Text.ElideMiddle
            }
        }

        ModelLibraryView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            adapter: modelPage.adapter
            theme: modelPage.theme
            launcherState: modelPage.launcherState
            scope: modelPage.scope
            active: modelPage.active
            onNotify: function(message) { modelPage.notify(message) }
        }
    }
}
