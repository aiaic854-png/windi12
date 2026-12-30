import QtQuick
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

Item {
    id: tile
    required property var model
    required property int index
    property bool selected: false
    signal triggered()
    signal menuRequested(real x, real y)

    Accessible.role: Accessible.Button
    Accessible.name: model.display ?? ""
    Accessible.onPressAction: triggered()

    Rectangle {
        anchors { fill: parent; margins: 2 }
        radius: 9
        color: Kirigami.Theme.textColor
        opacity: mouse.pressed ? 0.05 : (mouse.containsMouse || tile.selected) ? 0.08 : 0
    }
    Kirigami.Icon { roundToIconSize: false
        id: icon
        source: tile.model.decoration
        width: 44; height: 44
        anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: 10 }
        scale: mouse.pressed ? 0.88 : 1
        Behavior on scale { NumberAnimation { duration: 100 } }
    }
    PC3.Label {
        anchors { top: icon.bottom; topMargin: 5; left: parent.left; right: parent.right; leftMargin: 4; rightMargin: 4 }
        text: tile.model.display ?? ""
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        maximumLineCount: 1
        font.pixelSize: 12
    }
    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onClicked: event => event.button === Qt.RightButton ? tile.menuRequested(event.x, event.y) : tile.triggered()
    }
}
