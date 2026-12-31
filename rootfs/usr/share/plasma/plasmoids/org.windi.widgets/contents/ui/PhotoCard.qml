import QtQuick
import QtQuick.Effects
import QtQuick.Layouts
import QtCore
import Qt.labs.folderlistmodel
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

// Pictures from the Pictures folder, one after the other.
Item {
    id: card
    property bool running: false
    property int at: 0
    readonly property bool empty: files.count === 0
    Layout.fillWidth: true
    implicitHeight: 170
    FolderListModel { id: files; folder: StandardPaths.writableLocation(StandardPaths.PicturesLocation); nameFilters: ["*.jpg", "*.jpeg", "*.png", "*.webp"]; caseSensitive: false; showDirs: false; sortField: FolderListModel.Time
        onStatusChanged: if (status === FolderListModel.Ready && count > 0) card.show(0) }
    property url current
    function show(n) { at = files.count > 0 ? (n + files.count) % files.count : 0; if (files.count > 0) current = files.get(at, "fileUrl") }
    onCurrentChanged: {
        const next = front.showing ? back : front
        // with two photos, or after going back, the hidden one already holds the right picture
        if (String(next.source) === String(current) && next.status === Image.Ready) reveal(next); else next.source = current
    }
    function reveal(photo) { failed = 0; front.showing = photo === front; back.showing = photo === back }
    property int failed: 0                 // pictures in a row that could not be opened
    function skip() { if (++failed < files.count) show(at + 1) }
    Timer { interval: 9000; repeat: true; running: card.running && files.count > 1; onTriggered: card.show(card.at + 1) }

    Item {
        id: stack
        anchors.fill: parent
        visible: false
        layer.enabled: true
        Rectangle { anchors.fill: parent; color: Qt.alpha(Kirigami.Theme.textColor, 0.08) }
        component Photo: Image {
            property bool showing: false
            anchors.fill: parent; asynchronous: true; autoTransform: true; fillMode: Image.PreserveAspectCrop; sourceSize.width: 720
            opacity: showing ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 700 } }
            onStatusChanged: if (status === Image.Ready) card.reveal(this); else if (status === Image.Error) Qt.callLater(card.skip)
        }
        Photo { id: front }
        Photo { id: back }
    }
    Item { id: shape; anchors.fill: parent; layer.enabled: true; visible: false; Rectangle { anchors.fill: parent; radius: 14 } }
    Rectangle { visible: card.empty; anchors.fill: parent; radius: 14; color: Qt.alpha(Kirigami.Theme.textColor, 0.045); border { width: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.07) } }
    MultiEffect { visible: !card.empty; anchors.fill: parent; source: stack; maskEnabled: true; maskSource: shape; maskThresholdMin: 0.5; maskSpreadAtMin: 1 }
    Column {
        visible: card.empty
        anchors { left: parent.left; right: parent.right; margins: 24; verticalCenter: parent.verticalCenter }
        spacing: 8
        Kirigami.Icon { roundToIconSize: false; anchors.horizontalCenter: parent.horizontalCenter; width: 44; height: 44; source: "windi-photos" }
        PC3.Label { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; opacity: 0.7; text: i18n("Put pictures in your Pictures folder and they show up here.") }
    }
    function go() { root.expanded = false; Qt.openUrlExternally(card.empty ? files.folder : card.current) }
    Accessible.role: Accessible.Button; Accessible.name: i18n("Your photos")
    Accessible.onPressAction: card.go()
    MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: card.go() }
    component Arrow: Rectangle {
        property string glyph
        signal clicked()
        visible: files.count > 1; opacity: area.containsMouse || arrowArea.containsMouse ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 120 } }
        anchors.verticalCenter: parent.verticalCenter
        width: 30; height: 30; radius: 15; color: arrowArea.containsMouse ? "#b0101528" : "#80101528"
        Text { anchors.centerIn: parent; anchors.verticalCenterOffset: -1; text: parent.glyph; color: "white"; font { pixelSize: 20; weight: Font.DemiBold } }
        MouseArea { id: arrowArea; anchors.fill: parent; hoverEnabled: true; onClicked: parent.clicked() }
    }
    Arrow { glyph: "‹"; anchors { left: parent.left; leftMargin: 10 } onClicked: card.show(card.at - 1); Accessible.role: Accessible.Button; Accessible.name: i18n("Previous photo") }
    Arrow { glyph: "›"; anchors { right: parent.right; rightMargin: 10 } onClicked: card.show(card.at + 1); Accessible.role: Accessible.Button; Accessible.name: i18n("Next photo") }
}
