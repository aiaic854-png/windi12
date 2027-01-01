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
    // pulling the tile to another place
    property bool movable: false
    property bool lifted: false
    signal picked()
    signal carried(real x, real y)
    signal dropped()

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
        opacity: tile.lifted ? 0 : 1
        anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: 10 }
        scale: mouse.pressed ? 0.88 : 1
        Behavior on scale { NumberAnimation { duration: 100 } }
    }
    PC3.Label {
        anchors { top: icon.bottom; topMargin: 5; left: parent.left; right: parent.right; leftMargin: 4; rightMargin: 4 }
        text: tile.model.display ?? ""
        horizontalAlignment: Text.AlignHCenter
        // long names get a second line: "Administrador de tareas"
        wrapMode: Text.Wrap; elide: Text.ElideRight
        maximumLineCount: 2; lineHeight: 0.9
        font.pixelSize: 12
        opacity: tile.lifted ? 0 : 1
    }
    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        property point grip
        property bool moving: false
        preventStealing: tile.movable
        onPressed: event => { grip = Qt.point(event.x, event.y); moving = false }
        onPositionChanged: event => {
            if (!tile.movable || !(pressedButtons & Qt.LeftButton)) return
            if (!moving && Math.abs(event.x - grip.x) + Math.abs(event.y - grip.y) > 10) { moving = true; tile.picked() }
            if (moving) tile.carried(event.x, event.y)
        }
        onReleased: if (moving) tile.dropped()
        onCanceled: { if (moving) tile.dropped(); moving = false }
        onClicked: event => {
            if (moving) return
            if (event.button === Qt.RightButton) tile.menuRequested(event.x, event.y); else tile.triggered()
        }
    }
}
