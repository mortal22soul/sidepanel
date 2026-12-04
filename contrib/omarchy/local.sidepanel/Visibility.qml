import QtQuick
import Quickshell
import Quickshell.Hyprland
import Quickshell.Io

Item {
    id: root

    property bool revealed: false
    readonly property string controlPath: decodeURIComponent(Qt.resolvedUrl("control.py").toString().slice(7))
    readonly property bool appOpen: Hyprland.toplevels.values.some(window => {
        const toplevel = window.wayland
        return toplevel && toplevel.appId === "sidepanel"
    })

    function reveal() {
        if (revealed) return
        revealed = true
        Quickshell.execDetached(["python3", controlPath, "remember-opened"])
    }

    onAppOpenChanged: if (appOpen) reveal()
    Component.onCompleted: if (appOpen) reveal()

    Connections {
        target: Hyprland
        enabled: !root.revealed
        function onRawEvent(event) {
            if (event.name === "openwindow" && event.parse(4)[2] === "sidepanel")
                root.reveal()
        }
    }

    Process {
        command: ["python3", root.controlPath, "status"]
        running: true
        stdout: StdioCollector { id: result }
        onExited: function(code, status) {
            if (status !== 0 || code !== 0) return
            const snapshot = JSON.parse(result.text)
            if (snapshot.opened) root.revealed = true
            else if (snapshot.state === "active") root.reveal()
        }
    }
}
