import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

RowLayout {
    id: row
    property string icon
    property string label
    property real value: 0          // 0..1, from the system
    property bool dimmed: false
    property bool more: false
    signal moved(real value)
    signal iconClicked()
    signal moreClicked()
    spacing: 8
    Layout.fillWidth: true

    PC3.ToolButton {
        icon.name: row.icon
        onClicked: row.iconClicked()
        Accessible.name: row.label
        Layout.preferredWidth: 34; Layout.preferredHeight: 34
    }
    PC3.Slider {
        id: slider
        Layout.fillWidth: true
        from: 0; to: 1; stepSize: 0.01
        opacity: row.dimmed ? 0.5 : 1
        Accessible.name: row.label
        onMoved: row.moved(value)
        // follow the system, except while the user is dragging
        Binding on value { when: !slider.pressed; value: row.value; restoreMode: Binding.RestoreNone }
    }
    PC3.Label {
        text: Math.round(slider.value * 100)
        horizontalAlignment: Text.AlignRight
        Layout.preferredWidth: 26; font.pixelSize: 12; opacity: 0.75
    }
    PC3.ToolButton {
        visible: row.more
        icon.name: "pan-end-symbolic"
        onClicked: row.moreClicked()
        Accessible.name: i18n("More about %1", row.label)
        Layout.preferredWidth: 26; Layout.preferredHeight: 34
    }
}
