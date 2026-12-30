import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.prison as Prison

// A code the phone's camera understands, so nobody has to spell a password.
ColumnLayout {
    id: share
    property string code
    property string password
    Layout.fillWidth: true
    spacing: 10
    Rectangle {
        Layout.alignment: Qt.AlignHCenter; Layout.topMargin: 6
        implicitWidth: 212; implicitHeight: 212; radius: 14; color: "white"
        Prison.Barcode { anchors { fill: parent; margins: 14 } barcodeType: Prison.Barcode.QRCode; content: share.code; foregroundColor: "#101528"; backgroundColor: "white" }
    }
    PC3.Label { text: i18n("Point a phone's camera at this code to join."); horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; opacity: 0.8; Layout.fillWidth: true }
    PC3.Label { visible: share.password.length > 0; text: i18n("Password: %1", share.password); textFormat: Text.PlainText; horizontalAlignment: Text.AlignHCenter; font.weight: Font.DemiBold; wrapMode: Text.WrapAnywhere; Layout.fillWidth: true }
}
