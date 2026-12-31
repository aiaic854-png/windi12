import QtQuick
import calamares.slideshow

Presentation {
    id: presentation
    function nextSlide() { presentation.goToNextSlide() }
    Timer { interval: 9000; running: presentation.activatedInCalamares; repeat: true; onTriggered: presentation.nextSlide() }
    component Page: Slide {
        id: page
        x: 0; y: 0; width: parent.width; height: parent.height
        property string heading
        property string body
        Rectangle { anchors.fill: parent; color: "#050814" }
        Image { anchors.fill: parent; source: "file:///usr/share/windi/login-background.webp"; fillMode: Image.PreserveAspectCrop; asynchronous: true; opacity: 0.55 }
        Column {
            anchors.centerIn: parent; width: parent.width * 0.75; spacing: 16
            Image { source: "logo.png"; width: 88; height: 88; anchors.horizontalCenter: parent.horizontalCenter }
            Text { text: page.heading; color: "white"; font { pixelSize: 26; bold: true } width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap }
            Text { text: page.body; color: "#c8d6ee"; font.pixelSize: 15; width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap }
        }
    }
    Page { heading: qsTr("Installing Windi 12"); body: qsTr("You can keep using the computer while files are copied.") }
    Page { heading: qsTr("Your computer, your rules"); body: qsTr("No ads in the Start menu, no account needed, and nothing is sent about how you use it.") }
    Page { heading: qsTr("Run Windows programs"); body: qsTr("Double-click an .exe and Windi offers to set up everything it needs.") }
    Page { heading: qsTr("Quick Settings"); body: qsTr("Win+A opens Wi-Fi, sound, dark mode and night light in one place.") }
    Page { heading: qsTr("Apps and updates in one place"); body: qsTr("The app store updates the system and your apps together. Security fixes install by themselves.") }
}
