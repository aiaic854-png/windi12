/* Windi lock screen, made to match the sign-in screen. SPDX-License-Identifier: GPL-3.0-or-later

   Plasma's own LockScreen.qml loads this file (see the "lock screen" step in customize.sh).
   "root", "authenticator", "wallpaper" and the kscreenlocker_... names come from there. */
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import org.kde.plasma.private.keyboardindicator as KeyboardIndicator
import org.kde.plasma.private.mpris as Mpris
import org.kde.plasma.private.battery
import org.kde.plasma.private.batterymonitor
import org.kde.plasma.private.sessions
import org.kde.plasma.workspace.components as PW

FocusScope {
    id: ui
    readonly property real unit: Math.max(0.72, Math.min(1.25, height / 1080))
    readonly property string person: kscreenlocker_userName
    property bool awake: false             // true while the password box is on screen
    property bool noPassword: false        // the account has none: a button is enough
    property string message: ""
    // after a wrong password the system takes a moment before it listens again. Typing goes on
    // meanwhile, and Enter is kept until then.
    property bool early: false
    readonly property bool busy: early || (authenticator.busy ?? false)

    function wake() { if (!awake) { awake = true; authenticator.startAuthenticating(); listening.restart() } idle.restart() }
    function rest() { awake = false; early = false; message = ""; root.clearPassword() }
    function unlock() { if (noPassword) Qt.quit(); else if (again.running || listening.running) { early = true; idle.restart() } else { early = false; idle.restart(); authenticator.respond(password.text) } }

    Timer { id: idle; interval: 20000; running: ui.awake; onTriggered: if (password.text.length === 0) ui.rest(); else restart() }
    Timer { id: again; interval: 2500; onTriggered: { authenticator.startAuthenticating(); listening.restart() } }
    Timer { id: listening; interval: 400; onTriggered: if (ui.early) ui.unlock() }
    Timer { id: forget; interval: 6000; onTriggered: ui.message = "" }

    Connections {
        target: authenticator
        function onFailed(kind) {
            if (kind !== 0) return         // a fingerprint or card that didn't match
            ui.message = qsTr("The password is incorrect. Try again.")
            ui.early = false; root.clearPassword()
            again.restart(); forget.restart(); shake.start()
        }
        function onSucceeded() { if (authenticator.hadPrompt) Qt.quit(); else { ui.noPassword = true; ui.awake = true } }
        function onInfoMessageChanged() { if (authenticator.infoMessage) { ui.message = authenticator.infoMessage; forget.restart() } }
        function onErrorMessageChanged() { if (authenticator.errorMessage) { ui.message = authenticator.errorMessage; forget.restart() } }
        function onPromptForSecretChanged() { password.forceActiveFocus() }
    }
    Connections {
        target: root
        function onClearPassword() { password.text = ""; password.text = Qt.binding(() => PasswordSync.password); reveal.on = false; password.forceActiveFocus() }
    }
    SessionManagement { id: session; onAboutToSuspend: ui.rest() }
    KeyboardIndicator.KeyState { id: caps; key: Qt.Key_CapsLock }
    BatteryControlModel { id: battery }
    Mpris.Mpris2Model { id: players }

    // ---- picture: sharp at first, soft behind the password box
    MultiEffect {
        anchors.fill: parent
        source: wallpaper
        autoPaddingEnabled: false
        blurEnabled: true; blurMax: 64; blur: ui.awake ? 1 : 0
        opacity: ui.awake ? 1 : 0
        Behavior on blur { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
        Behavior on opacity { NumberAnimation { duration: 200 } }
    }
    Rectangle {
        anchors.fill: parent
        gradient: Gradient { GradientStop { position: 0; color: "#4d050814" } GradientStop { position: 0.45; color: "#1a050814" } GradientStop { position: 1; color: "#59050814" } }
        Rectangle { anchors.fill: parent; color: "#050814"; opacity: ui.awake ? 0.34 : 0; Behavior on opacity { NumberAnimation { duration: 220 } } }
    }
    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        property point start: Qt.point(-1, -1)
        cursorShape: ui.awake ? Qt.ArrowCursor : Qt.BlankCursor
        onPressed: { ui.wake(); password.forceActiveFocus() }
        onPositionChanged: mouse => {      // a nudge of the table shouldn't wake it
            if (start.x < 0) start = Qt.point(mouse.x, mouse.y)
            else if (Math.abs(mouse.x - start.x) + Math.abs(mouse.y - start.y) > 24) { start = Qt.point(mouse.x, mouse.y); ui.wake() }
        }
    }
    Keys.onPressed: event => {
        if (event.key === Qt.Key_Escape) { ui.rest(); event.accepted = true }
        else {
            const asleep = !ui.awake
            ui.wake(); event.accepted = false
            // people type their password at the sleeping screen: keep the first letter as well
            if (asleep && !ui.noPassword) {
                password.forceActiveFocus()
                if (event.text.length === 1 && event.text > " " && event.text !== "\x7f") { password.insert(password.length, event.text); event.accepted = true }
            }
        }
    }

    // ---- clock
    Column {
        id: clock
        property date now: new Date()
        anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: ui.height * (ui.awake ? 0.09 : 0.14) }
        Behavior on anchors.topMargin { NumberAnimation { duration: 280; easing.type: Easing.OutCubic } }
        spacing: 2
        Timer { interval: 1000; running: true; repeat: true; triggeredOnStart: true; onTriggered: clock.now = new Date() }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: Qt.formatTime(clock.now, Qt.locale().timeFormat(Locale.ShortFormat))
            color: "white"; font { family: "Inter"; pixelSize: (ui.awake ? 104 : 128) * ui.unit; weight: Font.DemiBold; letterSpacing: -2 }
            Behavior on font.pixelSize { NumberAnimation { duration: 280; easing.type: Easing.OutCubic } }
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: clock.now.toLocaleDateString(Qt.locale(), Locale.LongFormat)
            color: "#e6ffffff"; font { family: "Inter"; pixelSize: 22 * ui.unit; weight: Font.Medium }
        }
    }

    // ---- who and password
    Column {
        id: form
        anchors { horizontalCenter: parent.horizontalCenter; verticalCenter: parent.verticalCenter; verticalCenterOffset: ui.height * 0.13 + (ui.awake ? 0 : 30) }
        Behavior on anchors.verticalCenterOffset { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
        spacing: 16 * ui.unit
        opacity: ui.awake ? 1 : 0
        enabled: ui.awake
        Behavior on opacity { NumberAnimation { duration: 180 } }
        Rectangle {
            id: avatar
            width: 132 * ui.unit; height: width; radius: width / 2
            anchors.horizontalCenter: parent.horizontalCenter
            gradient: Gradient { orientation: Gradient.Horizontal; GradientStop { position: 0; color: "#22b8e6" } GradientStop { position: 0.55; color: "#3a60f2" } GradientStop { position: 1; color: "#9a5cff" } }
            Image {
                id: face
                anchors { fill: parent; margins: 3 }
                source: kscreenlocker_userImage !== "" ? "file://" + kscreenlocker_userImage.split("/").map(encodeURIComponent).join("/") : ""
                sourceSize: Qt.size(264, 264)
                fillMode: Image.PreserveAspectCrop; visible: false
            }
            Item { id: maskShape; anchors.fill: face; layer.enabled: true; visible: false; Rectangle { anchors.fill: parent; radius: width / 2 } }
            MultiEffect { anchors.fill: face; source: face; maskEnabled: true; maskSource: maskShape; visible: face.status === Image.Ready }
            Text { visible: face.status !== Image.Ready; anchors.centerIn: parent; text: ui.person.charAt(0).toUpperCase(); color: "white"; font { family: "Inter"; pixelSize: 56 * ui.unit; weight: Font.DemiBold } }
        }
        Text { anchors.horizontalCenter: parent.horizontalCenter; text: ui.person; color: "white"; font { family: "Inter"; pixelSize: 26 * ui.unit; weight: Font.DemiBold } }
        Rectangle {
            id: box
            width: ui.noPassword ? 160 : 320; height: 44; radius: 22
            anchors.horizontalCenter: parent.horizontalCenter
            color: ui.noPassword ? "#3a60f2" : password.activeFocus ? "#33ffffff" : "#22ffffff"
            border { width: ui.noPassword ? 0 : password.activeFocus ? 2 : 1; color: password.activeFocus ? "#ccffffff" : "#55ffffff" }
            Text { visible: ui.noPassword; anchors.centerIn: parent; text: qsTr("Unlock"); color: "white"; font { family: "Inter"; pixelSize: 15; weight: Font.DemiBold } }
            MouseArea { visible: ui.noPassword; anchors.fill: parent; onClicked: ui.unlock() }
            TextField {
                id: password
                visible: !ui.noPassword
                anchors { fill: parent; rightMargin: 84 }
                background: null; color: "white"; leftPadding: 20
                verticalAlignment: TextInput.AlignVCenter
                echoMode: reveal.on ? TextInput.Normal : TextInput.Password; passwordCharacter: "●"
                placeholderText: qsTr("Password"); placeholderTextColor: "#b3ffffff"
                font { family: "Inter"; pixelSize: 15 }
                text: PasswordSync.password
                focus: true
                cursorVisible: ui.awake && activeFocus
                onAccepted: if (ui.awake) ui.unlock()
                onTextEdited: { ui.message = ""; idle.restart() }
            }
            Binding { target: PasswordSync; property: "password"; value: password.text }
            component Round: Rectangle {
                id: round
                property string glyph
                property string hint
                signal clicked()
                width: 34; height: 34; radius: 17
                anchors.verticalCenter: parent.verticalCenter
                color: roundArea.containsMouse ? "#33ffffff" : "transparent"
                Accessible.role: Accessible.Button
                Accessible.name: hint
                Accessible.onPressAction: clicked()
                Text { anchors.centerIn: parent; text: round.glyph; color: "white"; font { family: "Inter"; pixelSize: 17; weight: Font.DemiBold } }
                MouseArea { id: roundArea; anchors.fill: parent; hoverEnabled: true; onClicked: round.clicked() }
            }
            Round {
                id: reveal
                property bool on: false
                visible: !ui.noPassword && password.text.length > 0
                anchors { right: go.left; rightMargin: 2 }
                hint: qsTr("Show the password")
                onClicked: { on = !on; password.forceActiveFocus() }
                Canvas {
                    anchors.centerIn: parent; width: 20; height: 20
                    property bool open: reveal.on
                    onOpenChanged: requestPaint()
                    onPaint: {
                        const c = getContext("2d"); c.reset(); c.strokeStyle = "white"; c.lineWidth = 1.6; c.lineCap = "round"
                        c.beginPath(); c.moveTo(1.5, 10); c.quadraticCurveTo(10, 0.5, 18.5, 10); c.quadraticCurveTo(10, 19.5, 1.5, 10); c.stroke()
                        c.beginPath(); c.arc(10, 10, 2.8, 0, Math.PI * 2); c.stroke()
                        if (!open) { c.beginPath(); c.moveTo(3.5, 17); c.lineTo(16.5, 3); c.stroke() }
                    }
                }
            }
            Round {
                id: go
                visible: !ui.noPassword
                anchors { right: parent.right; rightMargin: 5 }
                glyph: ui.busy ? "" : "→"; hint: qsTr("Unlock")
                color: "#3a60f2"
                onClicked: ui.unlock()
                Rectangle {
                    visible: ui.busy; anchors.centerIn: parent; width: 18; height: 18; radius: 9; color: "transparent"; border { width: 2; color: "#66ffffff" }
                    Rectangle { width: 5; height: 5; radius: 2.5; color: "white"; anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: -1.5 } }
                    RotationAnimator on rotation { from: 0; to: 360; duration: 900; loops: Animation.Infinite; running: ui.busy }
                }
            }
            SequentialAnimation {
                id: shake
                NumberAnimation { target: box; property: "anchors.horizontalCenterOffset"; to: 10; duration: 50 }
                NumberAnimation { target: box; property: "anchors.horizontalCenterOffset"; to: -10; duration: 90 }
                NumberAnimation { target: box; property: "anchors.horizontalCenterOffset"; to: 0; duration: 50 }
            }
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: ui.message || (caps.locked ? qsTr("Caps Lock is on") : " ")
            color: "white"; font { family: "Inter"; pixelSize: 14 }
        }
    }

    // ---- what is playing
    Rectangle {
        id: media
        readonly property var player: players.currentPlayer
        visible: !ui.awake && (player?.track ?? "").length > 0
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 72 }
        width: 380; height: 68; radius: 18; color: "#40101528"; border { width: 1; color: "#26ffffff" }
        Column {
            anchors { left: parent.left; leftMargin: 18; right: keys.left; rightMargin: 10; verticalCenter: parent.verticalCenter }
            Text { width: parent.width; text: media.player?.track ?? ""; textFormat: Text.PlainText; elide: Text.ElideRight; color: "white"; font { family: "Inter"; pixelSize: 14; weight: Font.DemiBold } }
            Text { width: parent.width; text: media.player?.artist || media.player?.identity || ""; textFormat: Text.PlainText; elide: Text.ElideRight; color: "#bfffffff"; font { family: "Inter"; pixelSize: 12 } }
        }
        Row {
            id: keys
            anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
            component MediaKey: Rectangle {
                id: mediaKey
                property string kind
                signal clicked()
                width: 38; height: 38; radius: 19; color: keyArea.containsMouse ? "#33ffffff" : "transparent"
                onKindChanged: drawing.requestPaint()
                Canvas {
                    id: drawing
                    anchors.centerIn: parent; width: 16; height: 16
                    onPaint: {
                        const c = getContext("2d"); c.reset(); c.fillStyle = "white"
                        const tri = (x, d) => { c.beginPath(); c.moveTo(x, 1); c.lineTo(x + 11 * d, 8); c.lineTo(x, 15); c.closePath(); c.fill() }
                        if (mediaKey.kind === "pause") { c.fillRect(2, 1, 4, 14); c.fillRect(10, 1, 4, 14) } else if (mediaKey.kind === "play") tri(3, 1)
                        else if (mediaKey.kind === "next") { tri(1, 1); c.fillRect(12, 1, 2.6, 14) } else { tri(15, -1); c.fillRect(1.4, 1, 2.6, 14) }
                    }
                }
                MouseArea { id: keyArea; anchors.fill: parent; hoverEnabled: true; onClicked: mediaKey.clicked() }
            }
            MediaKey { kind: "previous"; visible: media.player?.canGoPrevious ?? false; onClicked: media.player.Previous() }
            MediaKey { kind: media.player?.playbackStatus === Mpris.PlaybackStatus.Playing ? "pause" : "play"; onClicked: media.player.PlayPause() }
            MediaKey { kind: "next"; visible: media.player?.canGoNext ?? false; onClicked: media.player.Next() }
        }
    }
    Text {
        visible: !ui.awake && !media.visible
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 40 }
        text: qsTr("Press any key to unlock"); color: "#b3ffffff"; font { family: "Inter"; pixelSize: 14 }
    }

    // ---- corners
    Text {
        visible: battery.hasInternalBatteries
        anchors { right: parent.right; top: parent.top; margins: 28 }
        text: battery.pluggedIn ? qsTr("%1% · plugged in").arg(battery.percent) : qsTr("%1% battery").arg(battery.percent)
        color: "white"; font { family: "Inter"; pixelSize: 14; weight: Font.Medium }
    }
    component Corner: Rectangle {
        id: corner
        property alias label: caption.text
        signal clicked()
        width: caption.implicitWidth + 28; height: 40; radius: 12
        color: hover.containsMouse || activeFocus ? "#33ffffff" : "transparent"
        activeFocusOnTab: true
        Keys.onReturnPressed: clicked()
        Keys.onSpacePressed: clicked()
        Accessible.role: Accessible.Button
        Accessible.name: label
        Accessible.onPressAction: clicked()
        Text { id: caption; anchors.centerIn: parent; color: "white"; font { family: "Inter"; pixelSize: 14; weight: Font.Medium } }
        MouseArea { id: hover; anchors.fill: parent; hoverEnabled: true; onClicked: corner.clicked() }
    }
    Row {
        anchors { right: parent.right; bottom: parent.bottom; margins: 28 }
        spacing: 4
        opacity: form.opacity; visible: opacity > 0
        PW.KeyboardLayoutSwitcher { id: layouts; width: 0; height: 0; acceptedButtons: Qt.NoButton }
        Corner { visible: layouts.hasMultipleKeyboardLayouts; label: (layouts.layoutNames.shortName ?? "").toUpperCase(); onClicked: layouts.keyboardLayout.switchToNextLayout() }
        Corner { visible: session.canSwitchUser; label: qsTr("Switch user"); onClicked: session.switchUser() }
        Corner { visible: root.suspendToRamSupported; label: qsTr("Sleep"); onClicked: root.suspendToRam() }
    }

    Component.onCompleted: password.forceActiveFocus()
}
