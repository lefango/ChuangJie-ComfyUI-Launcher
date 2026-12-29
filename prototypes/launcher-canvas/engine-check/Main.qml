import QtQuick
import QtQuick.Controls
import QtWebEngine

ApplicationWindow {
    id: root
    width: 1000
    height: 740
    visible: true
    title: "Qt WebEngine fixture check"
    color: "#17191e"

    property url activeUrl: fixtureUrl
    property bool checksStarted: false

    WebEngineProfile {
        id: ephemeralProfile
        offTheRecord: true
    }

    WebEngineView {
        id: web
        anchors.fill: parent
        url: root.activeUrl
        profile: ephemeralProfile

        onLoadingChanged: function(loadRequest) {
            if (loadRequest.status !== WebEngineLoadRequest.LoadSucceededStatus)
                return

            console.log("QTWEBENGINE load", web.url.toString())
            if (!root.checksStarted) {
                root.checksStarted = true
                probeTimer.start()
            }
        }

        onNavigationRequested: function(request) {
            const target = request.url
            const targetPort = target.port === -1 ? 80 : target.port
            const activePort = root.activeUrl.port === -1 ? 80 : root.activeUrl.port
            const sameOrigin = target.scheme === root.activeUrl.scheme
                && target.host.toLowerCase() === root.activeUrl.host.toLowerCase()
                && targetPort === activePort
            console.log("QTWEBENGINE navigation", target.toString(), "main", request.isMainFrame,
                        sameOrigin ? "allow" : "block")
            if (!sameOrigin)
                request.action = WebEngineNavigationRequest.IgnoreRequest
        }

        onNewWindowRequested: function(request) {
            console.log("QTWEBENGINE new-window blocked", request.requestedUrl.toString())
        }

        onPermissionRequested: function(request) {
            console.log("QTWEBENGINE permission deny", request.permissionType, request.origin.toString())
            request.deny()
        }

        onJavaScriptConsoleMessage: function(level, message, lineNumber, sourceID) {
            console.log("QTWEBENGINE page", message)
        }
    }

    Timer {
        id: probeTimer
        interval: 350
        repeat: true
        property int step: 0
        onTriggered: {
            step += 1
            if (step === 1) {
                web.runJavaScript("(async()=>{console.log('origin',location.origin); const stats=await fetch('/system_stats').then(r=>r.json()); console.log('stats',JSON.stringify(stats)); const prompt=await fetch('/prompt',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({prompt:{fixture:true},client_id:'launcher-canvas-fixture'})}).then(r=>r.json()); console.log('prompt',JSON.stringify(prompt)); const queue=await fetch('/queue').then(r=>r.json()); console.log('queue',JSON.stringify(queue));})()")
            } else if (step === 2) {
                web.runJavaScript("const ws=new WebSocket('ws://'+location.host+'/ws?clientId=launcher-canvas-fixture'); ws.onopen=()=>console.log('websocket open',ws.url); ws.onmessage=e=>console.log('websocket message',e.data); ws.onerror=()=>console.log('websocket error');")
            } else if (step === 4) {
                web.runJavaScript("document.getElementById('geolocation').click()")
            } else if (step === 6) {
                web.runJavaScript("document.getElementById('popup').click()")
            } else if (step === 8) {
                web.runJavaScript("document.getElementById('cross-port').click()")
            } else if (step === 10) {
                web.runJavaScript("document.getElementById('same-origin').click()")
            } else if (step >= 12) {
                stop()
            }
        }
    }
}
