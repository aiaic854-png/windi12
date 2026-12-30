import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.plasma.networkmanagement as PlasmaNM
import org.kde.kirigami as Kirigami

SubPage {
    id: page
    required property var nm               // the plasma-nm handler
    property bool wifiOn: false
    property string openRow                // which network shows its password box or buttons
    property var share: null               // {data, ssid, password} while the QR code is on screen
    property string failed                 // the network that could not be joined
    property string last

    title: share ? i18n("Share %1", share.ssid) : i18n("Wi-Fi")
    switchable: !share
    on: wifiOn
    onToggled: nm.enableWireless(!wifiOn)
    settingsPage: "kcm_networkmanagement"; settingsText: i18n("More network settings")

    Timer { interval: 12000; repeat: true; running: page.wifiOn && !page.share; triggeredOnStart: true; onTriggered: page.nm.requestScan() }
    PlasmaNM.NetworkModel { id: networks }
    PlasmaNM.AppletProxyModel { id: sorted; sourceModel: networks }
    Connections {
        target: page.nm
        function onConnectionActivationFailed() { page.failed = page.last }
        function onWifiCodeReceived(data, ssid, password) { if (data.length > 0) page.share = { data: data, ssid: ssid, password: password ?? "" } }
    }

    ShareCode { visible: page.share !== null; code: page.share?.data ?? ""; password: page.share?.password ?? "" }

    PC3.Label {
        visible: !page.share && (!page.wifiOn || list.count === 0 || list.shown === 0)
        text: page.wifiOn ? i18n("Looking for networks…") : i18n("Turn on Wi-Fi to see the networks around you.")
        opacity: 0.7; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
        Layout.fillWidth: true; Layout.topMargin: 40
    }

    Repeater {
        id: list
        property int shown: 0
        model: page.wifiOn && !page.share ? sorted : null
        delegate: ListRow {
            id: net
            required property var model
            required property int index
            readonly property bool wireless: model.Type === PlasmaNM.Enums.Wireless
            readonly property bool vpn: model.Type === PlasmaNM.Enums.Vpn
            readonly property bool known: (model.Uuid ?? "").length > 0
            readonly property bool connected: model.ConnectionState === PlasmaNM.Enums.Activated
            readonly property bool connecting: model.ConnectionState === PlasmaNM.Enums.Activating
            readonly property bool simplePassword: [PlasmaNM.Enums.StaticWep, PlasmaNM.Enums.WpaPsk, PlasmaNM.Enums.Wpa2Psk, PlasmaNM.Enums.SAE].indexOf(model.SecurityType) >= 0
            readonly property bool secured: model.SecurityType > PlasmaNM.Enums.NoneSecurity && model.SecurityType !== PlasmaNM.Enums.OWE
            readonly property string key: (model.Ssid || model.Name) + (model.Uuid ?? "")

            visible: wireless || vpn
            Component.onCompleted: if (visible) list.shown++
            Component.onDestruction: if (visible) list.shown--
            icon: vpn ? "network-vpn-symbolic" : model.Signal >= 66 ? "network-wireless-connected-100-symbolic" : model.Signal >= 40 ? "network-wireless-connected-50-symbolic"
                      : model.Signal >= 15 ? "network-wireless-connected-25-symbolic" : "network-wireless-connected-00-symbolic"
            title: model.ItemUniqueName
            on: connected; busy: connecting
            open: page.openRow === key
            status: connected ? i18n("Connected") : connecting ? i18n("Connecting…") : page.failed === key ? i18n("Could not connect. Check the password.")
                  : known ? i18n("Saved") : secured ? "" : i18n("Open: anyone nearby can see what you send")
            trailing: Kirigami.Icon { roundToIconSize: false; visible: net.secured && !net.known && !net.open; source: "object-locked-symbolic"; isMask: true; color: Kirigami.Theme.textColor; opacity: 0.6; Layout.preferredWidth: 16; Layout.preferredHeight: 16; Layout.rightMargin: 6 }

            // keep this line where it is while someone types
            onOpenChanged: sorted.setData(sorted.index(index, 0), open, PlasmaNM.NetworkModel.DelayModelUpdatesRole)
            onClicked: {
                if (connected || connecting || (known && open)) page.openRow = open ? "" : key
                else if (known) join("")
                else if (simplePassword) page.openRow = open ? "" : key
                else join("")
            }
            function join(password) {
                page.failed = ""; page.last = key
                if (known) page.nm.activateConnection(model.ConnectionPath, model.DevicePath, model.SpecificPath)
                else page.nm.addAndActivateConnection(model.DevicePath, model.SpecificPath, password)
                page.openRow = ""
            }
            RowLayout {
                visible: !net.known && net.simplePassword
                Layout.fillWidth: true
                spacing: 6
                PC3.TextField {
                    id: field
                    Layout.fillWidth: true
                    placeholderText: i18n("Password")
                    echoMode: eye.checked ? TextInput.Normal : TextInput.Password
                    inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase | Qt.ImhSensitiveData
                    readonly property bool good: net.model.SecurityType === PlasmaNM.Enums.StaticWep ? text.length >= 5 : text.length >= 8 || (net.model.SecurityType === PlasmaNM.Enums.SAE && text.length > 0)
                    onAccepted: if (good) net.join(text)
                    onVisibleChanged: if (visible) forceActiveFocus(); else text = ""
                    Keys.onEscapePressed: page.openRow = ""
                }
                PC3.ToolButton { id: eye; checkable: true; icon.name: checked ? "password-show-off" : "password-show-on"; Accessible.name: i18n("Show the password") }
                PC3.Button { text: i18n("Connect"); enabled: field.good; highlighted: true; onClicked: net.join(field.text) }
            }
            RowLayout {
                visible: net.known
                Layout.fillWidth: true
                spacing: 6
                PC3.Button { text: net.connected || net.connecting ? i18n("Disconnect") : i18n("Connect"); onClicked: { if (net.connected || net.connecting) page.nm.deactivateConnection(net.model.ConnectionPath, net.model.DevicePath); else net.join(""); page.openRow = "" } }
                PC3.Button { visible: net.wireless; text: i18n("Forget"); onClicked: { page.nm.removeConnection(net.model.ConnectionPath); page.openRow = "" } }
                Item { Layout.fillWidth: true }
                PC3.Button { visible: net.wireless && net.simplePassword; icon.name: "view-barcode-qr"; text: i18n("Share"); onClicked: page.nm.requestWifiCode(net.model.ConnectionPath, net.model.Ssid, net.model.SecurityType) }
            }
        }
    }
}
