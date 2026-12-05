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

    readonly property var state: backend.state
    readonly property var pending: state.pending || ({})
    readonly property bool active: !!state.url
    function toggleSession() {
        if (active)
            backend.command("stop")
        else if (networks.currentValue)
            backend.command("start", {address: networks.currentValue, touch: touch.checked})
    }

    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; onActivated: window.close() }
    Shortcut {
        sequence: "Space"
        context: Qt.ApplicationShortcut
        enabled: !networks.activeFocus && !placement.activeFocus && !primary.activeFocus && !copy.activeFocus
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
            text: window.active
                ? (state.state === "playing" ? qsTr("iPad connected")
                    : state.state === "negotiating" ? qsTr("Negotiating video…")
                    : state.state === "waiting for frames" ? qsTr("Waiting for the first frame…")
                    : qsTr("Open Sidepanel on your iPad"))
                : qsTr("Use your iPad as a second display.")
            wrapMode: Text.WordWrap
            color: state.connected ? theme.accent : "#b9b9c0"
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
                checked: !!state.remote
                onToggled: backend.command("remote", {enabled: checked})
            }
            Button {
                visible: !!state.paired
                text: qsTr("Revoke iPad")
                onClicked: backend.command("revoke")
            }
        }

        ColumnLayout {
            visible: !window.active
            Layout.fillWidth: true
            spacing: 5
            Label { text: qsTr("Network interface"); font.weight: Font.Medium }
            Label {
            visible: !!state.pairedDevice
            textFormat: Text.PlainText
            text: qsTr("Trusted device: %1").arg(state.pairedDevice || "")
        }

        RowLayout {
                Layout.fillWidth: true
                ComboBox {
                    id: networks
                    Layout.fillWidth: true
                    model: (state.networks || [])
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
                checked: !!state.touch
                onToggled: backend.command("touch", {enabled: checked})
            }
        }

        Image {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredHeight: 170
            Layout.preferredWidth: 170
            visible: window.active
            fillMode: Image.PreserveAspectFit
            smooth: false
            cache: false
            source: window.active ? "image://pairing/" + encodeURIComponent(state.url) : ""
            Accessible.name: qsTr("Pairing QR code")
        }

        Label {
            Layout.fillWidth: true
            visible: window.active && !!state.code
            textFormat: Text.PlainText
            text: qsTr("iPad app setup code\n%1").arg(state.code)
            horizontalAlignment: Text.AlignHCenter
        }

        Label {
            Layout.fillWidth: true
            visible: window.active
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
                currentValue: state.position || "right"
                onActivated: {
                    if (!backend.command("placement", {position: currentValue}))
                        currentValue = state.position || "right"
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Label { text: qsTr("Reference display") }
            ComboBox {
                Layout.fillWidth: true
                model: [{label: qsTr("Automatic"), value: ""}].concat(
                    (state.monitors || []).map(name => ({label: name, value: name})))
                textRole: "label"
                valueRole: "value"
                currentValue: state.reference || ""
                onActivated: backend.command("reference", {monitor: currentValue})
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Label { text: qsTr("Reconnect hold (seconds)") }
            SpinBox {
                value: state.hold ?? 45
                from: 0
                to: 120
                editable: true
                onValueModified: backend.command("hold", {seconds: value})
            }
            Button {
                text: qsTr("Copy diagnostics")
                enabled: !!state.diagnostics
                onClicked: backend.copyDiagnostics()
            }
        }

        Label {
            Layout.fillWidth: true
            visible: !!state.status
            text: state.status || ""
            wrapMode: Text.WordWrap
            color: "#ff9d98"
        }

        Label {
            Layout.fillWidth: true
            visible: !!state.usbStatus
            text: state.usbStatus || ""
            wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            Button {
                id: primary
                Layout.fillWidth: true
                text: window.active ? qsTr("Stop display") : qsTr("Start display")
                highlighted: true
                enabled: window.active || networks.count > 0
                onClicked: window.toggleSession()
            }
            Button {
                id: copy
                visible: window.active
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
