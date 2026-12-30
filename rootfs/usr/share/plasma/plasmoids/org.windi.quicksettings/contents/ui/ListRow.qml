import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

// One line in a list: icon, name, a short status, and room for a button on the right.
Rectangle {
    id: row
    property string icon
    property string title
    property string status
    property bool on: false
    property bool busy: false
    property bool open: false                 // shows what is inside "more"
    property alias trailing: extras.data
    default property alias more: details.data
    signal clicked()

    Layout.fillWidth: true
    implicitHeight: 48 + (open ? details.implicitHeight + 10 : 0)
    Behavior on implicitHeight { NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }
    clip: true
    radius: 10
    color: open || on ? Qt.alpha(on ? Kirigami.Theme.highlightColor : Kirigami.Theme.textColor, on ? 0.13 : 0.06)
                      : Qt.alpha(Kirigami.Theme.textColor, area.containsMouse ? 0.07 : 0)
    border.width: activeFocus ? 2 : 0
    border.color: Kirigami.Theme.focusColor
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: title
    Accessible.description: status
    Accessible.onPressAction: clicked()
    // only when the line itself has the focus, not a text field inside it
    Keys.onReturnPressed: event => { if (activeFocus && !inner.activeFocus) clicked(); else event.accepted = false }
    Keys.onSpacePressed: event => { if (activeFocus && !inner.activeFocus) clicked(); else event.accepted = false }

    MouseArea { id: area; width: parent.width; height: 48; hoverEnabled: true; onClicked: row.clicked() }
    RowLayout {
        id: head
        anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 12; rightMargin: 8 }
        height: 48
        spacing: 12
        Kirigami.Icon { roundToIconSize: false; source: row.icon; isMask: true; color: row.on ? Kirigami.Theme.highlightColor : Kirigami.Theme.textColor; Layout.preferredWidth: 24; Layout.preferredHeight: 24 }
        ColumnLayout {
            spacing: 0
            Layout.fillWidth: true
            PC3.Label { text: row.title; textFormat: Text.PlainText; font { pixelSize: 13; weight: row.on ? Font.DemiBold : Font.Normal } elide: Text.ElideRight; Layout.fillWidth: true }
            PC3.Label { text: row.status; visible: text.length > 0; opacity: 0.7; font.pixelSize: 11; elide: Text.ElideRight; Layout.fillWidth: true }
        }
        PC3.BusyIndicator { visible: row.busy; running: visible; Layout.preferredWidth: 22; Layout.preferredHeight: 22 }
        RowLayout { id: extras; spacing: 2 }
    }
    FocusScope {
        id: inner
        visible: row.open
        anchors { left: parent.left; right: parent.right; top: head.bottom; leftMargin: 12; rightMargin: 12 }
        implicitHeight: details.implicitHeight
        ColumnLayout { id: details; width: parent.width; spacing: 8 }
    }
}
