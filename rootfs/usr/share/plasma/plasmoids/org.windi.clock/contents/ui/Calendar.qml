import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

// One month at a time. The wheel or the arrows move through the months.
ColumnLayout {
    id: cal
    property date today: new Date()
    property bool open: false
    property int shift: 0                 // months from now
    readonly property date first: new Date(today.getFullYear(), today.getMonth() + shift, 1)
    readonly property int start: Qt.locale().firstDayOfWeek % 7
    readonly property int lead: (first.getDay() - start + 7) % 7
    onOpenChanged: if (!open) shift = 0
    function upper(text) { return text.charAt(0).toUpperCase() + text.slice(1) }       // "Enero 2027", but "1 de enero de 2027"
    spacing: 4

    RowLayout {
        Layout.fillWidth: true
        ColumnLayout {
            spacing: 0
            Layout.fillWidth: true; Layout.leftMargin: 6
            PC3.Label { Layout.fillWidth: true; text: cal.upper(cal.today.toLocaleDateString(Qt.locale(), "dddd")); font { pixelSize: 12 } opacity: 0.7 }
            PC3.Label { Layout.fillWidth: true; text: cal.upper(cal.shift === 0 ? cal.today.toLocaleDateString(Qt.locale(), Qt.locale().dateFormat(Locale.LongFormat).replace(/,?\s*dddd,?\s*/, "").trim()) : Qt.locale().standaloneMonthName(cal.first.getMonth()) + " " + cal.first.getFullYear()); font { pixelSize: 17; weight: Font.DemiBold } }
        }
        PC3.ToolButton { visible: cal.shift !== 0; text: i18n("Today"); onClicked: cal.shift = 0 }
        PC3.ToolButton { icon.name: "arrow-up"; Accessible.name: i18n("Previous month"); onClicked: cal.shift-- }
        PC3.ToolButton { icon.name: "arrow-down"; Accessible.name: i18n("Next month"); onClicked: cal.shift++ }
    }
    GridLayout {
        id: grid
        columns: 7; columnSpacing: 0; rowSpacing: 0
        uniformCellWidths: true
        Layout.fillWidth: true
        WheelHandler { property real turned: 0; onWheel: event => { const d = event.angleDelta.y; turned = (d * turned < 0 ? 0 : turned) + d; if (Math.abs(turned) >= 120) { cal.shift += turned < 0 ? 1 : -1; turned = 0 } } }
        Repeater {
            model: 7
            PC3.Label { required property int index; text: Qt.locale().standaloneDayName((index + cal.start) % 7, Locale.ShortFormat).slice(0, 2); font { pixelSize: 11; weight: Font.DemiBold } opacity: 0.6; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true; Layout.preferredHeight: 26; verticalAlignment: Text.AlignVCenter }
        }
        Repeater {
            model: 42
            Item {
                id: day
                required property int index
                readonly property date when: new Date(cal.first.getFullYear(), cal.first.getMonth(), index - cal.lead + 1)
                readonly property bool inside: when.getMonth() === cal.first.getMonth()
                readonly property bool isToday: when.toDateString() === cal.today.toDateString()
                Layout.fillWidth: true; Layout.preferredHeight: 36
                Rectangle { anchors.centerIn: parent; width: 32; height: 32; radius: 16; color: day.isToday ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, spot.hovered ? 0.08 : 0) }
                PC3.Label { anchors.centerIn: parent; text: day.when.getDate(); font { pixelSize: 13; weight: day.isToday ? Font.DemiBold : Font.Normal } color: day.isToday ? Kirigami.Theme.highlightedTextColor : Kirigami.Theme.textColor; opacity: day.inside ? 1 : 0.35 }
                HoverHandler { id: spot }
            }
        }
    }
}
