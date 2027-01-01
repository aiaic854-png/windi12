/*
    Windi Widgets: weather, this PC, photos and notes in one pop-up.
    SPDX-License-Identifier: GPL-3.0-or-later
*/
import QtQuick
import QtQuick.Layouts
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.components as PC3
import org.kde.plasma.plasma5support as P5Support
import org.kde.ksysguard.sensors as Sensors
import org.kde.coreaddons as KCoreAddons
import org.kde.kirigami as Kirigami

PlasmoidItem {
    id: root
    readonly property bool vertical: Plasmoid.formFactor === PlasmaCore.Types.Vertical

    // as in Quick Settings: on a first sign-in Plasma sometimes forgets the shortcut of the layout script
    Timer {
        interval: 3000; running: !Plasmoid.configuration.shortcutReady
        onTriggered: { Plasmoid.globalShortcut = ""; Plasmoid.globalShortcut = "Meta+W"; Plasmoid.configuration.shortcutReady = true }
    }

    Weather {
        id: outside
        wanted: true
        Component.onCompleted: { latitude = Plasmoid.configuration.latitude; longitude = Plasmoid.configuration.longitude; city = Plasmoid.configuration.city }
        function keep() { Plasmoid.configuration.latitude = latitude; Plasmoid.configuration.longitude = longitude; Plasmoid.configuration.city = city }
        onChosen: keep()               // right away: the service may be busy, and the city must not be lost
        onSetChanged: if (!set && Plasmoid.configuration.city !== "") keep()
    }
    P5Support.DataSource { id: shell; engine: "executable"; onNewData: source => disconnectSource(source) }
    function open(cmd) { root.expanded = false; shell.connectSource("systemd-run --user --quiet --collect --slice=app.slice " + cmd) }
    onExpandedChanged: open => { if (open) outside.refresh() }

    Plasmoid.icon: "windi-widgets"
    toolTipMainText: i18n("Widgets")
    toolTipSubText: outside.now ? outside.city + ": " + outside.degrees(outside.now.temperature) + ", " + outside.words(outside.now.code, outside.now.day) : i18n("Weather, this PC, photos and notes")
    switchWidth: 300; switchHeight: 300

    compactRepresentation: MouseArea {
        id: compact
        property bool wasExpanded: false
        readonly property bool words: outside.now !== null && !root.vertical
        implicitWidth: line.implicitWidth + 20
        Layout.minimumWidth: root.vertical ? 0 : implicitWidth
        Layout.maximumWidth: root.vertical ? Infinity : implicitWidth
        Layout.minimumHeight: root.vertical ? 44 : 0
        hoverEnabled: true
        onPressed: wasExpanded = root.expanded
        onClicked: root.expanded = !wasExpanded
        Accessible.role: Accessible.Button
        Accessible.name: root.toolTipMainText
        Accessible.description: root.toolTipSubText
        Accessible.onPressAction: root.expanded = !root.expanded
        Rectangle {
            anchors { fill: parent; topMargin: root.vertical ? 0 : 4; bottomMargin: anchors.topMargin; leftMargin: 1; rightMargin: 1 }
            radius: 8
            color: Kirigami.Theme.textColor
            opacity: compact.pressed ? 0.06 : compact.containsMouse ? 0.10 : root.expanded ? 0.08 : 0
            Behavior on opacity { NumberAnimation { duration: 100 } }
        }
        RowLayout {
            id: line
            anchors.centerIn: parent
            spacing: 9
            Kirigami.Icon { roundToIconSize: false; source: outside.now ? outside.icon(outside.now.code, outside.now.day) : "windi-widgets"; Layout.preferredWidth: outside.now ? 30 : 24; Layout.preferredHeight: Layout.preferredWidth; scale: compact.pressed ? 0.88 : 1; Behavior on scale { NumberAnimation { duration: 110 } } }
            Column {
                visible: compact.words
                Text { text: outside.now ? outside.degrees(outside.now.temperature) : ""; color: Kirigami.Theme.textColor; font { family: Kirigami.Theme.defaultFont.family; pixelSize: 13; weight: Font.Medium } }
                Text { text: outside.now ? outside.words(outside.now.code, outside.now.day) : ""; color: Kirigami.Theme.textColor; opacity: 0.8; font { family: Kirigami.Theme.defaultFont.family; pixelSize: 11 } }
            }
        }
    }

    fullRepresentation: RowLayout {
        id: board
        readonly property int column: 340
        Layout.minimumWidth: column * 2 + 14 + 16; Layout.maximumWidth: Layout.minimumWidth; Layout.preferredWidth: Layout.minimumWidth
        Layout.minimumHeight: Math.max(left.implicitHeight, right.implicitHeight) + 16; Layout.maximumHeight: Layout.minimumHeight; Layout.preferredHeight: Layout.minimumHeight
        spacing: 14
        KCoreAddons.KUser { id: user }

        ColumnLayout {
            id: left
            spacing: 14
            Layout.fillWidth: true; Layout.preferredWidth: board.column; Layout.fillHeight: true
            Layout.leftMargin: 8; Layout.topMargin: 8; Layout.bottomMargin: 8
            ColumnLayout {
                spacing: 0
                Layout.leftMargin: 4; Layout.topMargin: 2
                property date now: new Date()
                Timer { interval: 60000; running: root.expanded; repeat: true; triggeredOnStart: true; onTriggered: parent.now = new Date() }
                id: greeting
                PC3.Label {
                    readonly property int hour: greeting.now.getHours()
                    readonly property string who: (user.fullName || user.loginName).split(" ")[0]
                    text: hour < 5 || hour >= 22 ? i18n("Good night, %1", who) : hour < 12 ? i18n("Good morning, %1", who) : hour < 18 ? i18n("Good afternoon, %1", who) : i18n("Good evening, %1", who)
                    textFormat: Text.PlainText
                    font { pixelSize: 21; weight: Font.DemiBold } elide: Text.ElideRight; Layout.fillWidth: true
                }
                PC3.Label { text: greeting.now.toLocaleDateString(Qt.locale(), Locale.LongFormat); font.pixelSize: 12; opacity: 0.7 }
            }
            WeatherCard { weather: outside }
            Card {
                title: i18n("Notes")
                Layout.fillHeight: true
                Rectangle {
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 120
                    radius: 10; color: Kirigami.ColorUtils.brightnessForColor(Kirigami.Theme.backgroundColor) === Kirigami.ColorUtils.Light ? "#fff6d6" : "#3a3420"
                    MouseArea { anchors.fill: parent; cursorShape: Qt.IBeamCursor; onClicked: { note.forceActiveFocus(); note.cursorPosition = note.length } }
                    Flickable {
                        id: paper
                        anchors { fill: parent; margins: 12 }
                        clip: true; contentWidth: width; contentHeight: note.height; boundsBehavior: Flickable.StopAtBounds
                        TextEdit {
                            id: note
                            width: paper.width; height: Math.max(implicitHeight, paper.height)
                            text: Plasmoid.configuration.notes
                            wrapMode: TextEdit.Wrap; selectByMouse: true; textFormat: TextEdit.PlainText
                            color: Kirigami.Theme.textColor; selectionColor: Kirigami.Theme.highlightColor; selectedTextColor: Kirigami.Theme.highlightedTextColor
                            font { family: Kirigami.Theme.defaultFont.family; pixelSize: 13 }
                            Accessible.name: i18n("Notes")
                            function save() { if (Plasmoid.configuration.notes !== text) Plasmoid.configuration.notes = text }
                            onTextChanged: later.restart()
                            onCursorRectangleChanged: { const r = cursorRectangle; if (r.y < paper.contentY) paper.contentY = r.y; else if (r.y + r.height > paper.contentY + paper.height) paper.contentY = r.y + r.height - paper.height }
                            Timer { id: later; interval: 800; onTriggered: note.save() }
                            Connections { target: root; function onExpandedChanged() { note.save() } }
                            PC3.Label { visible: note.text.length === 0; text: i18n("Write something down. It stays here."); opacity: 0.5; font: note.font }
                        }
                    }
                }
            }
        }

        ColumnLayout {
            id: right
            spacing: 14
            Layout.fillWidth: true; Layout.preferredWidth: board.column; Layout.fillHeight: true
            Layout.rightMargin: 8; Layout.topMargin: 8; Layout.bottomMargin: 8
            Card {
                title: i18n("This PC")
                buttons: PC3.ToolButton { text: i18n("Task Manager"); onClicked: root.open("plasma-systemmonitor") }
                RowLayout {
                    Layout.fillWidth: true
                    component Meter: Sensors.Sensor { enabled: root.expanded; updateRateLimit: 1500 }
                    Meter { id: cpu; sensorId: "cpu/all/usage" }
                    Meter { id: memory; sensorId: "memory/physical/usedPercent" }
                    Meter { id: disk; sensorId: "disk/all/usedPercent" }
                    Ring { Layout.fillWidth: true; label: i18n("Processor"); value: cpu.value ?? 0; known: cpu.value !== undefined; tint: "#2f8bf6" }
                    Ring { Layout.fillWidth: true; label: i18n("Memory"); value: memory.value ?? 0; known: memory.value !== undefined; tint: "#9a5cff" }
                    // not there while Windi runs from the USB stick
                    Ring { Layout.fillWidth: true; label: i18n("Disk"); value: disk.value ?? 0; visible: disk.value !== undefined; tint: "#19b8a6" }
                }
            }
            Card {
                visible: outside.days.length > 2
                title: i18n("The next days")
                RowLayout {
                    spacing: 0; uniformCellSizes: true
                    Layout.fillWidth: true
                    Repeater {
                        model: outside.days.slice(1, 6)
                        Column {
                            Layout.fillWidth: true; Layout.preferredWidth: 1
                            required property var modelData
                            spacing: 4
                            // noon, because "2026-12-31" alone means midnight in London, and that can be the day before
                            PC3.Label { anchors.horizontalCenter: parent.horizontalCenter; text: Qt.locale().standaloneDayName(new Date(modelData.date + "T12:00").getDay(), Locale.ShortFormat); font.pixelSize: 12; opacity: 0.75 }
                            Kirigami.Icon { roundToIconSize: false; anchors.horizontalCenter: parent.horizontalCenter; width: 34; height: 34; source: outside.icon(modelData.code, true) }
                            PC3.Label { anchors.horizontalCenter: parent.horizontalCenter; text: outside.degrees(modelData.high); font { pixelSize: 13; weight: Font.DemiBold } }
                            PC3.Label { anchors.horizontalCenter: parent.horizontalCenter; text: outside.degrees(modelData.low); font.pixelSize: 12; opacity: 0.6 }
                        }
                    }
                }
            }
            PhotoCard { running: root.expanded; Layout.fillHeight: true }
        }
    }
}
