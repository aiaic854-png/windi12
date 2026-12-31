/*
    Snap Layouts: pick a place for a window from a small map of the screen, then pick the
    windows for the places that are left.
    SPDX-License-Identifier: GPL-3.0-or-later

    Three ways in:  Win+Z            the map opens at the window, and the keyboard works in it
                    Maximize button  rest the mouse on it (frame/frame.cpp calls the shortcut)
                    drag a window    the map waits at the top of the screen
*/
import QtQuick
import org.kde.kwin
import org.kde.kirigami as Kirigami

Item {
    id: root

    // Every layout is a list of places: x, y, width, height as parts of the screen
    readonly property var layouts: [
        [[0, 0, .5, 1], [.5, 0, .5, 1]],
        [[0, 0, .64, 1], [.64, 0, .36, 1]],
        [[0, 0, 1/3, 1], [1/3, 0, 1/3, 1], [2/3, 0, 1/3, 1]],
        [[0, 0, .5, 1], [.5, 0, .5, .5], [.5, .5, .5, .5]],
        [[0, 0, .5, .5], [.5, 0, .5, .5], [0, .5, .5, .5], [.5, .5, .5, .5]],
        [[0, 0, .25, 1], [.25, 0, .5, 1], [.75, 0, .25, 1]]
    ]
    property string mode: ""              // "", "keys", "button" or "drag"
    property var target: null             // the window that is looking for a place
    property var screen: null             // where the map is, and where the window will go
    readonly property bool upright: screen !== null && screen.geometry.height > screen.geometry.width
    property var hot: null                // {layout, zone} under the mouse or chosen with the keys
    property var group: null              // {output, desktop, layout, members: [{window, zone}]}: windows that were placed together
    property var places: []               // zones of the group that still have no window
    property var earlier: ({})            // window ID: its size before it was snapped, and where it was put
    property var own: ({})                // window ID: its size when it last stood free

    // ---- where things go -----------------------------------------------------
    function zoneOf(at) { return layouts[at.layout][at.zone] }
    function area(output, desktop) { return Workspace.clientArea(Workspace.MaximizeArea, output, desktop) }
    // on a screen that stands upright the places lie on top of each other
    function turned(zone, tall) { return tall ? [zone[1], zone[0], zone[3], zone[2]] : zone }
    function rectFor(zone, a) {
        const z = turned(zone, a.height > a.width)
        const left = Math.round(a.x + z[0] * a.width), top = Math.round(a.y + z[1] * a.height)
        return Qt.rect(left, top, Math.round(a.x + (z[0] + z[2]) * a.width) - left, Math.round(a.y + (z[1] + z[3]) * a.height) - top)
    }
    function snappable(w) { return w && !w.deleted && w.normalWindow && w.moveable && w.resizeable && !w.fullScreen }
    function same(a, b, by = 3) { return Math.abs(a.x - b.x) < by && Math.abs(a.y - b.y) < by && Math.abs(a.width - b.width) < by && Math.abs(a.height - b.height) < by }

    function put(w, rect) {
        const id = String(w.internalId)
        if (!earlier[id]) {
            // a program that started full size has no size of its own yet
            const a = area(w.output, Workspace.currentDesktop), big = w.maximizeMode !== 0 || w.tile
            earlier[id] = Object.assign({}, own[id] ?? (big ? { width: Math.round(a.width * .62), height: Math.round(a.height * .7) } : { width: w.width, height: w.height }))
        }
        if (w.minimized) w.minimized = false
        w.setMaximize(false, false)
        if (w.tile) w.tile = null
        w.frameGeometry = rect
        earlier[id].rect = rect
    }
    function choose(at) {
        const w = target, on = screen, a = area(on, Workspace.currentDesktop)
        close()
        if (!snappable(w)) return
        put(w, rectFor(zoneOf(at), a))
        group = { output: on, desktop: Workspace.currentDesktop, layout: at.layout, members: [{ window: w, zone: at.zone }] }
        places = layouts[at.layout].map((z, i) => i).filter(i => i !== at.zone)
        Workspace.activeWindow = w
        offer.next()
    }

    // ---- the map -------------------------------------------------------------
    function open(how, w) {
        if (!snappable(w)) return
        offer.stop()
        target = w; screen = w.output; mode = how; hot = how === "keys" ? { layout: 0, zone: 0 } : null
    }
    function close() {
        if (mode === "") return
        mode = ""; hot = null; digits.layout = -1
        Workspace.hideOutline()
    }
    onHotChanged: if (hot && target) Workspace.showOutline(rectFor(zoneOf(hot), area(screen, Workspace.currentDesktop))); else Workspace.hideOutline()

    ShortcutHandler {
        name: "Windi Snap Layouts"; text: i18n("Snap Layouts"); sequence: "Meta+Z"
        onActivated: if (root.mode === "keys") root.close(); else root.open("keys", Workspace.activeWindow)
    }
    ShortcutHandler {
        name: "Windi Snap Layouts at the button"; text: i18n("Snap Layouts at the Maximize button"); sequence: ""
        onActivated: {
            const w = Workspace.windowAt(Workspace.cursorPos, 1)[0]
            if (root.mode === "" && w) root.open("button", w)
        }
    }

    // ---- Win+Up and Win+Down ---------------------------------------------------
    // One step at a time, as people know it: full size, normal, put away. A window at the side
    // of the screen goes to the upper or lower corner.
    // (KWin's own shortcuts for the corners mix with whatever was pressed a second before.)
    readonly property var sides: ({ left: [0, 0, .5, 1], right: [.5, 0, .5, 1], topleft: [0, 0, .5, .5], topright: [.5, 0, .5, .5], bottomleft: [0, .5, .5, .5], bottomright: [.5, .5, .5, .5] })
    readonly property var bigger: ({ left: "topleft", right: "topright", bottomleft: "left", bottomright: "right" })
    readonly property var smaller: ({ left: "bottomleft", right: "bottomright", topleft: "left", topright: "right" })
    property var away: null               // the window Win+Down put away a moment ago: Win+Up brings it back
    function step(w, way) {      // true when the window stood at a side and has moved
        const a = area(w.output, Workspace.currentDesktop)
        for (const s in sides) if (w.maximizeMode === 0 && same(rectFor(sides[s], a), w.frameGeometry, 30)) {
            if (way[s] && snappable(w)) { put(w, rectFor(sides[way[s]], a)); return true }
            return false
        }
        return false
    }
    ShortcutHandler {
        name: "Windi Window Up"; text: i18n("Make the Window Bigger"); sequence: "Meta+Up"
        onActivated: {
            const w = Workspace.activeWindow, last = root.away
            root.away = null
            if (last && last.window && last.window.minimized && Date.now() - last.at < 5000) { last.window.minimized = false; Workspace.activeWindow = last.window; return }
            if (w && w.normalWindow && !root.step(w, root.bigger) && w.maximizable) w.setMaximize(true, true)
        }
    }
    ShortcutHandler {
        name: "Windi Window Down"; text: i18n("Make the Window Smaller or Put It Away"); sequence: "Meta+Down"
        onActivated: {
            const w = Workspace.activeWindow
            if (!w || !w.normalWindow || root.step(w, root.smaller)) return
            if (w.maximizeMode === 3) w.setMaximize(false, false)       // 3 = in both directions
            else if (w.minimizable) { root.away = { window: w, at: Date.now() }; w.minimized = true }
        }
    }

    Connections {
        target: Workspace
        function onCursorPosChanged() {
            const p = Workspace.cursorPos
            if (!root.map) return
            if (root.mode === "drag") {
                // the window was carried to another screen: the map comes along
                const there = Workspace.screenAt(p)
                if (there && there !== root.screen) { root.hot = null; root.screen = there; root.map.place() }
                root.map.reach(p);
                root.hot = root.map.at(p)
            }
            else if (root.mode === "button") { if (root.map.near(p)) leaving.stop(); else if (!leaving.running) leaving.start() }
        }
        function onWindowActivated(w) { if (root.mode === "keys" && w !== root.target) root.close(); if (offer.zone >= 0 && w && !root.member(w)) offer.stop() }
        function onCurrentDesktopChanged() { root.close(); offer.stop() }
        function onScreensChanged() { root.close(); offer.stop() }
        function onWindowRemoved(w) { delete root.earlier[String(w.internalId)]; delete root.own[String(w.internalId)]; if (root.away && w === root.away.window) root.away = null; if (w === root.pulling) root.pulling = null; if (w === root.target) root.close() }
    }
    Timer { id: leaving; interval: 260; onTriggered: if (root.mode === "button") root.close() }

    // ---- dragging a window -----------------------------------------------------
    property rect before                  // where the window was when resizing began
    function member(w) { return group ? group.members.find(m => m.window === w) : undefined }
    Instantiator {
        model: WindowModel {}
        delegate: Connections {
            required property QtObject window
            target: window
            function onInteractiveMoveResizeStarted() { root.grabbed(window) }
            function onInteractiveMoveResizeFinished() { root.released(window) }
            function onFrameGeometryChanged() { if (window === root.pulling) root.pull(window, window.frameGeometry); const w = window, id = String(w.internalId); if (!w.tile && w.maximizeMode === 0 && !w.fullScreen && !root.earlier[id]) root.own[id] = { width: w.width, height: w.height } }
            function onMaximizedChanged() { if (window === root.target && root.mode === "button") root.close() }
            function onMinimizedChanged() { if (window === root.target) root.close() }
        }
    }
    function grabbed(w) {
        offer.stop()
        before = w.frameGeometry
        settled.stop(); pulling = w.resize && member(w) ? w : null
        if (!w.move) return
        const id = String(w.internalId), old = earlier[id]
        // a snapped window gets its own size back when it is pulled out of its place
        if (old && old.rect && same(old.rect, w.frameGeometry)) w.frameGeometry = Qt.rect(w.x, w.y, old.width, old.height)
        delete earlier[id]
        if (group) group.members = group.members.filter(m => m.window !== w)
        open("drag", w)
    }
    // A program draws its new size a moment after the mouse, so the last step comes after the mouse was let go.
    property var pulling: null
    Timer { id: settled; interval: 600; onTriggered: root.pulling = null }
    function released(w) {
        settled.restart()
        const mine = earlier[String(w.internalId)]
        if (mode !== "drag") { if (mine) mine.rect = w.frameGeometry; return }
        if (hot) { settle.at = hot; settle.start() } else close()
    }
    // KWin puts the window down itself after this signal, so take the place a moment later
    Timer { id: settle; property var at; interval: 1; onTriggered: if (root.target) root.choose(at); else root.close() }

    // Resizing one window of a layout moves the edge it shares with its neighbours.
    function pull(w, now) {
        const me = member(w)
        if (!me || Workspace.currentDesktop !== group.desktop) return
        const was = before
        for (const m of group.members) {
            const n = m.window
            if (n === w || !n || n.deleted || n.minimized) continue
            const g = n.frameGeometry; let l = g.x, t = g.y, r = g.x + g.width, b = g.y + g.height
            const touch = (p, q) => Math.abs(p - q) < 3
            if (touch(l, was.x + was.width)) l = now.x + now.width; else if (touch(r, was.x)) r = now.x
            if (touch(t, was.y + was.height)) t = now.y + now.height; else if (touch(b, was.y)) b = now.y
            const next = Qt.rect(l, t, r - l, b - t)
            if (!same(next, g) && next.width > 160 && next.height > 100) { n.frameGeometry = next; const e = earlier[String(n.internalId)]; if (e) e.rect = next }
        }
        before = now
    }

    // ---- windows on the screen ---------------------------------------------------
    QtObject { id: digits; property int layout: -1 }      // "2" picks the second layout, the next number a place in it

    // a click next to the map closes it (only for Win+Z: with the mouse on Maximize a click must still reach the button)
    Window {
        id: backdrop
        visible: root.mode === "keys"
        flags: Qt.FramelessWindowHint | Qt.X11BypassWindowManagerHint | Qt.WindowDoesNotAcceptFocus     // the keys belong to the map
        color: "transparent"
        x: root.screen?.geometry.x ?? 0; y: root.screen?.geometry.y ?? 0
        width: root.screen?.geometry.width ?? 1; height: root.screen?.geometry.height ?? 1
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onPressed: root.close() }
    }
    // Both windows are made anew every time: a pop-up that is shown again loses its background.
    readonly property var map: mapLoader.item
    Loader { id: mapLoader; active: root.mode !== ""; sourceComponent: LayoutMap { host: root; chosenLayout: digits.layout; onDigit: n => root.digit(n) } }
    function digit(n) {
        if (digits.layout < 0) { if (n < layouts.length) { digits.layout = n; hot = { layout: n, zone: 0 } } }
        else if (n < layouts[digits.layout].length) choose({ layout: digits.layout, zone: n })
    }

    // After a window has been snapped, offer the others for the empty places, one place after the other.
    QtObject {
        id: offer
        property int zone: -1             // the place that is being filled
        property var windows: []
        property rect where
        function others() {
            const taken = root.group.members.map(m => m.window)
            return Workspace.stackingOrder.filter(w => root.snappable(w) && !w.skipTaskbar && !w.skipSwitcher && taken.indexOf(w) < 0 &&
                (w.onAllDesktops || w.desktops.indexOf(Workspace.currentDesktop) >= 0) &&
                (w.activities.length === 0 || w.activities.indexOf(Workspace.currentActivity) >= 0)).reverse()
        }
        function next() {
            zone = -1
            const g = root.group, left = g ? others() : []
            if (left.length === 0 || root.places.length === 0) return stop()
            windows = left
            where = root.rectFor(root.layouts[g.layout][root.places[0]], root.area(g.output, g.desktop))
            zone = root.places[0]
        }
        function pick(w) {
            const g = root.group, z = zone
            root.places = root.places.filter(p => p !== z)
            if (root.snappable(w)) {
                g.members.push({ window: w, zone: z })
                root.put(w, where)
                Workspace.raiseWindow(w)
            }
            next()
        }
        function stop() { zone = -1; windows = []; root.places = [] }
    }
    Loader { active: offer.zone >= 0; sourceComponent: WindowOffer { windows: offer.windows; where: offer.where; onPicked: w => offer.pick(w); onLeft: offer.stop() } }
}
