import QtQuick
import org.kde.plasma.plasmoid
import org.kde.plasma.plasma5support as P5Support

// A quiet stretch of work: notifications wait until it is over. The end is written down, so it
// survives a restart of the taskbar.
QtObject {
    id: focus
    required property var settings         // KDE's notification settings
    property int minutes: Plasmoid.configuration.focusMinutes
    property double end: Plasmoid.configuration.focusEnd
    property double now: Date.now()
    readonly property bool running: end > 0
    readonly property int left: running ? Math.max(0, Math.ceil((end - now) / 1000)) : 0      // seconds
    readonly property real part: running ? Math.min(1, left / (minutes * 60)) : 0
    readonly property string text: Math.floor(left / 60) + ":" + String(left % 60).padStart(2, "0")

    function longer(by) { minutes = Math.max(5, Math.min(120, minutes + by)); Plasmoid.configuration.focusMinutes = minutes }
    function start() {
        now = Date.now(); end = now + minutes * 60000
        Plasmoid.configuration.focusEnd = end
        const until = settings.notificationsInhibitedUntil
        const already = !isNaN(until.getTime()) && until.getTime() > now
        Plasmoid.configuration.focusQuiet = !already
        if (!already) { settings.notificationsInhibitedUntil = new Date(end); settings.save() }
    }
    function stop() {
        end = 0; Plasmoid.configuration.focusEnd = 0
        if (Plasmoid.configuration.focusQuiet) { settings.notificationsInhibitedUntil = undefined; settings.save() }
        Plasmoid.configuration.focusQuiet = false
    }
    function finish() {
        const late = Date.now() - end > 60000          // the PC was off or asleep when it ended
        stop()
        if (late) return
        shell.connectSource("sh -c 'sleep 0.5; notify-send -a \"" + i18n("Clock") + "\" -i preferences-system-time \"" + i18n("Focus time is over") + "\" \"" + i18n("Well done. Time for a break.") + "\"; pw-play /usr/share/sounds/ocean/stereo/completion-success.oga'")
    }
    property Timer tick: Timer { interval: 1000; repeat: true; triggeredOnStart: true; running: focus.running; onTriggered: { focus.now = Date.now(); if (focus.now >= focus.end) focus.finish() } }
    property P5Support.DataSource shell: P5Support.DataSource { engine: "executable"; onNewData: source => disconnectSource(source) }
}
