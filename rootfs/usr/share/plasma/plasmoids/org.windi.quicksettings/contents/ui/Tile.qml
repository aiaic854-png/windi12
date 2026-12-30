import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

// One switch: click the tile to turn it on or off, click the arrow for more.
Rectangle {
    id: tile
    property string icon
    property string title
    property string status
    property bool on: false
    property bool available: true
    property bool more: false
    signal toggled()
    signal moreClicked()

    Layout.fillWidth: true
    Layout.preferredWidth: 1
    implicitHeight: 60
    radius: 12
    visible: available
    Layout.columnSpan: { const v = parent?.shown ?? []; return v.length % 2 === 1 && v[v.length - 1] === tile ? 2 : 1 }
    readonly property color ink: on ? Kirigami.Theme.highlightedTextColor : Kirigami.Theme.textColor
    color: on ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, area.containsMouse ? 0.11 : 0.06)
    border.width: activeFocus ? 2 : 1
    border.color: activeFocus ? Kirigami.Theme.focusColor : Qt.alpha(Kirigami.Theme.textColor, on ? 0 : 0.08)
    Behavior on color { ColorAnimation { duration: 140 } }
    scale: area.pressed ? 0.97 : 1
    Behavior on scale { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }

    activeFocusOnTab: true
    Accessible.role: Accessible.CheckBox
    Accessible.checkable: true
    Accessible.checked: on
    Accessible.name: title
    Accessible.description: status
    Accessible.onPressAction: toggled()
    Keys.onSpacePressed: toggled()
    Keys.onReturnPressed: toggled()

    MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: tile.toggled() }
    RowLayout {
        anchors { fill: parent; leftMargin: 12; rightMargin: tile.more ? 3 : 10 }
        spacing: 9
        Kirigami.Icon { roundToIconSize: false; source: tile.icon; isMask: true; color: tile.ink; Layout.preferredWidth: 24; Layout.preferredHeight: 24 }
        ColumnLayout {
            spacing: 0
            Layout.fillWidth: true
            PC3.Label { text: tile.title; color: tile.ink; font { pixelSize: 13; weight: Font.DemiBold } elide: Text.ElideRight; Layout.fillWidth: true }
            PC3.Label { text: tile.status; visible: text.length > 0; color: tile.ink; opacity: 0.8; font.pixelSize: 11; elide: Text.ElideRight; Layout.fillWidth: true }
        }
        Item {
            visible: tile.more
            Layout.fillHeight: true; Layout.preferredWidth: 26
            Rectangle { anchors { fill: parent; margins: 3; topMargin: 12; bottomMargin: 12 } radius: 8; color: Qt.alpha(tile.ink, moreArea.containsMouse ? 0.16 : 0) }
            Kirigami.Icon { roundToIconSize: false; source: "pan-end-symbolic"; isMask: true; color: tile.ink; width: 16; height: 16; anchors.centerIn: parent }
            MouseArea { id: moreArea; anchors.fill: parent; hoverEnabled: true; onClicked: tile.moreClicked() }
            Accessible.role: Accessible.Button
            Accessible.name: i18n("More about %1", tile.title)
            Accessible.onPressAction: tile.moreClicked()
        }
    }
}
