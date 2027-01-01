import QtQuick
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

Item {
    id: header
    property alias title: label.text
    property string button
    property bool back: false
    signal clicked()
    height: 32

    PC3.Label {
        id: label
        anchors { left: parent.left; leftMargin: 42; verticalCenter: parent.verticalCenter }
        font.weight: Font.DemiBold; font.pixelSize: 14
    }
    Rectangle {
        visible: header.button.length > 0
        anchors { right: parent.right; rightMargin: 40; verticalCenter: parent.verticalCenter }
        width: caption.implicitWidth + 22; height: 28; radius: 14
        color: Qt.alpha(Kirigami.Theme.textColor, mouse.pressed ? 0.05 : mouse.containsMouse ? 0.10 : 0.06)
        border.width: activeFocus ? 2 : 1; border.color: activeFocus ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, 0.08)
        activeFocusOnTab: true
        Keys.onReturnPressed: header.clicked()
        Keys.onEnterPressed: header.clicked()
        Keys.onSpacePressed: header.clicked()
        Accessible.role: Accessible.Button
        Accessible.name: header.button
        Accessible.onPressAction: header.clicked()
        PC3.Label {
            id: caption
            anchors.centerIn: parent
            text: header.back ? "‹  " + header.button : header.button + "  ›"
            font.pixelSize: 12
        }
        MouseArea { id: mouse; anchors.fill: parent; hoverEnabled: true; onClicked: header.clicked() }
    }
}
