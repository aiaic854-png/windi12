import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

Item {
    id: pill
    signal clicked()
    signal pressed()

    Layout.fillHeight: true
    Layout.preferredWidth: 196
    Accessible.role: Accessible.Button
    Accessible.name: label.text
    Accessible.onPressAction: clicked()

    Rectangle {
        anchors.centerIn: parent
        width: parent.width - 8
        height: Math.min(34, parent.height - 6)
        radius: height / 2
        color: Kirigami.ColorUtils.brightnessForColor(Kirigami.Theme.backgroundColor) === Kirigami.ColorUtils.Light
               ? Qt.rgba(1, 1, 1, mouse.containsMouse ? 0.95 : 0.72)
               : Qt.rgba(1, 1, 1, mouse.containsMouse ? 0.13 : 0.08)
        border.width: 1
        border.color: Qt.alpha(Kirigami.Theme.textColor, 0.12)

        RowLayout {
            anchors { fill: parent; leftMargin: 12; rightMargin: 12 }
            spacing: 8
            Kirigami.Icon { roundToIconSize: false; source: "search"; Layout.preferredWidth: 16; Layout.preferredHeight: 16 }
            PC3.Label { id: label; text: i18n("Search"); opacity: 0.75; Layout.fillWidth: true; elide: Text.ElideRight }
        }
    }
    MouseArea { id: mouse; anchors.fill: parent; hoverEnabled: true; onPressed: pill.pressed(); onClicked: pill.clicked() }
}
