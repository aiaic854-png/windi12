/* Windi sign-in screen. SPDX-License-Identifier: GPL-3.0-or-later */
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects

Rectangle {
    id: root
    width: 1920; height: 1080
    color: "#050814"
    property int sessionIndex: Math.max(0, sessionModel.lastIndex)
    readonly property string currentUser: users.currentItem ? users.currentItem.login : userModel.lastUser
    readonly property string currentName: users.currentItem ? users.currentItem.name : userModel.lastUser
    property string message: ""
    property bool busy: false
    property bool typed: false             // was there a password in the last try?
    // Nobody has chosen a scale for the screen yet, so everything grows with it: on a 4K laptop the
    // password box would be 3 cm wide otherwise. What you click or read up close never gets smaller than 1:1.
    readonly property real unit: Math.max(0.72, Math.min(3, height / 1080, width / 1280))
    readonly property real near: Math.max(1, unit)

    function signIn() {
        if (busy) return
        message = ""; busy = true; typed = password.text.length > 0
        sddm.login(currentUser, password.text, sessionIndex)
    }

    function choose(person) { users.currentIndex = person; message = ""; password.text = ""; password.forceActiveFocus() }

    Connections {
        target: sddm
        function onLoginFailed() {
            root.busy = false
            // SDDM can say this twice for one try, and by then the box is empty
            root.message = root.typed ? qsTr("The password is incorrect. Try again.") : qsTr("Type your password.")
            password.text = ""; password.forceActiveFocus(); shake.start()
        }
        function onLoginSucceeded() { root.busy = true }
    }

    Image { id: picture; anchors.fill: parent; source: config.background; fillMode: Image.PreserveAspectCrop; sourceSize.width: Math.min(root.width, 1920) }
    Rectangle {
        anchors.fill: parent
        gradient: Gradient { GradientStop { position: 0; color: "#66050814" } GradientStop { position: 0.5; color: "#40050814" } GradientStop { position: 1; color: "#99050814" } }
    }

    // ---- clock ---------------------------------------------------------------
    Column {
        id: clock
        property date now: new Date()
        anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: root.height * 0.09 }
        spacing: 2
        Timer { interval: 1000; running: true; repeat: true; onTriggered: clock.now = new Date() }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: Qt.formatTime(clock.now, Qt.locale().timeFormat(Locale.ShortFormat))
            color: "white"; font { family: "Inter"; pixelSize: 104 * root.unit; weight: Font.DemiBold; letterSpacing: -2 }
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: clock.now.toLocaleDateString(Qt.locale(), Locale.LongFormat)
            color: "#e6ffffff"; font { family: "Inter"; pixelSize: 22 * root.unit; weight: Font.Medium }
        }
    }

    // ---- who and password --------------------------------------------------------
    Column {
        id: form
        anchors { horizontalCenter: parent.horizontalCenter; verticalCenter: parent.verticalCenter; verticalCenterOffset: root.height * 0.13 }
        spacing: 16 * root.unit
        Rectangle {
            id: avatar
            width: 132 * root.unit; height: width; radius: width / 2
            anchors.horizontalCenter: parent.horizontalCenter
            gradient: Gradient { orientation: Gradient.Horizontal; GradientStop { position: 0; color: "#22b8e6" } GradientStop { position: 0.55; color: "#3a60f2" } GradientStop { position: 1; color: "#9a5cff" } }
            // the stand-in picture that comes with SDDM is not the user's photo
            readonly property bool photo: face.status === Image.Ready && String(face.source).indexOf("/sddm/faces/") < 0
            Image {
                id: face
                anchors { fill: parent; margins: 3 }
                source: users.currentItem ? users.currentItem.face : ""
                sourceSize: Qt.size(264, 264)
                fillMode: Image.PreserveAspectCrop; visible: false
            }
            Item { id: maskShape; anchors.fill: face; layer.enabled: true; visible: false; Rectangle { anchors.fill: parent; radius: width / 2 } }
            MultiEffect { anchors.fill: face; source: face; maskEnabled: true; maskSource: maskShape; visible: avatar.photo }
            Text {
                visible: !avatar.photo; anchors.centerIn: parent
                text: root.currentName.charAt(0).toUpperCase()
                color: "white"; font { family: "Inter"; pixelSize: 56 * root.unit; weight: Font.DemiBold }
            }
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: root.currentName
            color: "white"; font { family: "Inter"; pixelSize: 26 * root.unit; weight: Font.DemiBold }
        }
        Rectangle {
            id: box
            width: 320 * root.near; height: 44 * root.near; radius: height / 2
            anchors.horizontalCenter: parent.horizontalCenter
            color: password.activeFocus ? "#33ffffff" : "#22ffffff"
            border { width: password.activeFocus ? 2 : 1; color: password.activeFocus ? "#ccffffff" : "#55ffffff" }
            TextField {
                id: password
                anchors { fill: parent; rightMargin: 84 * root.near }
                background: null; color: "white"; leftPadding: 20 * root.near
                verticalAlignment: TextInput.AlignVCenter
                echoMode: reveal.on ? TextInput.Normal : TextInput.Password; passwordCharacter: "●"
                placeholderText: qsTr("Password"); placeholderTextColor: "#b3ffffff"
                font { family: "Inter"; pixelSize: 15 * root.near }
                enabled: !root.busy
                focus: true
                onAccepted: root.signIn()
                onTextEdited: root.message = ""
                // several accounts: the arrow keys go from one to the next
                Keys.onUpPressed: if (users.currentIndex > 0) root.choose(users.currentIndex - 1)
                Keys.onDownPressed: if (users.currentIndex < users.count - 1) root.choose(users.currentIndex + 1)
            }
            component Round: Rectangle {
                id: round
                property string glyph
                property string hint
                signal clicked()
                width: 34 * root.near; height: width; radius: width / 2
                anchors.verticalCenter: parent.verticalCenter
                color: roundArea.containsMouse ? "#33ffffff" : "transparent"
                Accessible.role: Accessible.Button
                Accessible.name: hint
                Accessible.onPressAction: clicked()
                Text { anchors.centerIn: parent; text: round.glyph; color: "white"; font { family: "Inter"; pixelSize: 17 * root.near; weight: Font.DemiBold } }
                MouseArea { id: roundArea; anchors.fill: parent; hoverEnabled: true; onClicked: round.clicked() }
            }
            Round {
                id: reveal
                property bool on: false
                visible: password.text.length > 0
                anchors { right: go.left; rightMargin: 2 * root.near }
                hint: qsTr("Show the password")
                onClicked: { on = !on; password.forceActiveFocus() }
                Canvas {      // an eye, crossed out while the password is hidden
                    anchors.centerIn: parent; width: 20; height: 20; scale: root.near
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
                anchors { right: parent.right; rightMargin: 5 * root.near }
                glyph: root.busy ? "" : "→"; hint: qsTr("Sign in")
                color: "#3a60f2"
                onClicked: root.signIn()
                Rectangle {   // turning ring while the password is being checked
                    visible: root.busy; anchors.centerIn: parent; width: 18; height: 18; radius: 9; scale: root.near; color: "transparent"; border { width: 2; color: "#66ffffff" }
                    Rectangle { width: 5; height: 5; radius: 2.5; color: "white"; anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: -1.5 } }
                    RotationAnimator on rotation { from: 0; to: 360; duration: 900; loops: Animation.Infinite; running: root.busy }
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
            text: root.message || (keyboard.capsLock ? qsTr("Caps Lock is on") : " ")
            color: "white"; font { family: "Inter"; pixelSize: 14 * root.near }
        }
    }

    // everyone with an account, bottom left
    ListView {
        id: users
        anchors { left: parent.left; bottom: parent.bottom; margins: 28 * root.near }
        width: 260 * root.near; height: Math.min(contentHeight, root.height * 0.5)
        visible: count > 1
        model: userModel
        spacing: 2
        currentIndex: userModel.lastIndex >= 0 ? userModel.lastIndex : 0
        delegate: Rectangle {
            id: person
            required property int index
            required property var model
            readonly property string login: model.name
            readonly property string name: model.realName || model.name
            readonly property string face: model.icon
            width: 250 * root.near; height: 52 * root.near; radius: 12 * root.near
            color: ListView.isCurrentItem ? "#40ffffff" : area.containsMouse ? "#22ffffff" : "transparent"
            Rectangle {
                id: bubble
                width: 34 * root.near; height: width; radius: width / 2; color: "#3a60f2"
                anchors { left: parent.left; leftMargin: 10 * root.near; verticalCenter: parent.verticalCenter }
                Text { anchors.centerIn: parent; text: person.name.charAt(0).toUpperCase(); color: "white"; font { family: "Inter"; pixelSize: 15 * root.near; weight: Font.DemiBold } }
            }
            Text { text: person.name; color: "white"; elide: Text.ElideRight; font { family: "Inter"; pixelSize: 15 * root.near } anchors { left: bubble.right; leftMargin: 12 * root.near; right: parent.right; rightMargin: 10 * root.near; verticalCenter: parent.verticalCenter } }
            MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: root.choose(person.index) }
        }
    }

    // keyboard, session, power, bottom right
    Row {
        anchors { right: parent.right; bottom: parent.bottom; margins: 28 * root.near }
        spacing: 4 * root.near
        component Corner: Rectangle {
            id: corner
            property alias label: caption.text
            signal clicked()
            width: caption.implicitWidth + 28 * root.near; height: 40 * root.near; radius: 12 * root.near
            color: hover.containsMouse || activeFocus ? "#33ffffff" : "transparent"
            activeFocusOnTab: true
            Keys.onReturnPressed: clicked()
            Keys.onSpacePressed: clicked()
            Accessible.role: Accessible.Button
            Accessible.name: label
            Accessible.onPressAction: clicked()
            Text { id: caption; anchors.centerIn: parent; color: "white"; font { family: "Inter"; pixelSize: 14 * root.near; weight: Font.Medium } }
            MouseArea { id: hover; anchors.fill: parent; hoverEnabled: true; onClicked: corner.clicked() }
        }
        Corner {
            visible: keyboard.layouts.length > 1
            label: visible ? keyboard.layouts[keyboard.currentLayout].shortName.toUpperCase() : ""
            onClicked: keyboard.currentLayout = (keyboard.currentLayout + 1) % keyboard.layouts.length
        }
        Instantiator {
            id: sessions; model: sessionModel
            delegate: QtObject { required property var model; readonly property string name: model.name }
        }
        Corner {
            visible: sessions.count > 1
            label: sessions.count > 0 && sessions.objectAt(root.sessionIndex) ? sessions.objectAt(root.sessionIndex).name : ""
            onClicked: root.sessionIndex = (root.sessionIndex + 1) % sessions.count
        }
        Corner { visible: sddm.canSuspend; label: qsTr("Sleep"); onClicked: sddm.suspend() }
        Corner { visible: sddm.canReboot; label: qsTr("Restart"); onClicked: sddm.reboot() }
        Corner { visible: sddm.canPowerOff; label: qsTr("Shut down"); onClicked: sddm.powerOff() }
    }
    Component.onCompleted: password.forceActiveFocus()
}
