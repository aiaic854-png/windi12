import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.plasma.networkmanagement as PlasmaNM

SubPage {
    id: page
    required property var nm               // the plasma-nm handler
    title: i18n("Hotspot")
    on: nm.hotspotActive
    onToggled: if (nm.hotspotActive) nm.stopHotspot(); else nm.createHotspot()
    settingsPage: "kcm_networkmanagement"; settingsText: i18n("More network settings")
    // the characters with a meaning in the code need a backslash
    function safe(s) { return String(s).replace(/([\\;,:"])/g, "\\$1") }

    PC3.Label {
        visible: !page.on
        text: i18n("Share this PC's internet with phones and other computers over Wi-Fi.")
        opacity: 0.7; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
        Layout.fillWidth: true; Layout.topMargin: 40; Layout.leftMargin: 16; Layout.rightMargin: 16
    }
    PC3.Label { visible: page.on; text: PlasmaNM.Configuration.hotspotName; textFormat: Text.PlainText; horizontalAlignment: Text.AlignHCenter; font { pixelSize: 15; weight: Font.DemiBold } Layout.fillWidth: true }
    ShareCode {
        visible: page.on
        password: PlasmaNM.Configuration.hotspotPassword
        code: "WIFI:S:" + page.safe(PlasmaNM.Configuration.hotspotName) + ";T:WPA;P:" + page.safe(password) + ";;"
    }
}
