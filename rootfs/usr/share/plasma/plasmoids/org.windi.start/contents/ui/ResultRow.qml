import QtQuick
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

Item {
    id: row
    required property var model
    required property int index
    property bool selected: false
    property bool compact: false
    signal triggered()
    signal menuRequested(real x, real y)
    signal pointed()              // the mouse was really moved here (not: the list moved under the mouse)

    Accessible.role: Accessible.Button
    Accessible.name: model.display ?? ""
    Accessible.onPressAction: triggered()

    Rectangle {
        anchors { fill: parent; margins: 2 }
        radius: 9
        color: Kirigami.Theme.textColor
        opacity: mouse.pressed ? 0.05 : (mouse.containsMouse || row.selected) ? 0.08 : 0
    }
    Rectangle {   // accent bar on the selected result
        visible: row.selected
        width: 3; height: 16; radius: 2
        color: Kirigami.Theme.highlightColor
        anchors { left: parent.left; leftMargin: 3; verticalCenter: parent.verticalCenter }
    }
    Kirigami.Icon { roundToIconSize: false
        id: icon
        source: row.model.decoration
        width: row.compact ? 24 : 30; height: width
        anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter }
    }
    Column {
        anchors { left: icon.right; leftMargin: 12; right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
        PC3.Label {
            width: parent.width
            text: row.model.display ?? ""; textFormat: Text.PlainText
            elide: Text.ElideRight; maximumLineCount: 1; font.pixelSize: 13
        }
        PC3.Label {
            width: parent.width
            visible: !row.compact && text.length > 0 && text !== row.model.display
            text: row.model.description ?? ""; textFormat: Text.PlainText
            elide: Text.ElideMiddle; maximumLineCount: 1; font.pixelSize: 11; opacity: 0.65
        }
    }
    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        property point last: Qt.point(-1, -1)
        onExited: last = Qt.point(-1, -1)
        onPositionChanged: event => {
            const p = mapToGlobal(event.x, event.y)
            if (last.x >= 0 && Math.abs(p.x - last.x) + Math.abs(p.y - last.y) > 2) row.pointed()
            if (last.x < 0 || Math.abs(p.x - last.x) + Math.abs(p.y - last.y) > 2) last = p
        }
        onClicked: event => event.button === Qt.RightButton ? row.menuRequested(event.x, event.y) : row.triggered()
    }
}
