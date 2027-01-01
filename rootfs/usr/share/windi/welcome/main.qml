/* Windi Welcome: first-run window. SPDX-License-Identifier: GPL-3.0-or-later */
import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.plasma.plasma5support as P5Support
import org.kde.kcmutils as KCMUtils

QQC2.ApplicationWindow {
    id: win
    visible: true
    width: 980; height: 620
    minimumWidth: 860; minimumHeight: 600
    title: qsTr("Welcome to Windi 12")
    color: Kirigami.Theme.backgroundColor

    readonly property bool live: Qt.application.arguments.indexOf("--live") >= 0
    readonly property bool dark: Kirigami.ColorUtils.brightnessForColor(Kirigami.Theme.backgroundColor) === Kirigami.ColorUtils.Dark
    property int page: 0
    readonly property var pages: [
        { heading: live ? qsTr("Try Windi 12,\nor install it") : qsTr("Welcome to\nWindi 12"),
          text: live ? qsTr("You are running from the USB stick. Nothing on this computer changes until you install.") : qsTr("Free and open source. No ads, no account, no tracking.") },
        { heading: qsTr("Make it\nyours"), text: qsTr("Pick a look. You can change all of this later in Settings.") },
        { heading: qsTr("Add your\napps"), text: live ? qsTr("On the USB stick you can look around. Install Windi first to add apps.") : qsTr("One click each. There are thousands more in the App Store.") },
        { heading: qsTr("Get\nset up"), text: qsTr("Everything here is optional. Close this window whenever you like.") },
        { heading: qsTr("Good to\nknow"), text: qsTr("The shortcuts you already use work here too.") }
    ]

    P5Support.DataSource {
        id: shell
        engine: "executable"
        onNewData: (source, data) => {
            if (source.startsWith("/usr/lib/windi/taskbar get")) win.taskbar = data.stdout.trim() || "center"
            else if (source.startsWith("/usr/lib/windi/wallpaper get")) win.wallpaper = data.stdout.trim()
            else if (source.startsWith("/usr/lib/windi/nvidia check")) win.nvidia = data.stdout.trim() === "yes"
            else if (source.startsWith("/usr/lib/windi/accent get")) win.accent = data.stdout.trim()
            else if (source === "/usr/lib/windi/stick-check") win.stick = data["exit code"] === 0 ? "good" : "bad"
            else if (source.startsWith("test -e")) win.everyTime = data["exit code"] === 0
            else if (source.startsWith("kreadconfig6")) win.auto = data.stdout.trim() === "true"
            else if (source.startsWith("/usr/lib/windi/get-app list")) for (const line of data.stdout.split("\n")) { const w = line.split(" "); if (w[0] === "done") win.setApp(w[1], "done"); else if (w[0] === "busy") win.start(w[1]) }
            else if (source.startsWith("/usr/lib/windi/get-app install ")) win.finished(source.split(" ")[2], data["exit code"])
            disconnectSource(source)
        }
        function run(cmd) { connectSource(cmd) }
    }
    // Programs opened from here get a place of their own. As a part of this window they would be
    // killed together with it, even in the middle of installing something.
    function open(cmd) { shell.run("systemd-run --user --quiet --collect --slice=app.slice " + cmd) }
    function settings(page) { KCMUtils.KCMLauncher.openSystemSettings(page) }
    property string taskbar: "center"
    property string wallpaper: "WindiSilk"
    property string accent: ""
    property bool auto: false              // light by day, dark by night
    property var apps: ({})                // app ID: "busy", "done" or "failed"
    property string trouble: ""
    property bool nvidia: false
    property bool everyTime: false         // show this window at every sign-in
    readonly property string everyTimeFile: '"${XDG_CONFIG_HOME:-$HOME/.config}/windi-welcome-always"'   // the same place as in /usr/bin/windi-welcome
    // "Check this USB stick" in the boot menu: "busy", "good" or "bad"
    property string stick: Qt.application.arguments.indexOf("--check") >= 0 ? "busy" : ""
    Component.onCompleted: {
        readLook(); shell.run("/usr/lib/windi/get-app list"); shell.run("/usr/lib/windi/nvidia check"); shell.run("test -e " + everyTimeFile)
        if (stick) shell.run("/usr/lib/windi/stick-check")
    }
    // Again when the page opens: at the very first sign-in this window is there before the taskbar is
    // finished, and later somebody may have changed things in Settings.
    function readLook() {
        shell.run("/usr/lib/windi/taskbar get"); shell.run("/usr/lib/windi/wallpaper get"); shell.run("/usr/lib/windi/accent get")
        shell.run("kreadconfig6 --file kdeglobals --group KDE --key AutomaticLookAndFeel")
    }
    onPageChanged: if (page === 1) readLook()
    function look(kind) {
        auto = kind === "auto"
        shell.run(auto ? "kwriteconfig6 --notify --file kdeglobals --group KDE --key AutomaticLookAndFeel --type bool true" : "plasma-apply-lookandfeel -a org.windi." + kind + ".desktop")
    }
    function setApp(id, state) { const s = Object.assign({}, apps); s[id] = state; apps = s }
    function start(id) { setApp(id, "busy"); shell.run("/usr/lib/windi/get-app install " + id) }
    function get(id) { if (live || apps[id] === "done" || apps[id] === "busy") return; trouble = ""; start(id) }
    function finished(id, code) {
        setApp(id, code === 0 ? "done" : "failed")
        if (code !== 0) trouble = code === 4 ? qsTr("There is no internet connection. Connect first, then try again.") : qsTr("That did not work. Check your internet connection and try again.")
    }

    // ---- building blocks -----------------------------------------------------
    component Card: Rectangle {
        id: card
        property string icon
        property string heading
        property string text
        property string command
        property string page               // a page of Settings
        signal clicked()
        onClicked: if (page) win.settings(page); else if (command) win.open(command)
        Layout.fillWidth: true; Layout.fillHeight: true
        Layout.preferredWidth: 1; Layout.minimumHeight: 92; Layout.maximumHeight: 104
        radius: 12
        color: area.containsMouse ? Qt.tint(Kirigami.Theme.alternateBackgroundColor, Qt.alpha(Kirigami.Theme.highlightColor, 0.08)) : Kirigami.Theme.alternateBackgroundColor
        border.width: activeFocus ? 2 : 1
        border.color: area.containsMouse || activeFocus ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, 0.10)
        Behavior on color { ColorAnimation { duration: 120 } }
        scale: area.pressed ? 0.985 : 1
        Behavior on scale { NumberAnimation { duration: 100 } }
        activeFocusOnTab: true
        Accessible.role: Accessible.Button
        Accessible.name: heading
        Accessible.description: text
        Accessible.onPressAction: clicked()
        Keys.onReturnPressed: clicked()
        Keys.onSpacePressed: clicked()
        RowLayout {
            anchors { fill: parent; margins: 16 }
            spacing: 14
            Kirigami.Icon { roundToIconSize: false; source: card.icon; Layout.preferredWidth: 46; Layout.preferredHeight: 46 }
            ColumnLayout {
                spacing: 3
                Layout.fillWidth: true
                QQC2.Label { text: card.heading; font { pixelSize: 15; weight: Font.DemiBold } Layout.fillWidth: true; elide: Text.ElideRight }
                QQC2.Label { text: card.text; opacity: 0.72; wrapMode: Text.WordWrap; Layout.fillWidth: true; font.pixelSize: 12 }
            }
        }
        MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: card.clicked() }
    }
    // a picture to choose from, with a ring around the chosen one
    component Choice: Item {
        id: choice
        property string label
        property bool chosen: false
        default property alias picture: frame.data
        signal picked()
        Layout.fillWidth: true; Layout.preferredWidth: 1
        implicitHeight: frame.height + caption.implicitHeight + 6
        property int pictureHeight: 78
        activeFocusOnTab: true
        Accessible.role: Accessible.RadioButton
        Accessible.checkable: true
        Accessible.checked: chosen
        Accessible.name: label
        Accessible.onPressAction: picked()
        Keys.onReturnPressed: picked()
        Keys.onSpacePressed: picked()
        Item { id: frame; width: parent.width; height: choice.pictureHeight }
        Rectangle {
            anchors.fill: frame; radius: 10; color: "transparent"
            border.width: choice.chosen || choice.activeFocus ? 3 : 1
            border.color: choice.chosen || choice.activeFocus || hover.containsMouse ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, 0.18)
        }
        QQC2.Label { id: caption; anchors { top: frame.bottom; topMargin: 5; horizontalCenter: parent.horizontalCenter } text: choice.label; font.pixelSize: 12; opacity: choice.chosen ? 1 : 0.75 }
        MouseArea { id: hover; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: choice.picked() }
    }
    component Heading: QQC2.Label { font { pixelSize: 14; weight: Font.DemiBold } Layout.fillWidth: true; Layout.topMargin: 2 }
    component Key: Rectangle {
        property alias text: cap.text
        implicitWidth: Math.max(30, cap.implicitWidth + 16); implicitHeight: 27; radius: 7
        color: Kirigami.Theme.alternateBackgroundColor
        border.color: Qt.alpha(Kirigami.Theme.textColor, 0.22)
        QQC2.Label { id: cap; anchors.centerIn: parent; font { pixelSize: 12; weight: Font.DemiBold } }
    }
    // a tiny drawing of the desktop, for the light and dark choice
    component MiniDesktop: Item {
        property bool night: false
        anchors.fill: parent
        Image { anchors { fill: parent; margins: 1 } fillMode: Image.PreserveAspectCrop; source: "file:///usr/share/windi/preview/" + (win.wallpaper || "WindiSilk") + (parent.night ? "-dark" : "-light") + ".webp" }
        Rectangle {
            x: parent.width * 0.30; y: parent.height * 0.16; width: parent.width * 0.40; height: parent.height * 0.50; radius: 4
            color: parent.night ? "#1c1e26" : "#f3f4f7"; border.color: "#30808080"
            Column { anchors { fill: parent; margins: 6 } spacing: 4
                Repeater { model: [0.7, 0.9, 0.5]
                    Rectangle { required property var modelData; width: parent.width * modelData; height: 4; radius: 2; color: parent.parent.parent.night ? "#5a6072" : "#c3c8d6" } } }
        }
        Rectangle {
            anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 5 }
            width: parent.width * 0.9; height: 11; radius: 4; color: parent.night ? "#e01c1e26" : "#e0f7f8fc"
            Row { anchors.centerIn: parent; spacing: 4
                Repeater { model: ["#2fb4ff", "#f7b52c", "#3a60f2", "#9a5cff"]; Rectangle { required property var modelData; width: 6; height: 6; radius: 2; color: modelData } } }
        }
    }

    // ---- picture on the left ---------------------------------------------------
    Item {
        id: hero
        anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
        width: 300; clip: true
        Image {
            id: art
            height: parent.height; width: height * 16 / 9
            source: "file:///usr/share/wallpapers/" + (win.wallpaper || "WindiSilk") + "/contents/images_dark/1920x1080.webp"
            sourceSize.height: 900
            asynchronous: true
            x: -(width - hero.width) * (0.12 + 0.84 * win.page / (win.pages.length - 1))
            Behavior on x { NumberAnimation { duration: 900; easing.type: Easing.InOutCubic } }
        }
        Rectangle { anchors.fill: parent; gradient: Gradient { GradientStop { position: 0; color: "#30050814" } GradientStop { position: 1; color: "#b0050814" } } }
        Kirigami.Icon { roundToIconSize: false; id: mark; source: "windi-logo"; width: 72; height: 72; anchors { left: parent.left; top: parent.top; margins: 32 } }
        Column {
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 32 }
            spacing: 12
            Text { width: parent.width; text: win.pages[win.page].heading; color: "white"; font { family: "Inter"; pixelSize: 32; weight: Font.Bold } wrapMode: Text.WordWrap; lineHeight: 1.05 }
            Text { width: parent.width; text: win.pages[win.page].text; color: "#d5dcf0"; font { family: "Inter"; pixelSize: 14 } wrapMode: Text.WordWrap; lineHeight: 1.25 }
        }
    }

    // ---- pages -------------------------------------------------------------------
    StackLayout {
        id: stack
        anchors { left: hero.right; right: parent.right; top: parent.top; bottom: bar.top; margins: 28; bottomMargin: 12 }
        currentIndex: win.page
        onCurrentIndexChanged: fade.restart()
        NumberAnimation { id: fade; target: stack; property: "opacity"; from: 0; to: 1; duration: 260 }

        // 1: hello
        ColumnLayout {
            spacing: 14
            Kirigami.InlineMessage {
                Layout.fillWidth: true
                visible: win.stick !== ""
                type: win.stick === "good" ? Kirigami.MessageType.Positive : win.stick === "bad" ? Kirigami.MessageType.Error : Kirigami.MessageType.Information
                text: win.stick === "good" ? qsTr("No errors found. This USB stick is safe to install from.")
                    : win.stick === "bad" ? qsTr("This USB stick has errors. Write it again, or use another one, before you install.")
                    : qsTr("Checking this USB stick for errors. The result will show here.")
            }
            Card {
                visible: win.live
                icon: "windi-install"; heading: qsTr("Install Windi")
                text: qsTr("Put Windi on this computer, next to Windows or instead of it. The installer asks before it changes anything. Back up your files first.")
                onClicked: { win.open("windi-install"); win.showMinimized() }
            }
            Card { icon: "preferences-desktop-theme-global"; heading: qsTr("Choose your look"); text: qsTr("Light or dark, your colour, your wallpaper, taskbar icons in the middle or on the left."); onClicked: win.page = 1 }
            Card { icon: "plasmadiscover"; heading: qsTr("Add your apps"); text: qsTr("Chrome, Spotify, Discord, Steam and more, with one click each."); onClicked: win.page = 2 }
            Card { visible: !win.live; icon: "windi-widgets"; heading: qsTr("Open your widgets"); text: qsTr("The weather in your city, your photos, notes and how busy this PC is. Also with Win+W."); onClicked: shell.run("/usr/lib/windi/taskbar widgets") }
            Card { icon: "preferences-desktop-keyboard"; heading: qsTr("Learn the shortcuts"); text: qsTr("Win+Z, Win+A, Win+Shift+S and the rest."); onClicked: win.page = 4 }
            Item { Layout.fillHeight: true }
        }

        // 2: look
        ColumnLayout {
            spacing: 9
            Heading { text: qsTr("Light or dark") }
            RowLayout {
                spacing: 14
                Choice { label: qsTr("Light"); pictureHeight: 112; chosen: !win.dark && !win.auto; onPicked: win.look("light"); MiniDesktop { night: false } }
                Choice { label: qsTr("Dark"); pictureHeight: 112; chosen: win.dark && !win.auto; onPicked: win.look("dark"); MiniDesktop { night: true } }
                Choice {      // half day, half night
                    label: qsTr("Automatic"); pictureHeight: 112; chosen: win.auto; onPicked: win.look("auto")
                    MiniDesktop { night: false }
                    Item { width: parent.width / 2; height: parent.height; anchors.right: parent.right; clip: true; MiniDesktop { anchors.fill: undefined; x: -parent.width; width: parent.width * 2; height: parent.height; night: true } }
                }
            }
            Heading { text: qsTr("Wallpaper") }
            RowLayout {
                spacing: 10
                Repeater {
                    model: [["WindiSilk", qsTr("Silk")], ["WindiEmber", qsTr("Ember")], ["WindiLagoon", qsTr("Lagoon")], ["WindiBlossom", qsTr("Blossom")], ["WindiGraphite", qsTr("Graphite")], ["WindiAurora", qsTr("Aurora")]]
                    Choice {
                        id: wp
                        required property var modelData
                        label: modelData[1]; chosen: win.wallpaper === modelData[0]; pictureHeight: 58
                        onPicked: { win.wallpaper = modelData[0]; shell.run("/usr/lib/windi/wallpaper " + modelData[0]) }
                        Image { anchors { fill: parent; margins: 1 } fillMode: Image.PreserveAspectCrop; source: "file:///usr/share/windi/preview/" + wp.modelData[0] + (win.dark ? "-dark" : "-light") + ".webp" }
                    }
                }
            }
            Heading { text: qsTr("Accent colour") }
            RowLayout {
                spacing: 12
                Repeater {
                    model: ["#3a60f2", "#0a84c6", "#0f8f8a", "#2d8a43", "#b86200", "#d13b45", "#cf3d8c", "#8a4bf0", "wallpaper"]
                    Rectangle {
                        id: dot
                        required property string modelData
                        required property int index
                        readonly property bool chosen: win.accent === modelData || (win.accent === "" && index === 0)
                        readonly property bool follows: modelData === "wallpaper"        // a colour that suits the wallpaper
                        width: 32; height: 32; radius: 16; color: follows ? "transparent" : modelData
                        Rectangle {
                            visible: dot.follows; anchors.fill: parent; radius: 16; rotation: 45
                            gradient: Gradient { GradientStop { position: 0; color: "#ffb03a" } GradientStop { position: 0.35; color: "#ee4f9e" } GradientStop { position: 0.7; color: "#6a45f0" } GradientStop { position: 1; color: "#22b8e6" } }
                        }
                        border.width: activeFocus ? 2 : 0; border.color: Kirigami.Theme.textColor
                        scale: dotArea.containsMouse ? 1.12 : 1
                        Behavior on scale { NumberAnimation { duration: 100 } }
                        activeFocusOnTab: true
                        function pick() { win.accent = modelData; shell.run("/usr/lib/windi/accent " + (index === 0 ? "default" : "'" + modelData + "'")) }
                        Accessible.role: Accessible.RadioButton
                        Accessible.checked: chosen
                        Accessible.name: [qsTr("Windi blue"), qsTr("Sky"), qsTr("Teal"), qsTr("Green"), qsTr("Amber"), qsTr("Red"), qsTr("Pink"), qsTr("Violet"), qsTr("From the wallpaper")][index]
                        Accessible.onPressAction: pick()
                        Keys.onSpacePressed: pick()
                        Keys.onReturnPressed: pick()
                        Text { anchors.centerIn: parent; visible: dot.chosen; text: "✓"; color: "white"; font { pixelSize: 15; bold: true } }
                        MouseArea { id: dotArea; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: dot.pick() }
                    }
                }
                QQC2.Label { visible: win.accent === "wallpaper"; text: qsTr("From the wallpaper"); opacity: 0.72; font.pixelSize: 12 }
                Item { Layout.fillWidth: true }
            }
            Heading { text: qsTr("Taskbar icons") }
            RowLayout {
                spacing: 8
                QQC2.RadioButton { text: qsTr("In the middle"); checked: win.taskbar === "center"; onClicked: { win.taskbar = "center"; shell.run("/usr/lib/windi/taskbar center") } }
                QQC2.RadioButton { text: qsTr("On the left"); checked: win.taskbar === "left"; onClicked: { win.taskbar = "left"; shell.run("/usr/lib/windi/taskbar left") } }
            }
            Item { Layout.fillHeight: true }
        }

        // 3: apps
        ColumnLayout {
            spacing: 12
            GridLayout {
                columns: 3; columnSpacing: 12; rowSpacing: 12
                Repeater {
                    model: [["com.google.Chrome", "Chrome", "chrome", qsTr("Web browser")], ["com.spotify.Client", "Spotify", "spotify", qsTr("Music")], ["com.discordapp.Discord", "Discord", "discord", qsTr("Chat")],
                            ["com.valvesoftware.Steam", "Steam", "steam", qsTr("Games")], ["org.libreoffice.LibreOffice", "LibreOffice", "office", qsTr("Documents")], ["org.videolan.VLC", "VLC", "vlc", qsTr("Any video")],
                            ["us.zoom.Zoom", "Zoom", "zoom", qsTr("Video calls")], ["org.telegram.desktop", "Telegram", "telegram", qsTr("Messages")], ["org.mozilla.thunderbird", "Thunderbird", "mail", qsTr("Email")],
                            ["org.gimp.GIMP", "GIMP", "gimp", qsTr("Edit pictures")], ["com.obsproject.Studio", "OBS Studio", "obs", qsTr("Record video")], ["com.visualstudio.code", "VS Code", "code", qsTr("Write code")]]
                    Rectangle {
                        id: app
                        required property var modelData
                        readonly property string state: win.apps[modelData[0]] ?? ""
                        Layout.fillWidth: true; Layout.preferredWidth: 1; implicitHeight: 92; radius: 12
                        color: appArea.containsMouse ? Qt.tint(Kirigami.Theme.alternateBackgroundColor, Qt.alpha(Kirigami.Theme.highlightColor, 0.08)) : Kirigami.Theme.alternateBackgroundColor
                        border { width: activeFocus ? 2 : 1; color: appArea.containsMouse || activeFocus ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, 0.10) }
                        opacity: win.live ? 0.75 : 1
                        activeFocusOnTab: true
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Get %1").arg(modelData[1])
                        Accessible.description: info.text
                        Accessible.onPressAction: win.get(modelData[0])
                        Keys.onReturnPressed: win.get(modelData[0])
                        Keys.onSpacePressed: win.get(modelData[0])
                        RowLayout {
                            anchors { fill: parent; margins: 12 }
                            spacing: 12
                            Kirigami.Icon { roundToIconSize: false; source: "get-" + app.modelData[2]; Layout.preferredWidth: 44; Layout.preferredHeight: 44 }
                            ColumnLayout {
                                spacing: 2
                                Layout.fillWidth: true
                                QQC2.Label { text: app.modelData[1]; font { pixelSize: 14; weight: Font.DemiBold } elide: Text.ElideRight; Layout.fillWidth: true }
                                QQC2.Label {
                                    id: info
                                    text: app.state === "busy" ? qsTr("Installing…") : app.state === "done" ? qsTr("Installed") : app.state === "failed" ? qsTr("Try again") : app.modelData[3]
                                    font.pixelSize: 12; opacity: 0.72; elide: Text.ElideRight; Layout.fillWidth: true
                                }
                            }
                            QQC2.BusyIndicator { visible: app.state === "busy"; running: visible; Layout.preferredWidth: 24; Layout.preferredHeight: 24 }
                            Kirigami.Icon { roundToIconSize: false; visible: app.state === "done"; source: "checkmark-symbolic"; isMask: true; color: Kirigami.Theme.positiveTextColor; Layout.preferredWidth: 22; Layout.preferredHeight: 22 }
                            Kirigami.Icon { roundToIconSize: false; visible: !win.live && (app.state === "" || app.state === "failed"); source: "download-symbolic"; isMask: true; color: Kirigami.Theme.textColor; opacity: appArea.containsMouse ? 1 : 0.45; Layout.preferredWidth: 20; Layout.preferredHeight: 20 }
                        }
                        MouseArea { id: appArea; anchors.fill: parent; hoverEnabled: true; enabled: !win.live; cursorShape: Qt.PointingHandCursor; onClicked: win.get(app.modelData[0]) }
                    }
                }
            }
            RowLayout {
                spacing: 10
                QQC2.Label { visible: win.trouble.length === 0 && Object.values(win.apps).indexOf("busy") >= 0; text: qsTr("You can close this window. Your apps will show up in the Start menu."); opacity: 0.72; font.pixelSize: 12 }
                QQC2.Label { text: win.trouble; visible: text.length > 0; wrapMode: Text.WordWrap; Layout.fillWidth: true; font.pixelSize: 12 }
                Item { visible: win.trouble.length === 0; Layout.fillWidth: true }
                QQC2.Button { text: qsTr("Open the App Store"); icon.name: "plasmadiscover"; onClicked: win.open("plasma-discover") }
            }
            Item { Layout.fillHeight: true }
        }

        // 4: set up
        GridLayout {
            columns: 2; columnSpacing: 14; rowSpacing: 14
            Card { icon: "preferences-system-users"; heading: qsTr("Your account"); text: qsTr("Pick a profile picture, change your password, add people."); page: "kcm_users" }
            Card { icon: "windi-exe"; heading: qsTr("Windows programs"); text: qsTr("Set up support for .exe and .msi files. Many programs work, some don't."); command: "windi-run-exe" }
            Card { icon: "windi-phone"; heading: qsTr("Link your phone"); text: qsTr("Notifications, files and clipboard between your phone and this PC."); command: "kdeconnect-app" }
            Card { icon: "preferences-system-bluetooth"; heading: qsTr("Bluetooth"); text: qsTr("Headphones, mice, keyboards and game controllers."); page: "kcm_bluetooth" }
            Card { visible: win.nvidia; icon: "preferences-desktop-display"; heading: qsTr("NVIDIA graphics"); text: qsTr("This PC has an NVIDIA card. Its own driver makes games much faster."); command: "/usr/lib/windi/nvidia setup" }
            Card { icon: "printer"; heading: qsTr("Printers"); text: qsTr("Printers on your network are found by themselves. Add others here."); page: "kcm_printer_manager" }
            Card { icon: "preferences-system"; heading: qsTr("Settings"); text: qsTr("Screen, sound, Wi-Fi, taskbar, users and everything else."); page: "kcm_landingpage" }
            Item { Layout.fillHeight: true; Layout.columnSpan: 2 }
        }

        // 5: shortcuts
        ColumnLayout {
            spacing: 0
            Repeater {
                model: [
                    [["Win"], qsTr("Start menu. Just start typing to search")], [["Win", "A"], qsTr("Quick Settings: Wi-Fi, sound, dark mode")],
                    [["Win", "E"], qsTr("Files")], [["Win", "I"], qsTr("Settings")],
                    [["Win", "W"], qsTr("Widgets: weather, photos and notes")], [["Win", "Z"], qsTr("Snap Layouts: give every window its place")],
                    [["Win", "V"], qsTr("Clipboard history")], [["Win", "Shift", "S"], qsTr("Screenshot of a part of the screen")],
                    [["Win", "← ↑ → ↓"], qsTr("Snap a window to a side, make it full size, put it away")], [["Win", "Tab"], qsTr("Task View: all windows and desktops")],
                    [["Win", "L"], qsTr("Lock the computer")], [["Ctrl", "Shift", "Esc"], qsTr("Task Manager")]
                ]
                RowLayout {
                    id: line
                    required property var modelData
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.maximumHeight: 48
                    spacing: 6
                    Row {
                        Layout.preferredWidth: 190
                        spacing: 5
                        Repeater { model: line.modelData[0]; Key { required property string modelData; text: modelData } }
                    }
                    QQC2.Label { text: line.modelData[1]; Layout.fillWidth: true; elide: Text.ElideRight; font.pixelSize: 13 }
                }
            }
            Item { Layout.fillHeight: true }
        }
    }

    // ---- bottom bar ------------------------------------------------------------------
    RowLayout {
        id: bar
        anchors { left: hero.right; right: parent.right; bottom: parent.bottom; leftMargin: 28; rightMargin: 28; bottomMargin: 20 }
        spacing: 8
        QQC2.CheckBox {
            visible: !win.live && win.page === win.pages.length - 1
            text: qsTr("Show this window at sign-in")
            checked: win.everyTime
            onToggled: { win.everyTime = checked; shell.run((checked ? "touch " : "rm -f ") + win.everyTimeFile) }
        }
        Repeater {
            model: win.pages.length
            Rectangle {
                required property int index
                visible: win.live || win.page < win.pages.length - 1
                implicitWidth: win.page === index ? 22 : 8; implicitHeight: 8; radius: 4
                color: win.page === index ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, 0.22)
                Behavior on implicitWidth { NumberAnimation { duration: 160 } }
                MouseArea { anchors { fill: parent; margins: -6 } onClicked: win.page = parent.index }
            }
        }
        Item { Layout.fillWidth: true }
        QQC2.Button { visible: win.page > 0; text: qsTr("Back"); onClicked: win.page-- }
        QQC2.Button {
            highlighted: true
            text: win.page < win.pages.length - 1 ? qsTr("Next") : win.live ? qsTr("Start exploring") : qsTr("Done")
            onClicked: if (win.page < win.pages.length - 1) win.page++; else Qt.quit()
        }
    }
}
