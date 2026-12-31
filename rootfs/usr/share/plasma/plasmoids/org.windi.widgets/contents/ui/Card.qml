import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

// One card on the board, with a title and room for a button next to it.
Rectangle {
    id: card
    property string title
    default property alias contents: body.data
    property alias buttons: extras.data
    Layout.fillWidth: true
    implicitHeight: column.implicitHeight + 24
    radius: 14
    color: Qt.alpha(Kirigami.Theme.textColor, 0.045)
    border { width: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.07) }
    ColumnLayout {
        id: column
        anchors { fill: parent; margins: 14; topMargin: 10; bottomMargin: 14 }
        spacing: 8
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 26
            PC3.Label { text: card.title; font { pixelSize: 13; weight: Font.DemiBold } Layout.fillWidth: true; elide: Text.ElideRight }
            RowLayout { id: extras; spacing: 2 }
        }
        ColumnLayout { id: body; spacing: 8; Layout.fillWidth: true; Layout.fillHeight: true }
    }
}
