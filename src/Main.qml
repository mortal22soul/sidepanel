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

    readonly property bool active: backend.url.length > 0
    function toggleSession() {
        if (active)
            backend.stop()
        else if (networks.currentValue)
            backend.start(networks.currentValue, touch.checked)
    }

    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; onActivated: window.close() }
    Shortcut {
        sequence: "Space"
        context: Qt.ApplicationShortcut
        enabled: !networks.activeFocus && !placement.activeFocus && !primary.activeFocus && !copy.activeFocus
        onActivated: window.toggleSession()
    }
    Shortcut { sequence: "?"; context: Qt.ApplicationShortcut; onActivated: keys.open() }
    onClosing: backend.stop()

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 28
        spacing: 14

        Label { text: qsTr("Sidepanel"); font.pixelSize: 32; font.weight: Font.DemiBold }
        Label {
            Layout.fillWidth: true
            text: window.active
                ? (backend.connected ? qsTr("iPad connected") : qsTr("Open Sidepanel on your iPad"))
                : qsTr("Use your iPad as a second display.")
            wrapMode: Text.WordWrap
            color: backend.connected ? theme.accent : "#b9b9c0"
        }

        Item { Layout.fillHeight: !window.active }

        ColumnLayout {
            visible: !window.active
            Layout.fillWidth: true
            spacing: 5
            Label { text: qsTr("Network interface"); font.weight: Font.Medium }
            RowLayout {
                Layout.fillWidth: true
                ComboBox {
                    id: networks
                    Layout.fillWidth: true
                    model: backend.networks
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
                checked: initialTouch
            }
        }

        Image {
            Layout.alignment: Qt.AlignHCenter
            Layout.fillHeight: true
            Layout.minimumHeight: 180
            Layout.maximumHeight: 246
            Layout.preferredWidth: height
            visible: window.active
            fillMode: Image.PreserveAspectFit
            smooth: false
            cache: false
            source: window.active ? "image://pairing/" + encodeURIComponent(backend.url) : ""
            Accessible.name: qsTr("Pairing QR code")
        }

        Label {
            Layout.fillWidth: true
            visible: window.active && backend.pairingCode.length > 0
            textFormat: Text.PlainText
            text: qsTr("iPad app setup code\n%1").arg(backend.pairingCode)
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
                currentValue: backend.displayPosition
                onActivated: {
                    if (!backend.setDisplayPosition(currentValue))
                        currentValue = backend.displayPosition
                }
            }
        }

        Label {
            Layout.fillWidth: true
            visible: backend.status.length > 0
            text: backend.status
            wrapMode: Text.WordWrap
            color: "#ff9d98"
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

    Dialog {
        id: keys
        anchors.centerIn: parent
        title: qsTr("Keyboard shortcuts")
        standardButtons: Dialog.Close
        Label { text: qsTr("Space   Start or stop the display\nQ          Quit Sidepanel\n?           Show keyboard shortcuts") }
    }
}
