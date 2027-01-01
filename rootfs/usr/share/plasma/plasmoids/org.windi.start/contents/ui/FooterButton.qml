import QtQuick
import QtQuick.Templates
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

Item {
    id: button
    property alias text: label.text
    property string iconSource
    property string tip
    property bool round: false
    signal clicked()

    width: (label.text.length > 0 ? label.implicitWidth + 12 : 0) + 28 + 20
    height: 42
    Accessible.role: Accessible.Button
    Accessible.name: tip || text
    Accessible.onPressAction: clicked()
    activeFocusOnTab: true
    Keys.onReturnPressed: clicked()
    Keys.onEnterPressed: clicked()
    Keys.onSpacePressed: clicked()

    Rectangle {
        anchors.fill: parent; radius: 9
        color: Kirigami.Theme.textColor
        opacity: mouse.pressed ? 0.05 : mouse.containsMouse ? 0.08 : 0
    }
    Rectangle { visible: button.activeFocus; anchors.fill: parent; radius: 9; color: "transparent"; border { width: 2; color: Kirigami.Theme.highlightColor } }
    Avatar {
        id: avatar
        visible: button.round
        width: 32; height: 32
        name: label.text
        picture: button.round && button.iconSource.indexOf("/") >= 0 ? button.iconSource : ""
        anchors { left: parent.left; leftMargin: 9; verticalCenter: parent.verticalCenter }
    }
    Kirigami.Icon { roundToIconSize: false
        visible: !button.round
        source: button.iconSource
        isMask: true; color: Kirigami.Theme.textColor
        width: 20; height: 20
        anchors.centerIn: parent
    }
    PC3.Label {
        id: label
        anchors { left: avatar.right; leftMargin: 10; verticalCenter: parent.verticalCenter }
        font.pixelSize: 13
    }
    MouseArea { id: mouse; anchors.fill: parent; hoverEnabled: true; onClicked: button.clicked() }
    // The layer for pop-ups can end up half a window too far to the left, because the menu had no size yet
    // when it was made. Every label would then be pushed to the middle of the menu.
    PC3.ToolTip { onAboutToShow: { const layer = button.Overlay.overlay; if (layer) layer.x = 0 } text: button.tip; visible: (mouse.containsMouse || button.activeFocus) && button.tip.length > 0 }
}
