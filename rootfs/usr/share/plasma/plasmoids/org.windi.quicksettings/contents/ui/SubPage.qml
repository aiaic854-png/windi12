import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

// A page inside the pop-up: back button, title, an on/off switch, a list and a link to Settings.
ColumnLayout {
    id: page
    property string title
    property bool switchable: true
    property bool on: false
    property string settingsPage
    property string settingsText
    default property alias rows: list.data
    signal toggled()
    signal back()
    signal openSettings(string page)
    spacing: 6

    RowLayout {
        Layout.fillWidth: true
        Layout.bottomMargin: 4
        spacing: 6
        PC3.ToolButton {
            id: backButton
            icon.name: "go-previous"
            onClicked: page.back()
            Accessible.name: i18n("Back")
            Layout.preferredWidth: 36; Layout.preferredHeight: 36
            Component.onCompleted: forceActiveFocus()
        }
        PC3.Label { text: page.title; font { pixelSize: 16; weight: Font.DemiBold } Layout.fillWidth: true }
        PC3.Switch { visible: page.switchable; checked: page.on; onToggled: page.toggled(); Accessible.name: page.title; Layout.rightMargin: 6 }
    }
    Flickable {
        id: flick
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        contentWidth: width
        contentHeight: list.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        readonly property bool scrolls: contentHeight > height
        PC3.ScrollBar.vertical: PC3.ScrollBar { id: bar; policy: flick.scrolls ? PC3.ScrollBar.AsNeeded : PC3.ScrollBar.AlwaysOff }
        ColumnLayout { id: list; width: flick.width - (flick.scrolls ? bar.width + 2 : 0); spacing: 2 }         // next to the scroll bar, not under it
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.09) }
    PC3.ToolButton {
        visible: page.settingsPage.length > 0
        text: page.settingsText
        icon.name: "configure"
        onClicked: page.openSettings(page.settingsPage)
    }
    Keys.onEscapePressed: page.back()
    Keys.onBackPressed: page.back()
}
