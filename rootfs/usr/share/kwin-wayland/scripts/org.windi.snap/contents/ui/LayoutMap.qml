import QtQuick
import org.kde.kwin
import org.kde.kirigami as Kirigami
import org.kde.plasma.core as PlasmaCore

// The small map with all layouts.
PlasmaCore.Dialog {
    id: map
    required property Item host
    required property int chosenLayout
    signal digit(int n)

    Component.onCompleted: { place(); visible = true }
    location: PlasmaCore.Types.Floating
    // KWin only gives the keys to pop-ups. But a pop-up also takes every click, and with the mouse on
    // the Maximize button a click must still reach the button.
    flags: Qt.X11BypassWindowManagerHint | (host.mode === "keys" ? Qt.Popup : Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus)
    property rect button                    // the Maximize button and the way from there to the map

    function place() {
        const w = host.target, s = host.screen.geometry
        const width = mainItem.width + margins.left + margins.right, height = mainItem.height + margins.top + margins.bottom
        if (host.mode === "drag") { x = Math.round(s.x + (s.width - width) / 2); out = false; top = s.y; tall = height; drop(); return }
        // the middle button of three, 46 pixels wide each
        const middle = host.mode === "button" ? Workspace.cursorPos.x : w.x + w.width - 69
        x = Math.round(Math.max(s.x + 8, Math.min(s.x + s.width - width - 8, middle - width / 2)))
        y = Math.round(Math.max(s.y + 8, Math.min(s.y + s.height - height - 8, w.y + 38)))
        button = Qt.rect(middle - 40, w.y, 80, 44)
    }
    // While a window is dragged only the lower edge of the map peeks out at the top. It slides
    // down when the window comes near.
    property bool out: false
    property int top: 0
    property int tall: 0
    property real slide: out ? 14 : 20 - tall
    Behavior on slide { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
    function drop() { if (host.mode === "drag") y = Math.round(top + slide) }
    onSlideChanged: drop()
    onTallChanged: drop()
    function reach(p) {
        const s = host.screen.geometry, far = Math.abs(p.x - s.x - s.width / 2) - width / 2
        out = p.y < s.y + tall + (out ? 90 : 40) && far < (out ? 120 : 60)
    }
    function near(p) {
        const inside = (r, m) => p.x >= r.x - m && p.x <= r.x + r.width + m && p.y >= r.y - m && p.y <= r.y + r.height + m
        return inside(Qt.rect(x, y, width, height), 14) || inside(button, 0)
    }
    // KWin keeps the mouse to itself while a window is being dragged, so look up what is under it
    function at(p) {
        if (!out) return null
        for (let l = 0; l < cards.count; l++) {
            const card = cards.itemAt(l), q = card.mapFromItem(null, p.x - x, p.y - y)
            if (q.x < -5 || q.y < -5 || q.x > card.width + 5 || q.y > card.height + 5) continue
            const zones = host.layouts[l].map(z => host.turned(z, host.upright))
            for (let z = 0; z < zones.length; z++) {
                const u = Math.max(0, Math.min(.999, q.x / card.width)), v = Math.max(0, Math.min(.999, q.y / card.height))
                if (u >= zones[z][0] && u < zones[z][0] + zones[z][2] && v >= zones[z][1] && v < zones[z][1] + zones[z][3]) return { layout: l, zone: z }
            }
        }
        return null
    }

    mainItem: FocusScope {
        id: view
        width: grid.width + 16; height: grid.height + 16
        focus: true

        function step(dx, dy) {
            const h = map.host, now = h.hot ?? { layout: 0, zone: 0 }; let l = now.layout, z = now.zone
            if (dy !== 0) { l += 3 * dy; if (l < 0 || l >= h.layouts.length) return; z = 0 }
            else { z += dx; if (z < 0) { l = (l + h.layouts.length - 1) % h.layouts.length; z = h.layouts[l].length - 1 } else if (z >= h.layouts[l].length) { l = (l + 1) % h.layouts.length; z = 0 } }
            h.hot = { layout: l, zone: z }
        }
        Keys.onPressed: event => {
            event.accepted = true
            switch (event.key) {
            case Qt.Key_Escape: map.host.close(); break
            case Qt.Key_Left: step(-1, 0); break
            case Qt.Key_Right: step(1, 0); break
            case Qt.Key_Up: step(0, -1); break
            case Qt.Key_Down: step(0, 1); break
            case Qt.Key_Return: case Qt.Key_Enter: case Qt.Key_Space: if (map.host.hot) map.host.choose(map.host.hot); break
            default: if (event.key >= Qt.Key_1 && event.key <= Qt.Key_9) map.digit(event.key - Qt.Key_1); else event.accepted = false
            }
        }

        Grid {
            id: grid
            anchors.centerIn: parent
            columns: 3; spacing: 14
            Repeater {
                id: cards
                model: map.host.layouts
                Item {
                    id: card
                    required property int index
                    required property var modelData
                    width: map.host.upright ? 70 : 112; height: map.host.upright ? 112 : 70
                    readonly property bool named: map.host.mode === "keys" && map.chosenLayout === index
                    Accessible.role: Accessible.Grouping
                    Accessible.name: i18n("Layout %1", index + 1)
                    Repeater {
                        model: card.modelData
                        Rectangle {
                            id: zone
                            required property int index
                            required property var modelData
                            readonly property var part: map.host.turned(modelData, map.host.upright)
                            readonly property bool chosen: map.host.hot !== null && map.host.hot.layout === card.index && map.host.hot.zone === index
                            x: part[0] * card.width + 1.5; y: part[1] * card.height + 1.5
                            width: part[2] * card.width - 3; height: part[3] * card.height - 3
                            radius: 5
                            color: chosen ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, card.named ? 0.20 : 0.11)
                            border { width: 1; color: chosen ? Kirigami.Theme.highlightColor : Qt.alpha(Kirigami.Theme.textColor, 0.22) }
                            Behavior on color { ColorAnimation { duration: 90 } }
                            Accessible.role: Accessible.Button
                            Accessible.name: i18n("Place %1 of layout %2", index + 1, card.index + 1)
                            Accessible.onPressAction: map.host.choose({ layout: card.index, zone: index })
                            Text {
                                // numbers for the keyboard: first the layout, then the place in it
                                visible: map.host.mode === "keys" && (card.named || (map.chosenLayout < 0 && zone.index === 0))
                                anchors.centerIn: parent
                                text: card.named ? zone.index + 1 : card.index + 1
                                color: zone.chosen ? Kirigami.Theme.highlightedTextColor : Kirigami.Theme.textColor
                                opacity: zone.chosen ? 1 : 0.7
                                font { family: Kirigami.Theme.defaultFont.family; pixelSize: 13; weight: Font.DemiBold }
                            }
                            MouseArea {
                                anchors.fill: parent; hoverEnabled: true
                                onEntered: map.host.hot = { layout: card.index, zone: zone.index }
                                onExited: if (zone.chosen && map.host.mode === "button") map.host.hot = null
                                onClicked: map.host.choose({ layout: card.index, zone: zone.index })
                            }
                        }
                    }
                }
            }
        }
    }
}
