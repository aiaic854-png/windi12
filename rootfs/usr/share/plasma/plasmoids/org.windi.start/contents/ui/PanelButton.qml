import QtQuick
import QtQuick.Layouts
import org.kde.plasma.core as PlasmaCore
import org.kde.kirigami as Kirigami

Item {
    id: button
    property alias iconSource: icon.source
    property int iconSize: 24
    property bool active: false
    property string tip
    signal clicked()
    signal pressed()

    Layout.fillWidth: root.vertical
    Layout.fillHeight: !root.vertical
    Layout.preferredWidth: root.vertical ? -1 : Math.min(height, 48)
    Layout.preferredHeight: root.vertical ? Math.min(width, 48) : -1

    Accessible.role: Accessible.Button
    Accessible.name: tip
    Accessible.onPressAction: clicked()

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(parent.width, parent.height) - 6
        height: width
        radius: 9
        color: Kirigami.Theme.textColor
        opacity: mouse.pressed ? 0.06 : mouse.containsMouse ? 0.10 : button.active ? 0.08 : 0
        Behavior on opacity { NumberAnimation { duration: 100 } }
    }
    Kirigami.Icon { roundToIconSize: false
        id: icon
        anchors.centerIn: parent
        width: Math.min(button.iconSize, parent.width - 8, parent.height - 8)
        height: width
        scale: mouse.pressed ? 0.86 : 1
        Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
    }
    PlasmaCore.ToolTipArea {
        anchors.fill: parent
        mainText: button.tip
        MouseArea {
            id: mouse
            anchors.fill: parent
            hoverEnabled: true
            onPressed: button.pressed()
            onClicked: button.clicked()
        }
    }
}
