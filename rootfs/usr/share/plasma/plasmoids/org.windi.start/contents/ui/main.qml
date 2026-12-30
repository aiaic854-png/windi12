/*
    Windi Start: start button, search box, task view button and Start menu.
    SPDX-License-Identifier: GPL-3.0-or-later
*/
import QtQuick
import QtQuick.Layouts
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.plasma5support as P5Support
import org.kde.plasma.private.kicker as Kicker

PlasmoidItem {
    id: root

    readonly property bool vertical: Plasmoid.formFactor === PlasmaCore.Types.Vertical

    // the panel buttons are the whole applet; the menu is its own window so it
    // can sit in the middle of the screen instead of over the button
    preferredRepresentation: fullRepresentation
    fullRepresentation: panelButtons
    Plasmoid.constraintHints: Plasmoid.CanFillArea

    function openMenu(text) {
        menu.show(text)
    }
    function toggleMenu() {
        if (menu.visible) menu.close(); else menu.show("")
    }

    Connections {
        target: Plasmoid
        function onActivated() { root.toggleMenu() }   // the Windows/Meta key
    }

    Kicker.SimpleFavoritesModel {
        id: pinnedModel
        property bool ready: false
        onFavoritesChanged: if (ready) Plasmoid.configuration.pinned = favorites
        Component.onCompleted: { favorites = Plasmoid.configuration.pinned; ready = true }
    }
    Kicker.RootModel {
        id: appsModel
        autoPopulate: false
        appletInterface: root
        appNameFormat: 0
        flat: true
        sorted: true
        showSeparators: false
        showAllApps: true
        showAllAppsCategorized: false
        showTopLevelItems: false
        showRecentApps: false
        showRecentDocs: false
        showPowerSession: false
        Component.onCompleted: refresh()
    }
    Kicker.RecentUsageModel { id: recentModel; ordering: 0 }
    Kicker.SystemModel { id: systemModel }
    Kicker.RunnerModel {
        id: runnerModel
        appletInterface: root
        favoritesModel: pinnedModel
        mergeResults: true
    }
    Kicker.ContainmentInterface { id: containmentInterface }

    P5Support.DataSource {
        id: shell
        engine: "executable"
        onNewData: source => disconnectSource(source)
        function run(cmd) { connectSource(cmd) }
    }
    function taskView() {
        shell.run("dbus-send --session --type=method_call --dest=org.kde.kglobalaccel /component/kwin org.kde.kglobalaccel.Component.invokeShortcut string:Overview")
    }

    StartMenu { id: menu; applet: root }

    Component {
        id: panelButtons

        GridLayout {
            flow: root.vertical ? GridLayout.TopToBottom : GridLayout.LeftToRight
            columnSpacing: 0; rowSpacing: 0
            Layout.minimumWidth: root.vertical ? 0 : implicitWidth
            Layout.maximumWidth: root.vertical ? Infinity : implicitWidth
            Layout.minimumHeight: root.vertical ? implicitHeight : 0
            Layout.maximumHeight: root.vertical ? implicitHeight : Infinity

            PanelButton {
                iconSource: "windi-logo"; iconSize: 26
                active: menu.visible
                tip: i18n("Start")
                onPressed: menu.rememberState()
                onClicked: if (!menu.wasOpen) root.openMenu("")
            }
            SearchPill {
                visible: Plasmoid.configuration.showSearch && !root.vertical
                onPressed: menu.rememberState()
                onClicked: if (!menu.wasOpen) root.openMenu("")
            }
            PanelButton {
                visible: Plasmoid.configuration.showSearch && root.vertical
                iconSource: "search"; tip: i18n("Search")
                onPressed: menu.rememberState()
                onClicked: if (!menu.wasOpen) root.openMenu("")
            }
            PanelButton {
                visible: Plasmoid.configuration.showTaskView
                iconSource: "windi-taskview"
                tip: i18n("Task View")
                onClicked: root.taskView()
            }
        }
    }
}
