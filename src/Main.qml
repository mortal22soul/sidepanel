import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: window
    visible: true
    width: 450
    height: 550
    minimumWidth: 390
    minimumHeight: 530
    title: qsTr("Sidepanel")
    color: "#171719"

    Material.theme: Material.Dark
    Material.accent: theme.accent
    Material.roundedScale: theme.radius
    LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
    LayoutMirroring.childrenInherit: true

    readonly property var hostState: backend.state
    readonly property var pending: window.hostState.pending || ({})
    readonly property bool hasDisplay: !!window.hostState.url
    function toggleSession() {
        if (hasDisplay)
            backend.command("stop")
        else if (networks.currentValue)
            backend.command("start", {address: networks.currentValue, touch: touch.checked})
    }

    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; onActivated: window.close() }
    Shortcut {
        sequence: "Space"
        context: Qt.ApplicationShortcut
        enabled: !networks.activeFocus && !placement.activeFocus && !primary.activeFocus && !copy.activeFocus && !setupCode.activeFocus
        onActivated: window.toggleSession()
    }
    Shortcut { sequence: "?"; context: Qt.ApplicationShortcut; onActivated: keys.open() }


    ScrollView {
        anchors.fill: parent
        anchors.margins: 20
        contentWidth: availableWidth

    ColumnLayout {
        width: window.width - 42
        spacing: 14

        Label { text: qsTr("Sidepanel"); font.pixelSize: 32; font.weight: Font.DemiBold }
        Label {
            Layout.fillWidth: true
            text: window.hasDisplay
                ? (window.hostState.state === "playing" ? qsTr("iPad connected")
                    : window.hostState.state === "negotiating" ? qsTr("Negotiating video…")
                    : window.hostState.state === "waiting for frames" ? qsTr("Waiting for the first frame…")
                    : qsTr("Open Sidepanel on your iPad"))
                : qsTr("Use your iPad as a second display.")
            wrapMode: Text.WordWrap
            color: window.hostState.connected ? theme.accent : "#b9b9c0"
        }

        ColumnLayout {
            visible: !!pending.id
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: qsTr("Pair an iPad only if both values match.\nHost ID %1 · Request %2")
                    .arg(pending.code || "").arg(pending.reference || "")
            }
            RowLayout {
                Button { text: qsTr("Approve"); onClicked: backend.command("approve", {id: pending.id}) }
                Button { text: qsTr("Deny"); onClicked: backend.command("deny", {id: pending.id}) }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            CheckBox {
                Layout.fillWidth: true
                text: qsTr("Allow paired iPad to start the display")
                checked: !!window.hostState.remote
                onToggled: backend.command("remote", {enabled: checked})
            }
            Button {
                visible: !!window.hostState.paired
                text: qsTr("Revoke iPad")
                onClicked: backend.command("revoke")
            }
        }

        Label {
            visible: !!window.hostState.pairedDevice
            textFormat: Text.PlainText
            text: qsTr("Trusted device: %1").arg(window.hostState.pairedDevice || "")
        }

        ColumnLayout {
            visible: !window.hasDisplay
            Layout.fillWidth: true
            spacing: 5
            Label { text: qsTr("Network interface"); font.weight: Font.Medium }
            RowLayout {
                Layout.fillWidth: true
                ComboBox {
                    id: networks
                    Layout.fillWidth: true
                    model: (window.hostState.networks || [])
                    textRole: "label"
                    valueRole: "address"
                    Accessible.name: qsTr("Network interface")
                    displayText: count ? currentText : qsTr("No IPv4 network available")
                }
                Button { text: qsTr("Refresh"); onClicked: backend.refreshNetworks() }
            }
            CheckBox {
                id: touch
                text: qsTr("Allow iPad touch")
                checked: !!window.hostState.touch
                onToggled: backend.command("touch", {enabled: checked})
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: !!window.hostState.code
            spacing: 4
            Label { text: qsTr("Browser and legacy app setup code") }
            RowLayout {
                Layout.fillWidth: true
                TextField {
                    id: setupCode
                    Layout.fillWidth: true
                    readOnly: true
                    selectByMouse: true
                    font.family: "monospace"
                    text: window.hostState.code || ""
                    Accessible.name: qsTr("Setup code")
                }
                Button {
                    text: qsTr("Copy code")
                    onClicked: {
                        setupCode.selectAll()
                        setupCode.copy()
                    }
                }
            }
        }

        Image {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredHeight: 170
            Layout.preferredWidth: 170
            visible: window.hasDisplay
            fillMode: Image.PreserveAspectFit
            smooth: false
            cache: false
            source: window.hasDisplay ? "image://pairing/" + encodeURIComponent(window.hostState.url) : ""
            Accessible.name: qsTr("Pairing QR code")
        }

        Label {
            Layout.fillWidth: true
            visible: window.hasDisplay
            text: qsTr("Drag a window toward the iPad display.")
            wrapMode: Text.WordWrap
            color: "#b9b9c0"
        }

        RowLayout {
            Layout.fillWidth: true
            Label { text: qsTr("iPad position"); font.weight: Font.Medium }
            ComboBox {
                id: placement
                Layout.fillWidth: true
                Accessible.name: qsTr("iPad position")
                textRole: "label"
                valueRole: "value"
                model: [
                    { label: qsTr("Right"), value: "right" },
                    { label: qsTr("Left"), value: "left" },
                    { label: qsTr("Above"), value: "above" },
                    { label: qsTr("Below"), value: "below" }
                ]
                currentValue: window.hostState.position || "right"
                onActivated: {
                    if (!backend.command("placement", {position: currentValue}))
                        currentValue = window.hostState.position || "right"
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Label { text: qsTr("Reference display") }
            ComboBox {
                Layout.fillWidth: true
                model: [{label: qsTr("Automatic"), value: ""}].concat(
                    (window.hostState.monitors || []).map(name => ({label: name, value: name})))
                textRole: "label"
                valueRole: "value"
                currentValue: window.hostState.reference || ""
                onActivated: backend.command("reference", {monitor: currentValue})
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Label { text: qsTr("Reconnect hold (seconds)") }
            SpinBox {
                value: window.hostState.hold ?? 45
                from: 0
                to: 120
                editable: true
                onValueModified: backend.command("hold", {seconds: value})
            }
            Button {
                text: qsTr("Copy diagnostics")
                enabled: !!window.hostState.diagnostics
                onClicked: backend.copyDiagnostics()
            }
        }

        Label {
            Layout.fillWidth: true
            visible: !!window.hostState.status
            text: window.hostState.status || ""
            wrapMode: Text.WordWrap
            color: "#ff9d98"
        }

        Label {
            Layout.fillWidth: true
            visible: !!window.hostState.usbStatus
            text: window.hostState.usbStatus || ""
            wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            Button {
                id: primary
                Layout.fillWidth: true
                text: window.hasDisplay ? qsTr("Stop display") : qsTr("Start display")
                highlighted: true
                enabled: window.hasDisplay || networks.count > 0
                onClicked: window.toggleSession()
            }
            Button {
                id: copy
                visible: window.hasDisplay
                text: qsTr("Copy link")
                onClicked: backend.copyLink()
            }
        }
    }

    }

    Dialog {
        id: keys
        anchors.centerIn: parent
        title: qsTr("Keyboard shortcuts")
        standardButtons: Dialog.Close
        Label { text: qsTr("Space   Start or stop the display\nQ          Close Sidepanel\n?           Show keyboard shortcuts") }
    }
}
