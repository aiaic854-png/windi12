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
        // Do not disturb may be on already. If it lasts longer than the focus time, leave it alone.
        const until = quietUntil()
        Plasmoid.configuration.focusBefore = until > now ? until : 0
        Plasmoid.configuration.focusQuiet = until < end
        if (until < end) { settings.notificationsInhibitedUntil = new Date(end); settings.save() }
    }
    function quietUntil() { const t = settings.notificationsInhibitedUntil.getTime(); return isNaN(t) ? 0 : t }
    function stop() {
        const mine = Plasmoid.configuration.focusQuiet && Math.abs(quietUntil() - end) < 2000       // not changed by hand meanwhile
        const before = Plasmoid.configuration.focusBefore
        end = 0; Plasmoid.configuration.focusEnd = 0
        if (mine) { settings.notificationsInhibitedUntil = before > Date.now() ? new Date(before) : undefined; settings.save() }
        Plasmoid.configuration.focusQuiet = false
    }
    function finish() {
        const late = Date.now() - end > 60000          // the PC was off or asleep when it ended
        stop()
        if (late) return
        shell.connectSource("sleep 0.5; notify-send -a " + quoted(i18n("Clock")) + " -i preferences-system-time " + quoted(i18n("Focus time is over")) + " " + quoted(i18n("Well done. Time for a break."))
            + "; pw-play /usr/share/sounds/ocean/stereo/completion-success.oga")
    }
    // for the shell: a translation may contain an apostrophe or a $
    function quoted(text) { return "'" + text.replace(/'/g, "'\\''") + "'" }
    property Timer tick: Timer { interval: 1000; repeat: true; triggeredOnStart: true; running: focus.running; onTriggered: { focus.now = Date.now(); if (focus.now >= focus.end) focus.finish() } }
    property P5Support.DataSource shell: P5Support.DataSource { engine: "executable"; onNewData: source => disconnectSource(source) }
}
