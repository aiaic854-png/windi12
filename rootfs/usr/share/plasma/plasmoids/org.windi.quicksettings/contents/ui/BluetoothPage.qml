import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.bluezqt as BluezQt

SubPage {
    id: page
    readonly property var bt: BluezQt.Manager
    readonly property var adapter: bt.usableAdapter
    required property var links            // does the work, and carries on when this page closes
    readonly property string working: links.working
    readonly property string failed: links.failed

    title: i18n("Bluetooth")
    on: bt.bluetoothOperational
    settingsPage: "kcm_bluetooth"; settingsText: i18n("More Bluetooth settings")

    // look for new devices only while this page is open
    function search(yes) { if (!adapter) return; if (yes && !adapter.discovering) adapter.startDiscovery(); else if (!yes && adapter.discovering) adapter.stopDiscovery() }
    onAdapterChanged: Qt.callLater(search, true)
    Component.onCompleted: Qt.callLater(search, true)
    Component.onDestruction: search(false)

    function picture(d) {
        switch (d.type) {
        case BluezQt.Device.Headset: case BluezQt.Device.Headphones: return "audio-headphones-symbolic"
        case BluezQt.Device.AudioVideo: return "audio-speakers-symbolic"
        case BluezQt.Device.Keyboard: return "input-keyboard-symbolic"
        case BluezQt.Device.Mouse: return "input-mouse-symbolic"
        case BluezQt.Device.Joypad: return "input-gaming-symbolic"
        case BluezQt.Device.Phone: return "smartphone-symbolic"
        default: return "network-bluetooth-symbolic"
        }
    }
    component Heading: PC3.Label { font { pixelSize: 11; weight: Font.DemiBold } opacity: 0.65; Layout.leftMargin: 12; Layout.topMargin: 8; Layout.bottomMargin: 2 }

    PC3.Label {
        visible: !page.on
        text: i18n("Turn on Bluetooth to use headphones, mice, keyboards and more without a cable.")
        opacity: 0.7; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
        Layout.fillWidth: true; Layout.topMargin: 40; Layout.leftMargin: 16; Layout.rightMargin: 16
    }
    Repeater {
        model: page.on ? page.bt.devices.filter(d => d.paired) : []
        delegate: ListRow {
            id: mine
            required property var modelData
            icon: page.picture(modelData)
            title: modelData.name
            on: modelData.connected
            busy: page.working === modelData.address
            status: busy ? (modelData.connected ? i18n("Disconnecting…") : i18n("Connecting…")) : page.failed === modelData.address ? i18n("Could not connect. Is it on and nearby?")
                  : !modelData.connected ? i18n("Not connected") : modelData.battery ? i18n("Connected · %1% battery", modelData.battery.percentage) : i18n("Connected")
            onClicked: page.links.run(modelData, modelData.connected ? modelData.disconnectFromDevice() : modelData.connectToDevice())
        }
    }
    Heading { visible: page.on; text: i18n("Nearby. Put the device in pairing mode to see it here.") ; wrapMode: Text.Wrap; Layout.fillWidth: true }
    Repeater {
        model: page.on ? page.bt.devices.filter(d => !d.paired && d.name.length > 0 && d.name.replace(/[-_]/g, ":") !== d.address) : []
        delegate: ListRow {
            required property var modelData
            icon: page.picture(modelData)
            title: modelData.name
            busy: page.working === modelData.address
            status: busy ? i18n("Connecting…") : page.failed === modelData.address ? i18n("That did not work. Try again.") : ""
            onClicked: page.links.add(modelData)
        }
    }
    PC3.BusyIndicator { visible: page.on && (page.adapter?.discovering ?? false); running: visible; Layout.alignment: Qt.AlignHCenter; Layout.preferredWidth: 26; Layout.preferredHeight: 26; Layout.topMargin: 6 }
}
