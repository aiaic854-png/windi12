/*
    The Start menu window: search, pinned apps, recent items, all apps, power.
    SPDX-License-Identifier: GPL-3.0-or-later
*/
import QtQuick
import QtQuick.Layouts
import QtCore
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.components as PC3
import org.kde.plasma.extras as PlasmaExtras
import org.kde.kirigami as Kirigami
import org.kde.coreaddons as KCoreAddons
import org.kde.kcmutils as KCMUtils

PlasmaCore.Dialog {
    id: win
    property Item applet
    property bool wasOpen: false

    objectName: "windiStartMenu"
    flags: Qt.WindowStaysOnTopHint
    location: PlasmaCore.Types.Floating
    type: PlasmaCore.Dialog.PopupMenu
    hideOnWindowDeactivate: true
    visualParent: null

    // clicking the button while the menu is open first closes it by taking the
    // focus away, so note the state before that happens
    property double closedAt: 0
    function rememberState() { wasOpen = visible || Date.now() - closedAt < 250 }

    function show(text) {
        view.reset(text)
        place()
        visible = true
        view.enter()
        requestActivate()
        view.focusSearch()
    }
    function close() { visible = false }
    function place() {
        const screen = applet.screenGeometry
        const free = applet.availableScreenRect          // relative to the screen
        const gap = 12
        // in the middle, or at the edge when the taskbar icons are on the left
        const left = Plasmoid.formFactor !== PlasmaCore.Types.Vertical && applet.mapToItem(null, 0, 0).x < 80
        x = Math.round(screen.x + free.x + (left ? gap : (free.width - width) / 2))
        if (Plasmoid.location === PlasmaCore.Types.TopEdge)
            y = screen.y + free.y + gap
        else
            y = screen.y + free.y + free.height - height - gap
    }
    onVisibleChanged: if (!visible) { closedAt = Date.now(); view.forgetEnter() }
    onActiveChanged: if (active && !view.searching) view.focusSearch()   // on a slow PC the focus comes late
    onWidthChanged: if (visible) place()
    onHeightChanged: if (visible) place()

    mainItem: FocusScope {
        id: view
        readonly property int menuWidth: 640
        readonly property int menuHeight: Math.min(720, win.applet ? win.applet.availableScreenRect.height - 40 : 720)
        property bool allApps: false
        readonly property bool searching: search.text.trim().length > 0
        onAllAppsChanged: focusSearch()        // the button that was pressed is gone now, and the keys with it

        Layout.minimumWidth: menuWidth;  Layout.maximumWidth: menuWidth
        Layout.minimumHeight: menuHeight; Layout.maximumHeight: menuHeight
        width: menuWidth; height: menuHeight
        focus: true

        function reset(text) { allApps = false; results.filter = "all"; search.text = text; pinned.positionViewAtBeginning() }
        function focusSearch() { search.forceActiveFocus() }
        function forgetEnter() { search.waiting = false }     // nothing may open after the menu was closed
        function searchWeb() { Qt.openUrlExternally("https://duckduckgo.com/?q=" + encodeURIComponent(search.text)); win.close() }
        // Search calls an app "applications:org.kde.kcalc.desktop", the list of pinned apps leaves out the
        // first part. Without this an app could be pinned twice.
        function bare(id) { return String(id).replace(/^applications:/, "") }
        property int pins: 0               // goes up when a pin changes, so that texts like "Unpin" follow
        function isPinned(id) { return pins >= 0 && pinnedModel.favorites.indexOf(bare(id)) >= 0 }
        function togglePin(id) { if (isPinned(id)) pinnedModel.removeFavorite(bare(id)); else pinnedModel.addFavorite(bare(id)); pins++ }
        function path(url) { return decodeURIComponent(String(url).replace("file://", "")) }
        function showInFolder(url) {
            // for the shell, and for dbus-send, which takes a comma as the start of the next file
            const quoted = "'" + url.replace(/'/g, "%27").replace(/,/g, "%2C") + "'"
            shell.run("dbus-send --session --print-reply --dest=org.freedesktop.FileManager1 /org/freedesktop/FileManager1 org.freedesktop.FileManager1.ShowItems array:string:" + quoted + " string:''")
            win.close()
        }
        function launch(model, row, action, arg) {
            if (model.trigger(row, action === undefined ? "" : action, arg === undefined ? null : arg)) win.close()
        }

        Keys.onEscapePressed: {
            if (searching) search.text = ""
            else if (letters.visible) letters.visible = false
            else if (allApps) allApps = false
            else win.close()
        }
        // typing always searches, also after moving to the apps with the arrow keys
        Keys.onPressed: event => {
            if (search.activeFocus || event.text.length === 0 || event.text.charCodeAt(0) < 33 || (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))) return
            search.forceActiveFocus(); search.insert(search.length, event.text); event.accepted = true
        }

        // the contents glide in when the menu opens
        transform: Translate { id: glide }
        ParallelAnimation {
            id: entrance
            NumberAnimation { target: glide; property: "y"; from: 28; to: 0; duration: 220; easing.type: Easing.OutCubic }
            NumberAnimation { target: view; property: "opacity"; from: 0; to: 1; duration: 160 }
        }
        function enter() { if (Kirigami.Units.longDuration > 1) entrance.restart(); else { glide.y = 0; opacity = 1 } }

        KCoreAddons.KUser { id: user }

        // ---- search box ------------------------------------------------------
        Rectangle {
            id: searchBox
            anchors { top: parent.top; left: parent.left; right: parent.right; margins: 24 }
            height: 42
            radius: height / 2
            color: Qt.alpha(Kirigami.Theme.textColor, 0.045)
            border.width: search.activeFocus ? 2 : 1
            border.color: search.activeFocus ? Qt.alpha(Kirigami.Theme.highlightColor, 0.9) : Qt.alpha(Kirigami.Theme.textColor, 0.12)

            Kirigami.Icon { roundToIconSize: false
                id: searchIcon
                source: "search"; width: 16; height: 16; opacity: 0.8
                anchors { left: parent.left; leftMargin: 14; verticalCenter: parent.verticalCenter }
            }
            TextInput {
                id: search
                anchors { left: searchIcon.right; right: parent.right; leftMargin: 10; rightMargin: 14; verticalCenter: parent.verticalCenter }
                color: Kirigami.Theme.textColor
                selectionColor: Kirigami.Theme.highlightColor
                selectedTextColor: Kirigami.Theme.highlightedTextColor
                font.pixelSize: 14
                clip: true
                focus: true
                activeFocusOnTab: true
                Accessible.role: Accessible.EditableText
                Accessible.name: hint.text
                // The list keeps showing the results of the previous letters for a moment (up to 250 ms
                // after the next search has begun). So keep track here: Enter must never open something
                // that belongs to older text, and must never be forgotten either.
                property bool started: false        // Plasma searches for the text that is in the box now
                property bool fresh: false          // ... for so long that the older results are gone
                property bool finished: false       // ... and has found everything
                property bool waiting: false        // Enter was pressed before the results were in
                // How often to look again before Enter searches the web instead. Not a time limit: the first
                // search loads a lot, and on a slow computer the menu itself stands still for seconds then.
                property int patience: 0
                onTextChanged: {
                    waiting = false; patience = 100; results.reset()
                    // Without the spaces around it: for "text " after "text" Plasma does not search again,
                    // and from then on it would never tell when a search has finished.
                    const words = text.trim()
                    if (words === runnerModel.query) return
                    started = fresh = finished = false; freshen.stop()
                    runnerModel.query = words
                }
                Connections {
                    target: runnerModel
                    function onQueryingChanged() { if (runnerModel.querying && !search.started) { search.started = true; freshen.restart() } }
                    // the older search can still end between the last letter and the start of the next search
                    function onQueryFinished() { if (search.started) { search.finished = true; if (search.waiting) search.go() } }
                }
                // the filters under the search box: search again, with other helpers. Plasma does nothing when it
                // gets the same words twice, so it has to see an empty box in between.
                function narrow() {
                    results.reset(); started = fresh = finished = false; freshen.stop()
                    runnerModel.runners = { all: [], apps: ["krunner_services"], settings: ["krunner_systemsettings"], files: ["baloosearch", "krunner_recentdocuments", "krunner_placesrunner", "locations"] }[results.filter]
                    if (runnerModel.query.length > 0) { runnerModel.query = ""; repeat.restart() }
                }
                Timer { id: repeat; interval: 60; onTriggered: runnerModel.query = search.text.trim() }
                Timer { id: freshen; interval: 450; onTriggered: search.fresh = true }
                Timer { running: search.waiting; interval: 100; repeat: true; onTriggered: { search.patience -= 1; search.go() } }
                Keys.onDownPressed: event => {
                    if (view.searching) results.down()
                    else if (view.allApps) { list.forceActiveFocus(); list.currentIndex = 0 }
                    else { pinned.forceActiveFocus(); pinned.currentIndex = 0 }
                }
                Keys.onUpPressed: if (view.searching) results.up()
                function go() {
                    if (!view.searching) { waiting = false; return }
                    if (results.web) { waiting = false; return view.searchWeb() }
                    const chosen = results.count > 0 && (results.row > 0 || finished || fresh)
                    waiting = !chosen && !finished && patience > 0
                    if (chosen) view.launch(results.source, results.row)
                    else if (!waiting) view.searchWeb()
                }
                Keys.onReturnPressed: go()
                Keys.onEnterPressed: go()
                Text {
                    id: hint
                    visible: search.text.length === 0
                    text: i18n("Search for apps, settings and files")
                    color: Kirigami.Theme.textColor; opacity: 0.55
                    font: search.font
                }
            }
        }

        // ---- home page -------------------------------------------------------
        Item {
            id: home
            anchors { top: searchBox.bottom; left: parent.left; right: parent.right; bottom: footer.top; topMargin: 18 }
            visible: !view.searching && !view.allApps

            SectionHeader {
                id: pinnedHeader
                anchors { top: parent.top; left: parent.left; right: parent.right }
                title: i18n("Pinned")
                button: i18n("All apps")
                onClicked: view.allApps = true
                Keys.onUpPressed: view.focusSearch()
                Keys.onDownPressed: pinned.forceActiveFocus()
            }
            GridView {
                id: pinned
                anchors { top: pinnedHeader.bottom; left: parent.left; leftMargin: 26; topMargin: 8 }
                width: view.menuWidth - 52
                // three rows, or as many as leave room for "Recommended" on a small screen
                height: cellHeight * Math.min(Math.ceil(count / 6), Math.max(1, Math.min(3, Math.floor((home.height - 170) / cellHeight))))
                cellWidth: Math.floor(width / 6)
                cellHeight: 94
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: pinnedModel
                currentIndex: -1
                keyNavigationEnabled: true
                activeFocusOnTab: true
                onActiveFocusChanged: currentIndex = activeFocus ? Math.max(0, currentIndex) : -1
                // dragging an app to another place
                property int carried: -1
                moveDisplaced: Transition { NumberAnimation { properties: "x,y"; duration: 170; easing.type: Easing.OutCubic } }
                function carry(x, y) {
                    ghost.x = x - ghost.width / 2; ghost.y = y - contentY - ghost.height / 2
                    const to = indexAt(Math.max(1, Math.min(width - 1, x)), Math.max(1, Math.min(contentHeight - 1, y)))
                    if (carried >= 0 && to >= 0 && to !== carried) { pinnedModel.moveRow(carried, to); carried = to }
                }
                Kirigami.Icon { id: ghost; roundToIconSize: false; parent: pinned; visible: pinned.carried >= 0; width: 50; height: 50; z: 5; opacity: 0.95 }
                Keys.onUpPressed: event => { if (currentIndex < 6) view.focusSearch(); else event.accepted = false }
                Keys.onDownPressed: event => { if (currentIndex + 6 >= count && recent.count > 0) recent.forceActiveFocus(); else event.accepted = false }
                Keys.onReturnPressed: view.launch(pinnedModel, currentIndex)
                Keys.onEnterPressed: view.launch(pinnedModel, currentIndex)
                delegate: AppTile {
                    width: pinned.cellWidth; height: pinned.cellHeight
                    selected: GridView.isCurrentItem && pinned.activeFocus
                    movable: true
                    lifted: pinned.carried === index
                    onPicked: { ghost.source = model.decoration; pinned.carried = index }
                    onCarried: (px, py) => pinned.carry(x + px, y + py)
                    onDropped: pinned.carried = -1
                    onTriggered: view.launch(pinnedModel, index)
                    onMenuRequested: (x, y) => contextMenu.openFor(this, model, pinnedModel, index, x, y)
                }
            }

            SectionHeader {
                id: recentHeader
                anchors { top: pinned.bottom; left: parent.left; right: parent.right; topMargin: 14 }
                title: i18n("Recommended")
            }
            GridView {
                id: recent
                anchors { top: recentHeader.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: 30; rightMargin: 30; topMargin: 6 }
                cellWidth: Math.floor(width / 2)
                cellHeight: 54
                clip: true
                interactive: false
                model: recentModel
                currentIndex: -1
                keyNavigationEnabled: true
                activeFocusOnTab: count > 0
                // the ones that don't fit are not shown, so the keys must not go there either
                readonly property int room: 2 * Math.floor(height / cellHeight)
                onActiveFocusChanged: currentIndex = activeFocus ? Math.max(0, currentIndex) : -1
                Keys.onUpPressed: event => { if (currentIndex < 2) pinned.forceActiveFocus(); else event.accepted = false }
                Keys.onDownPressed: event => event.accepted = currentIndex + 2 >= room
                Keys.onRightPressed: event => event.accepted = currentIndex + 1 >= room
                Keys.onReturnPressed: view.launch(recentModel, currentIndex)
                Keys.onEnterPressed: view.launch(recentModel, currentIndex)
                delegate: ResultRow {
                    width: recent.cellWidth; height: recent.cellHeight
                    selected: GridView.isCurrentItem && recent.activeFocus
                    visible: y + height <= recent.height
                    onTriggered: view.launch(recentModel, index)
                    onMenuRequested: (x, y) => contextMenu.openFor(this, model, recentModel, index, x, y)
                }
                PC3.Label {
                    visible: recent.count === 0
                    width: parent.width - 20; x: 10; y: 12
                    wrapMode: Text.WordWrap
                    opacity: 0.65
                    text: i18n("Files and apps you use will show up here.")
                }
            }
        }

        // ---- all apps --------------------------------------------------------
        Item {
            anchors.fill: home
            visible: !view.searching && view.allApps

            SectionHeader {
                id: allHeader
                anchors { top: parent.top; left: parent.left; right: parent.right }
                title: i18n("All apps")
                button: i18n("Back"); back: true
                onClicked: view.allApps = false
            }
            PC3.ScrollView {
                visible: !letters.visible
                anchors { top: allHeader.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: 26; rightMargin: 16; topMargin: 8 }
                ListView {
                    id: list
                    clip: true
                    currentIndex: -1
                    model: appsModel.count > 0 ? appsModel.modelForRow(0) : null
                    boundsBehavior: Flickable.StopAtBounds
                    section.property: "group"
                    section.delegate: Item {
                        id: letter
                        required property string section
                        width: 52; height: 36
                        Accessible.role: Accessible.Button
                        Accessible.name: i18n("%1: choose a letter", section)
                        Accessible.onPressAction: letters.visible = true
                        Rectangle { anchors { fill: parent; margins: 2 } radius: 8; color: Kirigami.Theme.textColor; opacity: letterArea.containsMouse ? 0.08 : 0 }
                        PC3.Label { x: 12; anchors.verticalCenter: parent.verticalCenter; text: letter.section; font.weight: Font.DemiBold; opacity: 0.8 }
                        MouseArea { id: letterArea; anchors.fill: parent; hoverEnabled: true; onClicked: letters.visible = true }
                    }
                    Keys.onUpPressed: event => { if (currentIndex < 1) view.focusSearch(); else event.accepted = false }
                    Keys.onReturnPressed: view.launch(model, currentIndex)
                    Keys.onEnterPressed: view.launch(model, currentIndex)
                    delegate: ResultRow {
                        width: list.width - 12; height: 42
                        compact: true
                        selected: ListView.isCurrentItem && list.activeFocus
                        onTriggered: view.launch(list.model, index)
                        onMenuRequested: (x, y) => contextMenu.openFor(this, model, list.model, index, x, y)
                    }
                }
            }
        }

        // the alphabet, to jump through a long list of apps
        Grid {
            id: letters
            anchors { horizontalCenter: home.horizontalCenter; top: home.top; topMargin: 64 }
            visible: false
            opacity: visible ? 1 : 0
            columns: 6; spacing: 10
            Connections { target: view; function onAllAppsChanged() { letters.visible = false } function onSearchingChanged() { letters.visible = false } }
            Repeater {
                model: list.model ? list.model.sections : null
                Rectangle {
                    id: key
                    required property var model
                    width: 64; height: 52; radius: 12
                    color: Qt.alpha(keyArea.containsMouse ? Kirigami.Theme.highlightColor : Kirigami.Theme.textColor, keyArea.containsMouse ? 0.9 : 0.05)
                    border { width: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.08) }
                    Accessible.role: Accessible.Button
                    Accessible.name: model.section
                    Accessible.onPressAction: jump()
                    function jump() { letters.visible = false; list.positionViewAtIndex(model.firstIndex, ListView.Beginning) }
                    PC3.Label { anchors.centerIn: parent; text: key.model.section; font { pixelSize: 18; weight: Font.DemiBold } color: keyArea.containsMouse ? Kirigami.Theme.highlightedTextColor : Kirigami.Theme.textColor }
                    MouseArea { id: keyArea; anchors.fill: parent; hoverEnabled: true; onClicked: key.jump() }
                }
            }
        }

        // ---- search results --------------------------------------------------
        SearchPage {
            id: results
            anchors { fill: home; topMargin: -4 }
            visible: view.searching
            source: runnerModel.count > 0 ? runnerModel.modelForRow(0) : null
            words: search.text.trim()
            isPinned: view.isPinned
            onFilterChanged: { search.narrow(); view.focusSearch() }
            onOpened: row => view.launch(source, row)
            onActed: (row, action, argument) => view.launch(source, row, action, argument)
            onSearchedWeb: view.searchWeb()
            onPinned: id => view.togglePin(id)
            onPinnedToTaskbar: file => containmentInterface.addLauncher(win.applet, 2, view.path(file))
            onShown: url => view.showInFolder(url)
            onMenuRequested: (item, m, index, x, y) => contextMenu.openFor(item, m, source, index, x, y)
        }

        // ---- user and power --------------------------------------------------
        Rectangle {
            id: footer
            // reaches over the pop-up's inner margin, up to its hairline
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom
                      leftMargin: 1 - win.margins.left; rightMargin: 1 - win.margins.right; bottomMargin: 1 - win.margins.bottom }
            height: 62
            color: Qt.alpha(Kirigami.Theme.textColor, 0.035)
            bottomLeftRadius: 11; bottomRightRadius: 11
            Rectangle { width: parent.width; height: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.09) }

            FooterButton {
                anchors { left: parent.left; leftMargin: 40; verticalCenter: parent.verticalCenter }
                text: user.fullName || user.loginName
                iconSource: user.faceIconUrl.toString() || "user-identity"
                round: true
                onClicked: { KCMUtils.KCMLauncher.openSystemSettings("kcm_users"); win.close() }
            }
            Row {   // the folders people open most
                anchors { right: powerButton.left; rightMargin: 4; verticalCenter: parent.verticalCenter }
                Repeater {
                    model: [["folder-documents-symbolic", i18n("Documents"), StandardPaths.DocumentsLocation], ["folder-download-symbolic", i18n("Downloads"), StandardPaths.DownloadLocation],
                            ["folder-pictures-symbolic", i18n("Pictures"), StandardPaths.PicturesLocation], ["configure-symbolic", i18n("Settings"), -1]]
                    FooterButton {
                        required property var modelData
                        iconSource: modelData[0]; tip: modelData[1]
                        onClicked: { if (modelData[2] < 0) KCMUtils.KCMLauncher.openSystemSettings("kcm_landingpage"); else Qt.openUrlExternally(StandardPaths.writableLocation(modelData[2])); win.close() }
                    }
                }
            }
            FooterButton {
                id: powerButton
                anchors { right: parent.right; rightMargin: 40; verticalCenter: parent.verticalCenter }
                iconSource: "system-shutdown-symbolic"
                tip: i18n("Power")
                onClicked: powerMenu.open(0, 0)
            }
        }

        PlasmaExtras.Menu {
            id: powerMenu
            visualParent: powerButton
            placement: PlasmaExtras.Menu.TopPosedLeftAlignedPopup
        }
        Instantiator {
            // keep the menu short and in the order people expect
            model: systemModel
            delegate: PlasmaExtras.MenuItem {
                readonly property bool wanted: ["lock-screen", "logout", "suspend", "hibernate", "reboot", "shutdown"].indexOf(model.favoriteId) >= 0
                text: model.display
                icon: model.decoration
                visible: wanted
                onClicked: { win.close(); systemModel.trigger(index, "", null) }
            }
            onObjectAdded: (i, item) => powerMenu.addMenuItem(item)
            onObjectRemoved: (i, item) => powerMenu.removeMenuItem(item)
        }

        PlasmaExtras.Menu {
            id: contextMenu
            property var entry: ({})
            property var source: null
            property int row: -1
            readonly property bool app: /\.desktop$/.test(entry.id ?? "") || /\.desktop$/.test(entry.file ?? "")
            readonly property bool pinnedAlready: !!entry.id && view.isPinned(entry.id)

            function openFor(item, m, model, index, x, y) {
                entry = { id: m.favoriteId ?? "", name: m.display, url: m.url ? m.url.toString() : "", file: m.url ? view.path(m.url) : "" }
                source = model; row = index
                if (!entry.id && !entry.url) return
                visualParent = item
                open(x, y)
            }
            PlasmaExtras.MenuItem {
                text: i18n("Open"); icon: "system-run"
                onClicked: view.launch(contextMenu.source, contextMenu.row)
            }
            PlasmaExtras.MenuItem {
                text: contextMenu.pinnedAlready ? i18n("Unpin from Start") : i18n("Pin to Start")
                icon: contextMenu.pinnedAlready ? "window-unpin" : "window-pin"
                visible: contextMenu.app && (contextMenu.entry.id ?? "") !== ""
                onClicked: view.togglePin(contextMenu.entry.id)
            }
            PlasmaExtras.MenuItem {
                text: i18n("Pin to taskbar"); icon: "window-pin"
                visible: (contextMenu.entry.file ?? "").endsWith(".desktop")
                onClicked: containmentInterface.addLauncher(win.applet, 2, contextMenu.entry.file)   // 2 = task manager
            }
            PlasmaExtras.MenuItem {
                text: i18n("Show in folder"); icon: "folder-open-symbolic"
                visible: !contextMenu.app && (contextMenu.entry.url ?? "").startsWith("file:")
                onClicked: view.showInFolder(contextMenu.entry.url)
            }
            PlasmaExtras.MenuItem {
                text: i18n("Remove from this list"); icon: "edit-delete-remove-symbolic"
                visible: contextMenu.source === recentModel
                onClicked: recentModel.trigger(contextMenu.row, "forget", null)
            }
        }
    }
}
