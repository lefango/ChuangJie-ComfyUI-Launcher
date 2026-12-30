pragma ComponentBehavior: Bound
import QtQuick 6.12

Item {
    id: registry
    objectName: "pageRegistry"

    required property LauncherAdapter adapter
    required property Theme theme
    required property LauncherState launcherState
    property string currentRoute: "home"
    property var canvasHost
    property var visited: ({})
    property string pendingCanvasTab: ""

    signal navigate(string route)
    signal notify(string message)

    readonly property var canonicalRoutes: [
        "canvas", "home", "versions", "plugins", "python", "torch", "git",
        "materials", "material-output", "models", "model-clip", "model-vae",
        "model-lora", "agents", "settings", "ai", "advanced", "environment",
        "patches", "console"
    ]

    readonly property string route: {
        const aliases = {
            "dashboard": "home", "logs": "console", "mirrors": "settings",
            "lora": "model-lora", "plugin-install": "plugins",
            "packages": "environment", "dependencies": "environment",
            "ai-local": "ai", "ai-local-catalog": "ai", "ai-local-models": "ai",
            "ai-local-vision": "ai", "ai-local-settings": "ai"
        }
        const requested = String(registry.currentRoute || "home")
        const mapped = aliases[requested] || requested
        return registry.canonicalRoutes.indexOf(mapped) >= 0 ? mapped : "home"
    }

    function markVisited(target) {
        if (!target || target === "home" || target === "console" || target === "settings") return
        if (registry.visited[target] === true) return
        const next = Object.assign({}, registry.visited)
        next[target] = true
        registry.visited = next
    }

    function selectCanvasTab(next) {
        if (next !== "comfy" && next !== "tela" && next !== "infinite") return
        if (canvasLoader.item) {
            // qmllint disable missing-property
            canvasLoader.item["selectTab"](next)
            // qmllint enable missing-property
            registry.pendingCanvasTab = ""
        } else {
            registry.pendingCanvasTab = next
        }
    }

    onRouteChanged: markVisited(route)
    Component.onCompleted: markVisited(route)

    Component {
        id: canvasComponent
        CanvasPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            canvasHost: registry.canvasHost
            currentRoute: "canvas"
            active: registry.route === "canvas"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: kernelComponent
        KernelPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            currentRoute: "versions"
            active: registry.route === "versions"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: pluginsComponent
        PluginsPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            currentRoute: "plugins"
            active: registry.route === "plugins"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: pythonComponent
        ComponentPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            component: "python"
            currentRoute: "python"
            active: registry.route === "python"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: torchComponent
        ComponentPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            component: "torch"
            currentRoute: "torch"
            active: registry.route === "torch"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: gitComponent
        ComponentPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            component: "git"
            currentRoute: "git"
            active: registry.route === "git"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: environmentComponent
        EnvironmentPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            currentRoute: "environment"
            active: registry.route === "environment"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: advancedComponent
        AdvancedPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            currentRoute: "advanced"
            active: registry.route === "advanced"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: patchesComponent
        PatchesPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            currentRoute: "patches"
            active: registry.route === "patches"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: materialsComponent
        MaterialsPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            currentRoute: "materials"
            active: registry.route === "materials"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: outputComponent
        OutputGalleryPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            currentRoute: "material-output"
            active: registry.route === "material-output"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: loraComponent
        LoraPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            currentRoute: "model-lora"
            active: registry.route === "model-lora"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: modelComponent
        ModelPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            scope: "model"
            currentRoute: "models"
            active: registry.route === "models"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: clipComponent
        ModelPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            scope: "clip"
            currentRoute: "model-clip"
            active: registry.route === "model-clip"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: vaeComponent
        ModelPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            scope: "vae"
            currentRoute: "model-vae"
            active: registry.route === "model-vae"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: agentsComponent
        AgentsPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            currentRoute: "agents"
            active: registry.route === "agents"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Component {
        id: aiComponent
        AiSettingsPage {
            adapter: registry.adapter
            theme: registry.theme
            launcherState: registry.launcherState
            currentRoute: "ai"
            active: registry.route === "ai"
            onNavigate: function(target) { registry.navigate(target) }
            onNotify: function(message) { registry.notify(message) }
        }
    }

    Loader {
        id: canvasLoader
        anchors.fill: parent
        visible: registry.route === "canvas"
        sourceComponent: canvasComponent
        onLoaded: {
            if (registry.pendingCanvasTab.length === 0) return
            const next = registry.pendingCanvasTab
            registry.pendingCanvasTab = ""
            // qmllint disable missing-property
            if (canvasLoader.item) canvasLoader.item["selectTab"](next)
            // qmllint enable missing-property
        }
    }

    Loader {
        id: kernelLoader
        anchors.fill: parent
        active: registry.visited["versions"] === true
        visible: registry.route === "versions"
        sourceComponent: kernelComponent
    }

    Loader {
        id: pluginsLoader
        anchors.fill: parent
        active: registry.visited["plugins"] === true
        visible: registry.route === "plugins"
        sourceComponent: pluginsComponent
    }

    Loader {
        id: pythonLoader
        anchors.fill: parent
        active: registry.visited["python"] === true
        visible: registry.route === "python"
        sourceComponent: pythonComponent
    }

    Loader {
        id: torchLoader
        anchors.fill: parent
        active: registry.visited["torch"] === true
        visible: registry.route === "torch"
        sourceComponent: torchComponent
    }

    Loader {
        id: gitLoader
        anchors.fill: parent
        active: registry.visited["git"] === true
        visible: registry.route === "git"
        sourceComponent: gitComponent
    }

    Loader {
        id: environmentLoader
        anchors.fill: parent
        active: registry.visited["environment"] === true
        visible: registry.route === "environment"
        sourceComponent: environmentComponent
    }

    Loader {
        id: advancedLoader
        anchors.fill: parent
        active: registry.visited["advanced"] === true
        visible: registry.route === "advanced"
        sourceComponent: advancedComponent
    }

    Loader {
        id: patchesLoader
        anchors.fill: parent
        active: registry.visited["patches"] === true
        visible: registry.route === "patches"
        sourceComponent: patchesComponent
    }

    Loader {
        id: materialsLoader
        anchors.fill: parent
        active: registry.visited["materials"] === true
        visible: registry.route === "materials"
        sourceComponent: materialsComponent
    }

    Loader {
        id: outputLoader
        anchors.fill: parent
        active: registry.visited["material-output"] === true
        visible: registry.route === "material-output"
        sourceComponent: outputComponent
    }

    Loader {
        id: loraLoader
        anchors.fill: parent
        active: registry.visited["model-lora"] === true
        visible: registry.route === "model-lora"
        sourceComponent: loraComponent
    }

    Loader {
        id: modelLoader
        anchors.fill: parent
        active: registry.visited["models"] === true
        visible: registry.route === "models"
        sourceComponent: modelComponent
    }

    Loader {
        id: clipLoader
        anchors.fill: parent
        active: registry.visited["model-clip"] === true
        visible: registry.route === "model-clip"
        sourceComponent: clipComponent
    }

    Loader {
        id: vaeLoader
        anchors.fill: parent
        active: registry.visited["model-vae"] === true
        visible: registry.route === "model-vae"
        sourceComponent: vaeComponent
    }

    Loader {
        id: agentsLoader
        anchors.fill: parent
        active: registry.visited["agents"] === true
        visible: registry.route === "agents"
        sourceComponent: agentsComponent
    }

    Loader {
        id: aiLoader
        anchors.fill: parent
        active: registry.visited["ai"] === true
        visible: registry.route === "ai"
        sourceComponent: aiComponent
    }
}
