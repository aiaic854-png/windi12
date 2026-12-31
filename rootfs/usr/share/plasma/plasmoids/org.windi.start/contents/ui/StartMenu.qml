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

        Layout.minimumWidth: menuWidth;  Layout.maximumWidth: menuWidth
        Layout.minimumHeight: menuHeight; Layout.maximumHeight: menuHeight
        width: menuWidth; height: menuHeight
        focus: true

        function reset(text) { allApps = false; search.text = text; pinned.positionViewAtBeginning() }
        function focusSearch() { search.forceActiveFocus() }
        function forgetEnter() { search.waiting = false }     // nothing may open after the menu was closed
        function searchWeb() { Qt.openUrlExternally("https://duckduckgo.com/?q=" + encodeURIComponent(search.text)); win.close() }
        function launch(model, row, action, arg) {
            if (model.trigger(row, action === undefined ? "" : action, arg === undefined ? null : arg)) win.close()
        }

        Keys.onEscapePressed: {
            if (searching) search.text = ""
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
                    waiting = false; patience = 100; results.currentIndex = 0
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
                Timer { id: freshen; interval: 450; onTriggered: search.fresh = true }
                Timer { running: search.waiting; interval: 100; repeat: true; onTriggered: { search.patience -= 1; search.go() } }
                Keys.onDownPressed: event => {
                    if (view.searching) results.incrementCurrentIndex()
                    else if (view.allApps) { list.forceActiveFocus(); list.currentIndex = 0 }
                    else { pinned.forceActiveFocus(); pinned.currentIndex = 0 }
                }
                Keys.onUpPressed: if (view.searching) results.decrementCurrentIndex()
                function go() {
                    if (!view.searching) { waiting = false; return }
                    const chosen = results.count > 0 && (results.currentIndex > 0 || finished || fresh)
                    waiting = !chosen && !finished && patience > 0
                    if (chosen) view.launch(results.model, Math.max(0, results.currentIndex))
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
                onActiveFocusChanged: if (!activeFocus) currentIndex = -1
                Keys.onUpPressed: event => { if (currentIndex < 6) view.focusSearch(); else event.accepted = false }
                Keys.onReturnPressed: view.launch(pinnedModel, currentIndex)
                Keys.onEnterPressed: view.launch(pinnedModel, currentIndex)
                delegate: AppTile {
                    width: pinned.cellWidth; height: pinned.cellHeight
                    selected: GridView.isCurrentItem && pinned.activeFocus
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
                delegate: ResultRow {
                    width: recent.cellWidth; height: recent.cellHeight
                    visible: y + height <= recent.height
                    onTriggered: view.launch(recentModel, index)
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
                anchors { top: allHeader.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: 26; rightMargin: 16; topMargin: 8 }
                ListView {
                    id: list
                    clip: true
                    currentIndex: -1
                    model: appsModel.count > 0 ? appsModel.modelForRow(0) : null
                    boundsBehavior: Flickable.StopAtBounds
                    section.property: "group"
                    section.delegate: PC3.Label {
                        required property string section
                        text: section; leftPadding: 12; height: 34
                        verticalAlignment: Text.AlignVCenter; font.weight: Font.DemiBold; opacity: 0.8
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

        // ---- search results --------------------------------------------------
        PC3.ScrollView {
            anchors { fill: home; leftMargin: 26; rightMargin: 16 }
            visible: view.searching
            ListView {
                id: results
                clip: true
                model: runnerModel.count > 0 ? runnerModel.modelForRow(0) : null
                boundsBehavior: Flickable.StopAtBounds
                section.property: "group"
                section.delegate: PC3.Label {
                    required property string section
                    text: section; leftPadding: 12; height: 34
                    verticalAlignment: Text.AlignVCenter; font.weight: Font.DemiBold; opacity: 0.8
                }
                delegate: ResultRow {
                    width: results.width - 12; height: 52
                    selected: ListView.isCurrentItem
                    onTriggered: view.launch(results.model, index)
                    onMenuRequested: (x, y) => contextMenu.openFor(this, model, results.model, index, x, y)
                }
                footer: ResultRow {
                    width: results.width - 12; height: 52
                    model: ({ display: i18n("Search the web for “%1”", search.text), description: i18n("Opens your browser"), decoration: "applications-internet" }); index: -1
                    selected: results.count === 0
                    onTriggered: view.searchWeb()
                }
            }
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
            readonly property bool pinnedAlready: !!entry.id && pinnedModel.isFavorite(entry.id)

            function openFor(item, m, model, index, x, y) {
                entry = { id: m.favoriteId, name: m.display, file: m.url ? m.url.toString().replace("file://", "") : "" }
                source = model; row = index
                if (!entry.id) return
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
                onClicked: contextMenu.pinnedAlready ? pinnedModel.removeFavorite(contextMenu.entry.id)
                                                     : pinnedModel.addFavorite(contextMenu.entry.id)
            }
            PlasmaExtras.MenuItem {
                text: i18n("Pin to taskbar"); icon: "window-pin"
                visible: (contextMenu.entry.file ?? "").endsWith(".desktop")
                onClicked: containmentInterface.addLauncher(Plasmoid, 2, contextMenu.entry.file)   // 2 = task manager
            }
        }
    }
}
