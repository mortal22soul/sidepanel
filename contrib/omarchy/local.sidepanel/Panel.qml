import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Quickshell
import Quickshell.Io
import qs.Commons as Commons
import qs.Ui as Ui

Ui.Panel {
    id: root

    moduleName: "local.sidepanel"
    ipcTarget: "local.sidepanel"
    implicitWidth: icon.implicitWidth
    implicitHeight: icon.implicitHeight
    visible: revealed

    readonly property var launchWatcher: bar && bar.shell ? bar.shell.serviceFor(moduleName) : null
    readonly property bool revealed: launchWatcher ? launchWatcher.revealed : false
    property string sessionState: "loading"
    property var networks: []
    property string qr: ""
    property string setupCode: ""
    property bool touch: false
    property bool remote: false
    property var pending: ({})
    property bool actionFailed: false
    property bool copied: false
    readonly property bool active: ["active", "negotiating", "waiting for frames", "playing"].includes(sessionState)
    readonly property bool canStart: sessionState === "idle" || sessionState === "failed"
    readonly property string controlPath: decodeURIComponent(Qt.resolvedUrl("control.py").toString().slice(7))

    Commons.Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

    component PanelText: Text {
        textFormat: Text.PlainText
        color: root.barForeground
        font.family: Commons.Style.font.family
        font.pixelSize: Commons.Style.font.body
        wrapMode: Text.WordWrap
    }

    function run(args) {
        if (!control.running) control.exec(["python3", controlPath].concat(args))
    }

    function refresh() { run(opened ? ["status", "--qr"] : ["status"]) }

    function start(address) {
        actionFailed = false
        copied = false
        run(touch ? ["start", "--address", address, "--touch"] : ["start", "--address", address])
    }

    function openApp() {
        close()
        Quickshell.execDetached(["omarchy", "launch", "or", "focus", "^sidepanel$", "uwsm-app -- sidepanel"])
    }

    onOpenedChanged: if (opened) refresh()
    Component.onCompleted: refresh()

    Timer {
        running: root.revealed || root.opened
        interval: 2000
        repeat: true
        onTriggered: root.refresh()
    }

    Process {
        id: control
        stdout: StdioCollector { id: result }
        onExited: function(code, status) {
            const ok = status === 0 && code === 0
            if (command[2] !== "status") {
                root.actionFailed = !ok
                root.copied = ok && command[2] === "copy"
                Qt.callLater(root.refresh)
                return
            }
            if (!ok) {
                root.sessionState = "unavailable"
                root.qr = ""
                root.setupCode = ""
                return
            }
            const snapshot = JSON.parse(result.text)
            root.sessionState = snapshot.state
            root.qr = snapshot.qr
            root.setupCode = snapshot.code || ""
            root.pending = snapshot.pending || ({})
            root.remote = !!snapshot.remote
            root.touch = !!snapshot.touch
            snapshot.networks = snapshot.networks || []
            if (JSON.stringify(root.networks) !== JSON.stringify(snapshot.networks))
                root.networks = snapshot.networks
        }
    }

    Ui.BarIconButton {
        id: icon
        anchors.fill: parent
        bar: root.bar
        text: "󰄘"
        foreground: root.opened || root.active ? Commons.Color.accent : root.barForeground
        tooltipText: "Sidepanel"
        Accessible.role: Accessible.Button
        Accessible.name: "Sidepanel"
        onPressed: function(button) { if (button === Qt.LeftButton) root.toggle() }
    }

    Ui.KeyboardPanel {
        id: panel
        anchorItem: icon
        bar: root.bar
        owner: root
        open: root.opened && root.revealed
        focusTarget: loadedContent
        contentWidth: fittedContentWidth(Commons.Style.space(320))
        contentHeight: fittedContentHeight(loadedContentHeight)

        content: FocusScope {
            anchors.fill: parent
            implicitHeight: body.implicitHeight
            Keys.onEscapePressed: root.close()

            ColumnLayout {
                id: body
                anchors.fill: parent
                spacing: Commons.Style.space(10)

                PanelText {
                    text: "Sidepanel"
                    font.pixelSize: Commons.Style.font.heading
                    font.bold: true
                }

                PanelText {
                    Layout.fillWidth: true
                    text: strings.t(root.sessionState === "active" && root.setupCode ? "appActive" : root.sessionState)
                }

                PanelText {
                    Layout.fillWidth: true
                    visible: root.active && root.setupCode !== ""
                    text: strings.t("setupCode").arg(root.setupCode)
                }

                PanelText {
                    Layout.fillWidth: true
                    visible: !!root.pending.id
                    text: strings.t("approveHint").arg(root.pending.code || "").arg(root.pending.reference || "")
                }

                RowLayout {
                    visible: !!root.pending.id
                    Ui.Button {
                        text: strings.t("approve")
                        onClicked: root.run(["approve", "--request", root.pending.id])
                    }
                    Ui.Button {
                        text: strings.t("deny")
                        onClicked: root.run(["deny", "--request", root.pending.id])
                    }
                }

                CheckBox {
                    visible: root.canStart
                    text: strings.t("remote")
                    checked: root.remote
                    onToggled: root.run(checked ? ["remote", "--enable"] : ["remote"])
                }

                ComboBox {
                    id: network
                    Layout.fillWidth: true
                    visible: root.canStart
                    model: root.networks.map(choice => ({
                        label: choice.usb ? strings.t("usb").arg(choice.address) : choice.name + " · " + choice.address,
                        address: choice.address
                    }))
                    valueRole: "address"
                    textRole: "label"
                    displayText: count ? currentText : strings.t("noNetwork")
                    Accessible.name: strings.t("network")
                }

                CheckBox {
                    visible: root.canStart
                    text: strings.t("touch")
                    checked: root.touch
                    onToggled: root.run(checked ? ["touch", "--enable"] : ["touch"])
                }

                Image {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Commons.Style.space(198)
                    Layout.preferredHeight: Layout.preferredWidth
                    visible: root.active && root.qr !== ""
                    source: visible ? "data:image/png;base64," + root.qr : ""
                    fillMode: Image.PreserveAspectFit
                    smooth: false
                    cache: false
                    Accessible.name: strings.t("qr")
                }

                PanelText {
                    Layout.fillWidth: true
                    visible: root.actionFailed
                    color: Commons.Color.urgent
                    text: strings.t("actionFailed")
                }

                RowLayout {
                    Layout.fillWidth: true
                    Ui.Button {
                        Layout.fillWidth: true
                        focusable: true
                        bordered: true
                        visible: root.canStart || root.active
                        enabled: !control.running && (root.active || !!network.currentValue)
                        text: strings.t(root.active ? "stop" : "start")
                        onClicked: {
                            if (root.active) root.run(["stop"])
                            else root.start(network.currentValue)
                        }
                    }
                    Ui.Button {
                        focusable: true
                        visible: root.active
                        enabled: !control.running
                        text: strings.t(root.copied ? "copied" : "copy")
                        onClicked: root.run(["copy"])
                    }
                    Ui.Button {
                        focusable: true
                        visible: !root.active
                        text: strings.t("openApp")
                        onClicked: root.openApp()
                    }
                }
            }
        }
    }
}
