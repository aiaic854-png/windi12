import QtQuick
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

// What a search has found: filters at the top, the list on the left, more about the chosen one on the right.
Item {
    id: page
    property var source: null              // the model with the results
    property string words
    property string filter: "all"          // "all", "apps", "files", "settings"
    readonly property int count: list.count
    readonly property int row: Math.max(0, list.currentIndex)
    property bool web: false               // "Search the web" is chosen instead of a result
    signal opened(int row)
    signal searchedWeb()
    signal acted(int row, string action, var argument)      // one of the program's own actions
    signal menuRequested(var item, var model, int index, real x, real y)
    required property var isPinned         // function: is the app with this ID pinned to Start?
    signal pinned(string id)
    signal pinnedToTaskbar(string file)
    signal shown(string url)               // show a file in its folder

    function reset() { web = false; list.currentIndex = 0; list.positionViewAtBeginning() }
    function down() { if (list.currentIndex < list.count - 1) list.currentIndex++; else web = true }
    function up() { if (web) web = false; else list.decrementCurrentIndex() }
    onWebChanged: if (web) list.positionViewAtEnd(); else list.positionViewAtIndex(row, ListView.Contain)

    Row {
        id: chips
        x: 26; spacing: 8
        Repeater {
            model: [["all", i18n("All")], ["apps", i18n("Apps")], ["files", i18n("Files")], ["settings", i18n("Settings")]]
            Rectangle {
                id: chip
                required property var modelData
                readonly property bool on: page.filter === modelData[0]
                width: caption.implicitWidth + 26; height: 28; radius: 14
                color: on ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, chipArea.containsMouse ? 0.10 : 0.06)
                border { width: activeFocus ? 2 : 1; color: activeFocus ? Kirigami.Theme.textColor : on ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, 0.08) }
                activeFocusOnTab: true
                Keys.onReturnPressed: page.filter = modelData[0]
                Keys.onEnterPressed: page.filter = modelData[0]
                Keys.onSpacePressed: page.filter = modelData[0]
                Behavior on color { ColorAnimation { duration: 120 } }
                Accessible.role: Accessible.RadioButton
                Accessible.checked: on
                Accessible.name: caption.text
                Accessible.onPressAction: page.filter = modelData[0]
                PC3.Label { id: caption; anchors.centerIn: parent; text: chip.modelData[1]; color: chip.on ? Kirigami.Theme.highlightedTextColor : Kirigami.Theme.textColor; font { pixelSize: 12; weight: chip.on ? Font.DemiBold : Font.Normal } }
                MouseArea { id: chipArea; anchors.fill: parent; hoverEnabled: true; onClicked: page.filter = chip.modelData[0] }
            }
        }
    }

    PC3.ScrollView {
        id: scroll
        anchors { top: chips.bottom; topMargin: 8; left: parent.left; leftMargin: 26; bottom: parent.bottom; bottomMargin: 6 }
        width: 300
        ListView {
            id: list
            clip: true
            model: page.source
            boundsBehavior: Flickable.StopAtBounds
            onCountChanged: if (currentIndex < 0 && count > 0) currentIndex = 0
            section.property: "group"
            section.delegate: PC3.Label {
                required property string section
                // the names people see elsewhere in Windi
                text: section === "Applications" ? i18n("Apps") : section === "System Settings" ? i18n("Settings") : section; leftPadding: 12; height: 32
                verticalAlignment: Text.AlignVCenter; font { pixelSize: 12; weight: Font.DemiBold } opacity: 0.7
            }
            delegate: ResultRow {
                width: list.width - 12; height: 50
                selected: ListView.isCurrentItem && !page.web
                onTriggered: page.opened(index)
                onPointed: { page.web = false; list.currentIndex = index }
                onMenuRequested: (x, y) => page.menuRequested(this, model, index, x, y)
            }
            footer: ResultRow {
                width: list.width - 12; height: 50
                model: ({ display: i18n("Search the web for “%1”", page.words), description: i18n("Opens your browser"), decoration: "applications-internet" }); index: -1
                selected: page.web || list.count === 0
                onTriggered: page.searchedWeb()
                onPointed: page.web = true
            }
        }
    }

    // ---- the chosen result
    Rectangle {
        id: card
        readonly property bool aboutWeb: page.web || list.count === 0 || !list.currentItem
        readonly property var entry: aboutWeb ? null : list.currentItem.model
        readonly property string id: entry?.favoriteId ?? ""
        readonly property string url: entry?.url ? entry.url.toString() : ""
        readonly property bool app: /\.desktop$/.test(url) || /^applications:|\.desktop$/.test(id)
        readonly property bool file: !app && url.startsWith("file:")
        anchors { top: scroll.top; topMargin: 4; bottom: scroll.bottom; left: scroll.right; leftMargin: 8; right: parent.right; rightMargin: 26 }
        radius: 14
        color: Qt.alpha(Kirigami.Theme.textColor, 0.035)
        border { width: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.07) }

        Column {
            id: about
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 16; topMargin: 26 }
            spacing: 5
            Kirigami.Icon { roundToIconSize: false; anchors.horizontalCenter: parent.horizontalCenter; width: 76; height: 76; source: card.aboutWeb ? "applications-internet" : card.entry?.decoration ?? "" }
            Item { width: 1; height: 4 }
            PC3.Label { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight; textFormat: Text.PlainText; font { pixelSize: 18; weight: Font.DemiBold } text: card.aboutWeb ? page.words : card.entry?.display ?? "" }
            PC3.Label { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WrapAtWordBoundaryOrAnywhere; maximumLineCount: 2; elide: Text.ElideRight; textFormat: Text.PlainText; font.pixelSize: 12; opacity: 0.65; visible: text.length > 0; text: card.aboutWeb ? i18n("Search the web") : card.entry?.description || card.entry?.group || "" }
        }
        Rectangle { id: line; anchors { left: parent.left; right: parent.right; top: about.bottom; margins: 14; topMargin: 16 } height: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.08) }
        ListView {
            anchors { left: parent.left; right: parent.right; top: line.bottom; bottom: parent.bottom; margins: 8 }
            clip: true; interactive: contentHeight > height
            boundsBehavior: Flickable.StopAtBounds
            model: {
                if (card.aboutWeb) return [{ text: i18n("Open in your browser"), icon: "applications-internet", act: () => page.searchedWeb() }]
                const e = card.entry, row = list.currentIndex, all = [{ text: i18n("Open"), icon: "document-open-symbolic", act: () => page.opened(row) }]
                if (card.file) all.push({ text: i18n("Show in folder"), icon: "folder-open-symbolic", act: () => page.shown(card.url) })
                // what the program itself offers, like "New private window"
                const own = e?.hasActionList ? e.actionList : []
                for (const a of own) if (a && a.text && a.type !== "title" && a.type !== "separator" && /jumpList|runnerAction/i.test(a.actionId ?? "")) all.push({ text: a.text, icon: a.icon || "window-new", act: () => page.acted(row, a.actionId, a.actionArgument) })
                if (card.app && card.id) all.push({ text: page.isPinned(card.id) ? i18n("Unpin from Start") : i18n("Pin to Start"), icon: page.isPinned(card.id) ? "window-unpin" : "window-pin", act: () => page.pinned(card.id) })
                if (card.app && card.url.startsWith("file:")) all.push({ text: i18n("Pin to taskbar"), icon: "window-pin", act: () => page.pinnedToTaskbar(card.url) })
                return all
            }
            delegate: Item {
                id: action
                required property var modelData
                width: ListView.view.width; height: 36
                Accessible.role: Accessible.Button
                Accessible.name: modelData.text
                Accessible.onPressAction: modelData.act()
                activeFocusOnTab: true
                Keys.onReturnPressed: modelData.act()
                Keys.onEnterPressed: modelData.act()
                Keys.onSpacePressed: modelData.act()
                Rectangle { anchors { fill: parent; margins: 1 } radius: 8; color: Kirigami.Theme.textColor; opacity: actionArea.pressed ? 0.05 : actionArea.containsMouse ? 0.08 : 0 }
                Rectangle { visible: action.activeFocus; anchors { fill: parent; margins: 1 } radius: 8; color: "transparent"; border { width: 2; color: Kirigami.Theme.highlightColor } }
                Kirigami.Icon { id: sign; roundToIconSize: false; source: action.modelData.icon; width: 17; height: 17; opacity: 0.85; anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter } }
                PC3.Label { anchors { left: sign.right; leftMargin: 12; right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter } text: action.modelData.text; textFormat: Text.PlainText; elide: Text.ElideRight; font.pixelSize: 13 }
                MouseArea { id: actionArea; anchors.fill: parent; hoverEnabled: true; onClicked: action.modelData.act() }
            }
        }
    }
}
