/*
    Windi Quick Settings: the switches people reach for, in one pop-up.
    SPDX-License-Identifier: GPL-3.0-or-later
*/
import QtQuick
import QtQuick.Layouts
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.components as PC3
import org.kde.plasma.plasma5support as P5Support
import org.kde.plasma.networkmanagement as PlasmaNM
import org.kde.bluezqt as BluezQt
import org.kde.plasma.private.volume as Volume
import org.kde.plasma.private.battery
import org.kde.plasma.private.batterymonitor
import org.kde.plasma.private.brightnesscontrolplugin
import org.kde.plasma.private.mpris as Mpris
import org.kde.notificationmanager as NotificationManager
import org.kde.kirigami as Kirigami
import org.kde.kcmutils as KCMUtils

PlasmoidItem {
    id: root
    readonly property bool vertical: Plasmoid.formFactor === PlasmaCore.Types.Vertical

    // The layout script also asks for Win+A, but on a first sign-in Plasma sometimes
    // registers the widget's action after that and leaves it without a shortcut.
    Timer {
        interval: 2500; running: !Plasmoid.configuration.shortcutReady
        onTriggered: {
            Plasmoid.globalShortcut = ""
            Plasmoid.globalShortcut = "Meta+A"
            Plasmoid.configuration.shortcutReady = true
        }
    }

    // ---- network ------------------------------------------------------------
    PlasmaNM.Handler { id: nmHandler }
    PlasmaNM.EnabledConnections { id: nmEnabled }
    PlasmaNM.AvailableDevices { id: nmDevices }
    PlasmaNM.NetworkStatus { id: nmStatus }
    PlasmaNM.WirelessStatus { id: wifi }
    PlasmaNM.ConnectionIcon { id: nmIcon }
    // nmStatus.activeConnections is never empty: without a network it holds the word "Disconnected", in
    // the language of the user. The name of the icon is the same in every language.
    readonly property bool online: nmIcon.connectionIcon.length > 0 && !/available|disconnect|flightmode/.test(nmIcon.connectionIcon)
    readonly property bool wifiOn: nmDevices.wirelessDeviceAvailable && nmEnabled.wirelessEnabled

    // ---- Bluetooth ----------------------------------------------------------
    readonly property var bt: BluezQt.Manager
    readonly property bool btAvailable: bt.rfkill.state !== BluezQt.Rfkill.Unknown || bt.adapters.length > 0
    readonly property bool btOn: bt.bluetoothOperational
    function toggleBluetooth() {
        const turnOn = !btOn
        bt.bluetoothBlocked = !turnOn
        for (const adapter of bt.adapters) adapter.powered = turnOn
    }

    // Pairing can ask to compare a number. That question takes the focus and closes the
    // pop-up, so the steps after it must not live on the Bluetooth page.
    QtObject {
        id: pairing
        property string working            // address of the device we are busy with
        property string failed
        function run(device, call, next) {
            failed = ""; working = device.address
            call.finished.connect(c => {
                if (c.error) { working = ""; failed = device.address } else if (next) next(); else working = ""
            })
        }
        // Comparing a number on a phone can take longer than the 25 seconds D-Bus waits for an
        // answer, so what counts is whether the device ends up paired, not that answer.
        property string adding
        function add(device) {
            failed = ""; working = device.address; adding = device.address
            const done = () => { if (adding !== device.address) return; adding = ""; device.trusted = true; run(device, device.connectToDevice()) }
            device.pairedChanged.connect(() => { if (device.paired) done() })
            device.pair().finished.connect(c => {
                if (device.paired) done()
                else if (c.error && !/reply/i.test(c.errorText)) giveUp()
            })
            patience.restart()
        }
        function giveUp() { if (adding === "") return; failed = adding; adding = ""; working = "" }
    }
    Timer { id: patience; interval: 90000; onTriggered: pairing.giveUp() }

    // ---- sound --------------------------------------------------------------
    // PreferredDevice only learns about changes. Sound that was ready before this widget
    // would be missed, so fall back to the list of outputs.
    readonly property var sink: Volume.PreferredDevice.sink ?? sinks.current
    Instantiator {
        id: sinks
        property var current: null
        function pick() { let best = null; for (let i = 0; i < count; i++) { const o = objectAt(i); if (o && (!best || o.model.Default)) best = o.model.PulseObject } current = best }
        model: Volume.SinkModel {}
        delegate: QtObject { required property var model; readonly property bool preferred: model.Default; onPreferredChanged: sinks.pick() }
        onObjectAdded: Qt.callLater(pick)
        onObjectRemoved: Qt.callLater(pick)
    }
    Mpris.Mpris2Model { id: players }
    readonly property real volume: sink ? sink.volume / Volume.PulseAudio.NormalVolume : 0
    readonly property bool muted: !sink || sink.muted
    readonly property string volumeIcon: muted || volume <= 0 ? "audio-volume-muted-symbolic" : volume < 0.34 ? "audio-volume-low-symbolic"
                                         : volume < 0.67 ? "audio-volume-medium-symbolic" : "audio-volume-high-symbolic"
    function setVolume(v) {
        if (!sink) return
        sink.volume = Math.round(Math.max(0, Math.min(1, v)) * Volume.PulseAudio.NormalVolume)
        sink.muted = v <= 0
    }

    // ---- screen, power, notifications ---------------------------------------
    ScreenBrightnessControl { id: brightness; isSilent: root.expanded }
    BatteryControlModel { id: battery }
    PowerProfilesControl { id: profiles; isSilent: true }
    NotificationManager.Settings { id: notifications }
    readonly property bool quiet: {
        const until = notifications.notificationsInhibitedUntil
        return !isNaN(until.getTime()) && until.getTime() > clock.now
    }
    QtObject { id: clock; property double now: Date.now() }
    Timer { interval: 60000; repeat: true; triggeredOnStart: true; running: root.expanded || root.quiet; onTriggered: clock.now = Date.now() }
    function toggleQuiet() {
        clock.now = Date.now()
        if (quiet) {
            notifications.notificationsInhibitedUntil = undefined
            notifications.revokeApplicationInhibitions()
        } else {
            const until = new Date(); until.setFullYear(until.getFullYear() + 1)
            notifications.notificationsInhibitedUntil = until
        }
        notifications.save()
    }

    readonly property bool dark: Kirigami.ColorUtils.brightnessForColor(Kirigami.Theme.backgroundColor) === Kirigami.ColorUtils.Dark
    property bool nightLight: false

    P5Support.DataSource {
        id: shell
        engine: "executable"
        onNewData: (source, data) => {
            if (source.startsWith("kreadconfig6")) root.nightLight = data.stdout.trim() === "true"
            disconnectSource(source)
        }
        function run(cmd) { connectSource(cmd) }
    }
    function open(cmd) { root.expanded = false; shell.run(cmd) }
    function settings(page) { root.expanded = false; KCMUtils.KCMLauncher.openSystemSettings(page) }
    function readNightLight() { shell.run("kreadconfig6 --file kwinrc --group NightColor --key Active") }
    onExpandedChanged: open => { if (open) { readNightLight(); if (wifiOn) nmHandler.requestScan() } else page = "" }
    Component.onCompleted: readNightLight()

    Plasmoid.icon: "configure"
    toolTipMainText: i18n("Quick Settings")
    toolTipSubText: [nmStatus.activeConnections, sink ? i18n("Volume %1%", Math.round(volume * 100)) : "",
                     battery.hasBatteries ? i18n("Battery %1%", battery.percent) : ""].filter(s => s.length > 0).join("\n")

    switchWidth: 200; switchHeight: 200

    compactRepresentation: MouseArea {
        id: compact
        property bool wasExpanded: false
        implicitWidth: strip.implicitWidth + 18
        implicitHeight: strip.implicitHeight + 12
        Layout.minimumWidth: root.vertical ? 0 : implicitWidth
        Layout.maximumWidth: root.vertical ? Infinity : implicitWidth
        Layout.minimumHeight: root.vertical ? implicitHeight : 0
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton
        onPressed: wasExpanded = root.expanded
        onClicked: event => {
            if (event.button === Qt.MiddleButton) { if (root.sink) root.sink.muted = !root.sink.muted }
            else root.expanded = !wasExpanded
        }
        // One step of a wheel is 120. A touchpad sends many small pieces, and scrolling sideways none for y.
        property real turned: 0
        onWheel: event => {
            const d = event.angleDelta.y * (event.inverted ? -1 : 1)
            turned = (d * turned < 0 ? 0 : turned) + d          // turning around starts from zero
            const steps = Math.trunc(turned / 120)
            if (steps === 0) return
            turned -= steps * 120
            root.setVolume(root.volume + steps * 0.05)
        }
        Accessible.role: Accessible.Button
        Accessible.name: root.toolTipMainText
        Accessible.description: root.toolTipSubText
        Accessible.onPressAction: root.expanded = !root.expanded

        Rectangle {
            anchors { fill: parent; topMargin: root.vertical ? 0 : 4; bottomMargin: anchors.topMargin; leftMargin: 1; rightMargin: 1 }
            radius: 8
            color: Kirigami.Theme.textColor
            opacity: compact.pressed ? 0.06 : compact.containsMouse ? 0.10 : root.expanded ? 0.08 : 0
            Behavior on opacity { NumberAnimation { duration: 100 } }
        }
        GridLayout {
            id: strip
            anchors.centerIn: parent
            flow: root.vertical ? GridLayout.TopToBottom : GridLayout.LeftToRight
            columnSpacing: 9; rowSpacing: 8
            component TrayIcon: Kirigami.Icon { roundToIconSize: false; Layout.preferredWidth: 17; Layout.preferredHeight: 17; isMask: true; color: Kirigami.Theme.textColor }
            TrayIcon { source: nmIcon.connectionIcon || "network-wired-disconnected-symbolic" }
            TrayIcon { source: root.volumeIcon }
            TrayIcon {
                visible: battery.hasInternalBatteries
                source: "battery-" + String(Math.round(battery.percent / 10) * 10).padStart(3, "0") + (battery.pluggedIn ? "-charging" : "") + "-symbolic"
            }
        }
    }

    property string page: ""          // "", "wifi", "bluetooth", "hotspot" or "sound"
    fullRepresentation: Item {
        id: panel
        readonly property real wanted: root.page === "" ? content.implicitHeight + 16 : Math.max(content.implicitHeight + 16, 430)
        Layout.minimumWidth: 372; Layout.maximumWidth: 372; Layout.preferredWidth: 372
        Layout.minimumHeight: wanted; Layout.maximumHeight: wanted; Layout.preferredHeight: wanted

        Loader {
            id: sub
            anchors { fill: parent; margins: 8 }
            active: root.page !== ""
            opacity: active ? 1 : 0
            sourceComponent: root.page === "wifi" ? wifiPage : root.page === "bluetooth" ? bluetoothPage : root.page === "sound" ? soundPage : root.page === "hotspot" ? hotspotPage : null
            transform: Translate { x: sub.active ? 0 : 40; Behavior on x { NumberAnimation { duration: 170; easing.type: Easing.OutCubic } } }
            Behavior on opacity { NumberAnimation { duration: 130 } }
        }
        Component { id: wifiPage; WifiPage { nm: nmHandler; wifiOn: root.wifiOn; onBack: if (share) share = null; else root.page = ""; onOpenSettings: p => root.settings(p) } }
        Component { id: bluetoothPage; BluetoothPage { links: pairing; onToggled: root.toggleBluetooth(); onBack: root.page = ""; onOpenSettings: p => root.settings(p) } }
        Component { id: hotspotPage; HotspotPage { nm: nmHandler; onBack: root.page = ""; onOpenSettings: p => root.settings(p) } }
        Component { id: soundPage; SoundPage { onBack: root.page = ""; onOpenSettings: p => root.settings(p) } }

        ColumnLayout {
            id: content
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
            spacing: 14
            readonly property bool front: root.page === ""
            opacity: front ? 1 : 0
            visible: opacity > 0
            transform: Translate { x: content.front ? 0 : -40; Behavior on x { NumberAnimation { duration: 170; easing.type: Easing.OutCubic } } }
            Behavior on opacity { NumberAnimation { duration: 110 } }

            MediaCard { player: players.currentPlayer }

            GridLayout {
                id: tiles
                columns: 2; columnSpacing: 10; rowSpacing: 10
                Layout.fillWidth: true
                // a tile without a neighbour takes the whole line
                readonly property var shown: { const v = []; for (const c of children) if (c instanceof Tile && c.available) v.push(c); return v }
                Tile {
                    icon: "network-wireless-symbolic"; title: i18n("Wi-Fi")
                    available: nmDevices.wirelessDeviceAvailable
                    on: root.wifiOn; more: true
                    status: !on ? i18n("Off") : wifi.wifiSSID || (nmIcon.connecting ? i18n("Connecting…") : i18n("Not connected"))
                    onToggled: if (on && !wifi.wifiSSID) root.page = "wifi"; else nmHandler.enableWireless(!on)
                    onMoreClicked: root.page = "wifi"
                }
                Tile {
                    icon: "network-wired-symbolic"; title: i18n("Internet")
                    available: !nmDevices.wirelessDeviceAvailable
                    on: root.online; more: true
                    status: on ? i18n("Connected") : nmIcon.connecting ? i18n("Connecting…") : i18n("Not connected")
                    onToggled: root.settings("kcm_networkmanagement")
                    onMoreClicked: root.settings("kcm_networkmanagement")
                }
                Tile {
                    icon: "network-bluetooth-symbolic"; title: i18n("Bluetooth")
                    available: root.btAvailable
                    on: root.btOn; more: true
                    status: !on ? i18n("Off") : root.bt.connectedDevices.length > 0 ? root.bt.connectedDevices.map(d => d.name).join(", ") : i18n("On")
                    onToggled: root.toggleBluetooth()
                    onMoreClicked: root.page = "bluetooth"
                }
                Tile {
                    icon: "weather-clear-night-symbolic"; title: i18n("Dark mode")
                    on: root.dark
                    status: on ? i18n("On") : i18n("Off")
                    onToggled: shell.run("plasma-apply-lookandfeel -a org.windi." + (on ? "light" : "dark") + ".desktop")
                }
                Tile {
                    icon: "redshift-status-on-symbolic"; title: i18n("Night light")
                    on: root.nightLight; more: true
                    status: on ? i18n("Warmer colours") : i18n("Off")
                    onToggled: {
                        root.nightLight = !root.nightLight
                        shell.run("sh -c 'kwriteconfig6 --notify --file kwinrc --group NightColor --key Mode Constant; kwriteconfig6 --notify --file kwinrc --group NightColor --key Active --type bool " + root.nightLight + "'")
                    }
                    onMoreClicked: root.settings("kcm_nightlight")
                }
                Tile {
                    icon: on ? "notifications-disabled-symbolic" : "notifications-symbolic"; title: i18n("Do not disturb")
                    on: root.quiet
                    status: on ? i18n("Notifications are silent") : i18n("Off")
                    onToggled: root.toggleQuiet()
                }
                Tile {
                    readonly property bool saver: profiles.activeProfile === "power-saver"
                    icon: "battery-profile-powersave-symbolic"; title: i18n("Energy saver")
                    available: battery.hasInternalBatteries && profiles.profiles.indexOf("power-saver") >= 0
                    on: saver; more: true
                    status: on ? i18n("On") : i18n("Off")
                    onToggled: profiles.setProfile(saver ? "balanced" : "power-saver")
                    onMoreClicked: root.settings("kcm_powerdevilprofilesconfig")
                }
                Tile {
                    icon: "network-wireless-hotspot-symbolic"; title: i18n("Hotspot")
                    available: nmHandler.hotspotSupported
                    on: nmHandler.hotspotActive; more: true
                    status: on ? i18n("Sharing the internet") : i18n("Off")
                    onToggled: if (on) nmHandler.stopHotspot(); else { nmHandler.createHotspot(); root.page = "hotspot" }
                    onMoreClicked: root.page = "hotspot"
                }
            }

            SliderRow {
                visible: root.sink !== null && root.sink !== undefined
                icon: root.volumeIcon; label: i18n("Volume")
                value: root.volume; dimmed: root.muted; more: true
                onMoved: v => root.setVolume(v)
                onIconClicked: if (root.sink) root.sink.muted = !root.sink.muted
                onMoreClicked: root.page = "sound"
            }
            Repeater {
                model: brightness.isBrightnessAvailable ? brightness.displays : null
                delegate: SliderRow {
                    required property var model
                    readonly property int full: model.maxBrightness ?? 100
                    icon: "video-display-brightness-symbolic"
                    label: i18n("Brightness of %1", model.label ?? "")
                    value: full > 0 ? (model.brightness ?? 0) / full : 0
                    onMoved: v => brightness.setBrightness(model.displayName, Math.max(1, Math.round(v * full)))
                }
            }

            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.09) }

            RowLayout {
                Layout.fillWidth: true
                spacing: 2
                PC3.Label {
                    Layout.fillWidth: true
                    font.pixelSize: 12; opacity: 0.8; elide: Text.ElideRight; maximumLineCount: 1
                    text: !battery.hasBatteries ? Qt.formatDate(new Date(clock.now), Qt.locale(), Locale.LongFormat)
                        : battery.pluggedIn ? i18n("%1% · plugged in", battery.percent) : i18n("%1% battery", battery.percent)
                }
                component Tool: PC3.ToolButton {
                    property string tip
                    display: PC3.AbstractButton.IconOnly
                    text: tip
                    PC3.ToolTip { text: parent.tip }
                }
                Tool { icon.name: "camera-photo-symbolic"; tip: i18n("Take a screenshot"); onClicked: root.open("systemd-run --user --quiet --collect --slice=app.slice sh -c 'sleep 0.4; exec spectacle --region'") }
                Tool { icon.name: "system-lock-screen-symbolic"; tip: i18n("Lock"); onClicked: root.open("loginctl lock-session") }
                Tool { icon.name: "configure-symbolic"; tip: i18n("All settings"); onClicked: root.settings("kcm_landingpage") }
            }
        }
    }
}
