import QtQuick
import org.kde.kwin
import org.kde.kirigami as Kirigami
import org.kde.plasma.core as PlasmaCore
import "file:///usr/share/windi/names.js" as Names

// The other windows, shown in an empty place of the layout. Click one to put it there; click next
// to them or press Esc to leave the place empty.
PlasmaCore.Dialog {
    id: offer
    required property var windows
    required property rect where
    signal picked(var window)
    signal left()

    location: PlasmaCore.Types.Floating
    flags: Qt.Popup | Qt.X11BypassWindowManagerHint
    Component.onCompleted: {
        x = where.x + 6; y = where.y + 6
        sheet.width = where.width - 12 - margins.left - margins.right; sheet.height = where.height - 12 - margins.top - margins.bottom
        visible = true
        list.forceActiveFocus()
    }

    mainItem: FocusScope {
        id: sheet
        focus: true
        MouseArea { anchors.fill: parent; onClicked: offer.left() }

        Text {
            id: title
            anchors { top: parent.top; topMargin: 16; horizontalCenter: parent.horizontalCenter }
            width: parent.width - 40; horizontalAlignment: Text.AlignHCenter; elide: Text.ElideRight
            text: i18n("What goes here?")
            color: Kirigami.Theme.textColor
            font { family: Kirigami.Theme.defaultFont.family; pixelSize: 15; weight: Font.DemiBold }
        }
        GridView {
            id: list
            readonly property int columns: Math.max(1, Math.min(count, Math.floor((sheet.width - 16) / 200)))
            readonly property int full: Math.ceil(count / columns) * cellHeight
            anchors { top: title.bottom; topMargin: 12 + Math.max(0, (sheet.height - 60 - full) * 0.4); bottom: parent.bottom; bottomMargin: 8; horizontalCenter: parent.horizontalCenter }
            width: columns * cellWidth
            cellWidth: Math.min(270, Math.floor((sheet.width - 16) / columns)); cellHeight: Math.round((cellWidth - 32) * 0.60) + 58
            clip: true; focus: true
            boundsBehavior: Flickable.StopAtBounds
            keyNavigationEnabled: true
            model: offer.windows
            Keys.onEscapePressed: offer.left()
            Keys.onReturnPressed: offer.picked(offer.windows[currentIndex])
            Keys.onEnterPressed: offer.picked(offer.windows[currentIndex])
            Keys.onSpacePressed: offer.picked(offer.windows[currentIndex])
            delegate: Item {
                id: cell
                required property var modelData
                required property int index
                readonly property bool lit: GridView.isCurrentItem || spot.containsMouse
                readonly property var picture: Names.icon(modelData.desktopFileName) || modelData.icon
                width: list.cellWidth; height: list.cellHeight
                Accessible.role: Accessible.Button
                Accessible.name: Names.plain(modelData.caption)
                Accessible.onPressAction: offer.picked(modelData)
                Rectangle {
                    anchors { fill: parent; margins: 6 }
                    radius: 10
                    color: Qt.alpha(Kirigami.Theme.textColor, spot.containsMouse ? 0.10 : 0.05)
                    border { width: cell.lit ? 2 : 1; color: cell.lit ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, 0.10) }
                    Row {
                        id: name
                        anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 10; rightMargin: 10; topMargin: 8 }
                        spacing: 8; height: 20
                        Kirigami.Icon { source: cell.picture; width: 18; height: 18; roundToIconSize: false; anchors.verticalCenter: parent.verticalCenter }
                        Text { width: name.width - 26; text: Names.plain(cell.modelData.caption); textFormat: Text.PlainText; elide: Text.ElideRight; color: Kirigami.Theme.textColor; font { family: Kirigami.Theme.defaultFont.family; pixelSize: 12 } anchors.verticalCenter: parent.verticalCenter }
                    }
                    Item {
                        id: frame
                        anchors { left: parent.left; right: parent.right; top: name.bottom; bottom: parent.bottom; margins: 10; topMargin: 8 }
                        // stays visible where the picture of the window can't be drawn (no graphics driver)
                        Kirigami.Icon { source: cell.picture; anchors.centerIn: parent; width: Math.min(64, parent.height * 0.7); height: width; roundToIconSize: false }
                        WindowThumbnail {
                            readonly property real part: Math.min(frame.width / Math.max(1, cell.modelData.width), frame.height / Math.max(1, cell.modelData.height))
                            anchors.centerIn: parent
                            width: cell.modelData.width * part; height: cell.modelData.height * part
                            wId: cell.modelData.internalId
                        }
                    }
                }
                MouseArea { id: spot; anchors.fill: parent; hoverEnabled: true; onClicked: offer.picked(cell.modelData) }
            }
        }
    }
}
