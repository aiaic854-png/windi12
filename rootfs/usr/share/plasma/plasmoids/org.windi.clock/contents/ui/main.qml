/*
    Windi Clock: the time in the taskbar; click it for notifications and a calendar.
    SPDX-License-Identifier: GPL-3.0-or-later
*/
import QtQuick
import QtQuick.Layouts
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.clock as PlasmaClock
import org.kde.plasma.components as PC3
import org.kde.notificationmanager as NotificationManager
import org.kde.kirigami as Kirigami
import org.kde.kcmutils as KCMUtils

PlasmoidItem {
    id: root
    readonly property bool vertical: Plasmoid.formFactor === PlasmaCore.Types.Vertical
    readonly property date now: clock.dateTime
    readonly property string timeText: Qt.formatTime(now, Qt.locale().timeFormat(Locale.ShortFormat))

    PlasmaClock.Clock { id: clock }

    NotificationManager.Settings { id: settings }
    Focus { id: focusTime; settings: settings }
    NotificationManager.Notifications {
        id: history
        showExpired: true
        showDismissed: true
        showJobs: true
        sortMode: NotificationManager.Notifications.SortByDate
        groupMode: NotificationManager.Notifications.GroupDisabled
        ignoreBlacklistDuringInhibition: true
        blacklistedDesktopEntries: settings.historyBlacklistedApplications.filter(name => name !== "@other")    // KDE leaves out apps it doesn't know
        blacklistedNotifyRcNames: settings.historyBlacklistedServices
        urgencies: NotificationManager.Notifications.CriticalUrgency | NotificationManager.Notifications.NormalUrgency
    }
    readonly property int unread: Math.min(99, history.unreadNotificationsCount)
    onExpandedChanged: open => {
        if (open) history.collapseAllGroups()
        else { for (let i = 0; i < history.count; i++) history.setData(history.index(i, 0), true, NotificationManager.Notifications.ReadRole); history.lastRead = new Date() }
    }

    Plasmoid.icon: "preferences-system-time"
    toolTipMainText: now.toLocaleDateString(Qt.locale(), Locale.LongFormat)
    toolTipSubText: unread > 0 ? i18np("%1 new notification", "%1 new notifications", unread) : ""
    switchWidth: 240; switchHeight: 240

    compactRepresentation: MouseArea {
        id: compact
        property bool wasExpanded: false
        implicitWidth: line.implicitWidth + 18
        Layout.minimumWidth: root.vertical ? 0 : implicitWidth
        Layout.maximumWidth: root.vertical ? Infinity : implicitWidth
        Layout.minimumHeight: root.vertical ? line.implicitHeight + 12 : 0
        hoverEnabled: true
        onPressed: wasExpanded = root.expanded
        onClicked: root.expanded = !wasExpanded
        Accessible.role: Accessible.Button
        Accessible.name: root.timeText + ", " + root.toolTipMainText
        Accessible.description: root.toolTipSubText
        Accessible.onPressAction: root.expanded = !root.expanded
        Rectangle {
            anchors { fill: parent; topMargin: root.vertical ? 0 : 4; bottomMargin: anchors.topMargin; leftMargin: 1; rightMargin: 1 }
            radius: 8
            color: Kirigami.Theme.textColor
            opacity: compact.pressed ? 0.06 : compact.containsMouse ? 0.10 : root.expanded ? 0.08 : 0
            Behavior on opacity { NumberAnimation { duration: 100 } }
        }
        GridLayout {
            id: line
            anchors.centerIn: parent
            flow: root.vertical ? GridLayout.TopToBottom : GridLayout.LeftToRight
            columnSpacing: 9; rowSpacing: 4
            Column {
                spacing: 0
                // on an upright taskbar "12:47 PM" is wider than the taskbar, so "PM" goes below, and the text shrinks to fit
                Text { anchors.right: root.vertical ? undefined : parent.right; width: root.vertical ? compact.width - 8 : undefined; text: root.vertical ? root.timeText.replace(/\s+/, "\n") : root.timeText
                       horizontalAlignment: root.vertical ? Text.AlignHCenter : Text.AlignRight; fontSizeMode: root.vertical ? Text.HorizontalFit : Text.FixedSize; minimumPixelSize: 7; color: Kirigami.Theme.textColor; font { family: Kirigami.Theme.defaultFont.family; pixelSize: root.vertical ? 11 : 13; weight: Font.Medium } }
                Text { anchors.right: root.vertical ? undefined : parent.right; visible: !root.vertical; text: root.now.toLocaleDateString(Qt.locale(), Locale.ShortFormat); color: Kirigami.Theme.textColor; opacity: 0.85; font { family: Kirigami.Theme.defaultFont.family; pixelSize: 11 } }
            }
            Rectangle {        // how long the focus time still takes
                visible: focusTime.running
                Layout.alignment: Qt.AlignCenter
                implicitWidth: remaining.implicitWidth + 14; implicitHeight: 20; radius: 10
                color: Qt.alpha(Kirigami.Theme.highlightColor, 0.16)
                Text { id: remaining; anchors.centerIn: parent; text: focusTime.text; color: Kirigami.Theme.textColor; font { family: Kirigami.Theme.defaultFont.family; pixelSize: 11; weight: Font.DemiBold; features: { "tnum": 1 } } }
            }
            Rectangle {
                visible: root.unread > 0
                Layout.alignment: Qt.AlignCenter
                implicitWidth: Math.max(18, count.implicitWidth + 10); implicitHeight: 18; radius: 9
                color: Kirigami.Theme.highlightColor
                Text { id: count; anchors.centerIn: parent; text: root.unread; color: Kirigami.Theme.highlightedTextColor; font { family: Kirigami.Theme.defaultFont.family; pixelSize: 11; weight: Font.DemiBold } }
            }
        }
    }

    fullRepresentation: ColumnLayout {
        id: panel
        Layout.minimumWidth: 372; Layout.maximumWidth: 372; Layout.preferredWidth: 372
        Layout.minimumHeight: implicitHeight; Layout.maximumHeight: implicitHeight; Layout.preferredHeight: implicitHeight
        spacing: 12

        // ---- notifications
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 10; Layout.rightMargin: 6; Layout.topMargin: 6
            PC3.Label { text: i18n("Notifications"); font { pixelSize: 15; weight: Font.DemiBold } Layout.fillWidth: true }
            PC3.ToolButton { visible: history.count > 0; text: i18n("Clear all"); onClicked: history.clear(NotificationManager.Notifications.ClearExpired) }
            PC3.ToolButton { icon.name: "configure-symbolic"; Accessible.name: i18n("Notification settings"); onClicked: { root.expanded = false; KCMUtils.KCMLauncher.openSystemSettings("kcm_notifications") } }
        }
        PC3.Label {
            visible: history.count === 0
            text: i18n("You're all caught up")
            opacity: 0.6; horizontalAlignment: Text.AlignHCenter
            Layout.fillWidth: true; Layout.topMargin: 6; Layout.bottomMargin: 10
        }
        ListView {
            id: list
            visible: history.count > 0
            Layout.fillWidth: true
            Layout.leftMargin: 6; Layout.rightMargin: 6
            // the calendar and the focus time below need 440; on a small or enlarged screen the list gets what is left
            readonly property int room: Math.max(72, Math.min(260, root.availableScreenRect.height - 440))
            Layout.preferredHeight: Math.min(contentHeight, room)
            clip: true
            spacing: 6
            boundsBehavior: Flickable.StopAtBounds
            model: root.expanded ? history : null
            readonly property bool scrolls: contentHeight > room
            PC3.ScrollBar.vertical: PC3.ScrollBar { id: bar; policy: list.scrolls ? PC3.ScrollBar.AsNeeded : PC3.ScrollBar.AlwaysOff }
            delegate: Rectangle {
                id: note
                required property var model
                required property int index
                readonly property bool job: model.type === NotificationManager.Notifications.JobType
                width: list.width - (list.scrolls ? bar.width + 2 : 0)        // next to the scroll bar, not under it
                height: body.implicitHeight + 20
                radius: 10
                color: Qt.alpha(Kirigami.Theme.textColor, noteArea.containsMouse ? 0.09 : 0.055)
                border { width: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.06) }
                MouseArea {
                    id: noteArea
                    anchors.fill: parent; hoverEnabled: true
                    onClicked: { if (note.model.hasDefaultAction && !note.model.expired) history.invokeDefaultAction(history.index(note.index, 0)); root.expanded = false }
                }
                RowLayout {
                    id: body
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 10 }
                    spacing: 10
                    Kirigami.Icon { roundToIconSize: false; source: note.model.applicationIconName || note.model.iconName || "preferences-desktop-notification-bell"; Layout.preferredWidth: 28; Layout.preferredHeight: 28; Layout.alignment: Qt.AlignTop }
                    ColumnLayout {
                        spacing: 1
                        Layout.fillWidth: true
                        RowLayout {
                            PC3.Label { text: note.model.applicationName ?? ""; textFormat: Text.PlainText; font.pixelSize: 11; opacity: 0.65; elide: Text.ElideRight; Layout.fillWidth: true }
                            PC3.Label { text: { const d = note.model.updated && !isNaN(note.model.updated) ? note.model.updated : note.model.created; return d.toDateString() === root.now.toDateString() ? Qt.formatTime(d, Qt.locale().timeFormat(Locale.ShortFormat)) : d.toLocaleDateString(Qt.locale(), Locale.ShortFormat) } font.pixelSize: 11; opacity: 0.65 }
                        }
                        PC3.Label { text: note.model.summary ?? ""; visible: text.length > 0; textFormat: Text.PlainText; font { pixelSize: 13; weight: Font.DemiBold } elide: Text.ElideRight; Layout.fillWidth: true }
                        PC3.Label { text: note.model.body ?? ""; visible: text.length > 0; textFormat: Text.StyledText; font.pixelSize: 12; opacity: 0.85; wrapMode: Text.Wrap; maximumLineCount: 3; elide: Text.ElideRight; Layout.fillWidth: true; onLinkActivated: link => Qt.openUrlExternally(link) }
                        PC3.ProgressBar { visible: note.job && note.model.jobState !== NotificationManager.Notifications.JobStateStopped; from: 0; to: 100; value: note.model.percentage ?? 0; Layout.fillWidth: true; Layout.topMargin: 4 }
                    }
                    PC3.ToolButton { visible: note.model.closable; opacity: noteArea.containsMouse || hovered || activeFocus ? 1 : 0; icon.name: "window-close-symbolic"; Accessible.name: i18n("Remove"); onClicked: history.close(history.index(note.index, 0)); Layout.preferredWidth: 26; Layout.preferredHeight: 26; Layout.alignment: Qt.AlignTop }
                }
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.leftMargin: 10; Layout.rightMargin: 10; implicitHeight: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.09) }
        Calendar { today: root.now; open: root.expanded; Layout.fillWidth: true; Layout.leftMargin: 8; Layout.rightMargin: 8 }

        // ---- focus time
        Rectangle { Layout.fillWidth: true; Layout.leftMargin: 10; Layout.rightMargin: 10; implicitHeight: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.09) }
        RowLayout {
            Layout.fillWidth: true; Layout.leftMargin: 14; Layout.rightMargin: 8; Layout.bottomMargin: 6
            spacing: 4
            ColumnLayout {
                spacing: 0
                Layout.fillWidth: true
                PC3.Label { text: focusTime.running ? i18n("Focus") + " · " + focusTime.text : i18n("Focus"); font { pixelSize: 13; weight: Font.DemiBold } Layout.fillWidth: true }
                PC3.Label { visible: !focusTime.running; text: i18n("Notifications wait until it's over"); font.pixelSize: 11; opacity: 0.65; elide: Text.ElideRight; Layout.fillWidth: true }
                Rectangle {
                    visible: focusTime.running
                    Layout.fillWidth: true; Layout.topMargin: 6; Layout.rightMargin: 12
                    implicitHeight: 5; radius: 2.5; color: Qt.alpha(Kirigami.Theme.textColor, 0.12)
                    Rectangle { width: parent.width * focusTime.part; height: 5; radius: 2.5; color: Kirigami.Theme.highlightColor }
                }
            }
            PC3.ToolButton { visible: !focusTime.running; icon.name: "list-remove-symbolic"; Accessible.name: i18n("Shorter"); enabled: focusTime.minutes > 5; onClicked: focusTime.longer(-5); Layout.preferredWidth: 30; Layout.preferredHeight: 30 }
            PC3.Label { visible: !focusTime.running; text: i18n("%1 min", focusTime.minutes); horizontalAlignment: Text.AlignHCenter; Layout.preferredWidth: 48; font.pixelSize: 12 }
            PC3.ToolButton { visible: !focusTime.running; icon.name: "list-add-symbolic"; Accessible.name: i18n("Longer"); enabled: focusTime.minutes < 120; onClicked: focusTime.longer(5); Layout.preferredWidth: 30; Layout.preferredHeight: 30 }
            PC3.Button { text: focusTime.running ? i18n("Stop") : i18n("Start"); highlighted: !focusTime.running; onClicked: focusTime.running ? focusTime.stop() : focusTime.start() }
        }
    }
}
