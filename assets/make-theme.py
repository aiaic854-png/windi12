#!/usr/bin/env python3
"""Generates the Windi colour schemes and taskbar theme.

usage: make-theme.py SHARE_DIR      (SHARE_DIR is .../usr/share)
"""
import pathlib, sys
share = pathlib.Path(sys.argv[1])

LIGHT = dict(name="Windi Light", id="WindiLight", accent="58,96,242", accent2="40,78,214", win="244,246,251", winalt="236,239,247",
             view="255,255,255", viewalt="248,249,253", btn="253,253,255", btnalt="239,242,249", text="24,27,38", dim="92,98,115",
             title="234,239,251", titlein="242,244,250", tip="250,251,255", link="44,82,220", onaccent="255,255,255")
DARK = dict(name="Windi Dark", id="WindiDark", accent="66,106,250", accent2="140,170,255", win="28,30,38", winalt="35,38,48",
            view="21,23,30", viewalt="26,28,36", btn="43,46,58", btnalt="50,54,67", text="245,247,252", dim="164,170,184",
            title="24,26,34", titlein="28,30,38", tip="40,43,54", link="140,170,255", onaccent="255,255,255")

def colors(t):
    def group(name, bg, alt, fg=None):
        fg = fg or t["text"]
        return f"""[Colors:{name}]
BackgroundNormal={bg}
BackgroundAlternate={alt}
DecorationFocus={t['accent']}
DecorationHover={t['accent']}
ForegroundNormal={fg}
ForegroundActive={t['accent2']}
ForegroundInactive={t['dim'] if fg == t['text'] else fg}
ForegroundLink={t['link'] if fg == t['text'] else fg}
ForegroundVisited={'130,80,190' if t is LIGHT else '190,150,255'}
ForegroundNegative=196,43,28
ForegroundNeutral=157,93,0
ForegroundPositive=15,123,15
"""
    out = "\n".join([
        "[ColorEffects:Disabled]\nColor=112,111,110\nColorAmount=0\nColorEffect=0\nContrastAmount=0.65\nContrastEffect=1\nIntensityAmount=0.1\nIntensityEffect=2\n",
        "[ColorEffects:Inactive]\nChangeSelectionColor=true\nColor=112,111,110\nColorAmount=0.025\nColorEffect=2\nContrastAmount=0.1\nContrastEffect=2\nEnable=false\nIntensityAmount=0\nIntensityEffect=0\n",
        group("Window", t["win"], t["winalt"]), group("View", t["view"], t["viewalt"]), group("Button", t["btn"], t["btnalt"]),
        group("Tooltip", t["tip"], t["winalt"]), group("Complementary", "32,32,32", "39,39,39", "255,255,255"),
        group("Header", t["title"], t["win"]), group("Selection", t["accent"], t["accent2"], t["onaccent"]),
        f"[General]\nColorScheme={t['id']}\nName={t['name']}\nshadeSortColumn=true\n",
        "[KDE]\ncontrast=2\n",
        f"[WM]\nactiveBackground={t['title']}\nactiveBlend={t['title']}\nactiveForeground={t['text']}\n"
        f"inactiveBackground={t['titlein']}\ninactiveBlend={t['titlein']}\ninactiveForeground={t['dim']}\n"])
    (share / "color-schemes").mkdir(parents=True, exist_ok=True)
    (share / "color-schemes" / f"{t['id']}.colors").write_text(out)

hexc = lambda c: "#%02x%02x%02x" % tuple(int(x) for x in c.split(","))

def frame(prefix, ox, oy, m, r, fill, line=None, line_op=1.0, fo=1.0, mid=16):
    """a nine-part stretchable frame with rounded corners, as KDE themes expect.
    The hairline is made of filled shapes: Qt adds half a pixel of line cap to the
    size of stroked paths, which shows up as gaps once the edges are stretched."""
    pre = prefix + "-" if prefix else ""
    f = f'fill="{fill}" fill-opacity="{fo}"'
    ln = f'fill="{line}" fill-opacity="{line_op}"'
    x0, x1, x2, x3 = ox, ox + m, ox + m + mid, ox + 2 * m + mid
    y0, y1, y2, y3 = oy, oy + m, oy + m + mid, oy + 2 * m + mid
    rect = lambda x, y, w, h, st: f'<rect x="{x}" y="{y}" width="{w}" height="{h}" {st}/>'
    parts = {"center": rect(x1, y1, mid, mid, f),
             "top": rect(x1, y0, mid, m, f) + (rect(x1, y0, mid, 1, ln) if line else ""),
             "bottom": rect(x1, y2, mid, m, f) + (rect(x1, y3 - 1, mid, 1, ln) if line else ""),
             "left": rect(x0, y1, m, mid, f) + (rect(x0, y1, 1, mid, ln) if line else ""),
             "right": rect(x2, y1, m, mid, f) + (rect(x3 - 1, y1, 1, mid, ln) if line else "")}
    for name, cx, cy, sx, sy in (("topleft", x1, y1, -1, -1), ("topright", x2, y1, 1, -1), ("bottomleft", x1, y2, -1, 1), ("bottomright", x2, y2, 1, 1)):
        X, Y = cx + sx * m, cy + sy * m; k = 0.4477          # curve handle, measured from the outer corner
        arc = lambda X, Y, r: f'{X} {Y - sy*r} C{X} {Y - sy*r*k} {X - sx*r*k} {Y} {X - sx*r} {Y}'
        back = lambda X, Y, r: f'{X - sx*r} {Y} C{X - sx*r*k} {Y} {X} {Y - sy*r*k} {X} {Y - sy*r}'
        body = f'<path d="M{cx} {cy} L{X} {cy} L{arc(X, Y, r)} L{cx} {Y} Z" {f}/>'
        if line:
            Xi, Yi = X - sx, Y - sy
            body += f'<path d="M{X} {cy} L{arc(X, Y, r)} L{cx} {Y} L{cx} {Yi} L{back(Xi, Yi, r - 1)} L{Xi} {cy} Z" {ln}/>'
        parts[name] = body
    return "".join(f'<g id="{pre}{n}">{v}</g>' for n, v in parts.items())

PAD, RAD = 30, 12          # how far window shadows reach, corner radius

def shadow_cells(prefix, ox, oy, strength, mid=24, line=0.0, fill=None, fill_attr=""):
    """soft shadow (and optional rounded body) as nine separate cells built from
    plain gradients, because Qt's SVG renderer has no filters or clipping"""
    pre = prefix + "-" if prefix else ""
    uid = f"{prefix or 'x'}{ox}"
    C = PAD + RAD
    def stops(start):
        o = f'<stop offset="{start:.4f}" stop-color="#000" stop-opacity="0"/>'
        for i in range(0, 9):
            k = i / 8; at = start + (1 - start) * k
            a = strength * (1 - k) ** 2.4
            if i == 0 and line: o += f'<stop offset="{start:.4f}" stop-color="#000" stop-opacity="{line}"/><stop offset="{start + (1-start)/PAD:.4f}" stop-color="#000" stop-opacity="{line}"/>'; at += (1-start)/PAD
            o += f'<stop offset="{min(at, 1):.4f}" stop-color="#000" stop-opacity="{a:.4f}"/>'
        return o
    defs, g = "", ""
    xs = (ox, ox + C, ox + C + mid); ys = (oy, oy + C, oy + C + mid)
    body = lambda x, y, w, h: f'<rect x="{x}" y="{y}" width="{w}" height="{h}" fill="{fill}" {fill_attr}/>' if fill else ""
    for name, cx, cy, x, y, sx, sy in (("topleft", xs[1], ys[1], xs[0], ys[0], -1, -1), ("topright", xs[2], ys[1], xs[2], ys[0], 1, -1),
                                       ("bottomleft", xs[1], ys[2], xs[0], ys[2], -1, 1), ("bottomright", xs[2], ys[2], xs[2], ys[2], 1, 1)):
        i = f"g{uid}{name}"
        defs += f'<radialGradient id="{i}" gradientUnits="userSpaceOnUse" cx="{cx}" cy="{cy}" fx="{cx}" fy="{cy}" r="{C}">{stops(RAD / C)}</radialGradient>'
        b = f'<rect x="{x}" y="{y}" width="{C}" height="{C}" fill="url(#{i})"/>'
        if fill:
            k = RAD * 0.5523
            b += (f'<path d="M{cx} {cy} L{cx + sx*RAD} {cy} C{cx + sx*RAD} {cy + sy*k} {cx + sx*k} {cy + sy*RAD} {cx} {cy + sy*RAD} Z" fill="{fill}" {fill_attr}/>')
        g += f'<g id="{pre}{name}">{b}</g>'
    T = C if fill else PAD
    for name, x, y, w, h, x1, y1, x2, y2 in (("top", xs[1], ys[0], mid, T, 0, ys[1] , 0, ys[0]), ("bottom", xs[1], ys[2] + C - T, mid, T, 0, ys[2], 0, ys[2] + C),
                                             ("left", xs[0], ys[1], T, mid, xs[1], 0, xs[0], 0), ("right", xs[2] + C - T, ys[1], T, mid, xs[2], 0, xs[2] + C, 0)):
        i = f"g{uid}{name}"
        defs += f'<linearGradient id="{i}" gradientUnits="userSpaceOnUse" x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}">{stops(RAD / C)}</linearGradient>'
        b = f'<rect x="{x}" y="{y}" width="{w}" height="{h}" fill="url(#{i})"/>'
        if fill:
            b += {"top": body(x, ys[1] - RAD, mid, RAD), "bottom": body(x, ys[2], mid, RAD), "left": body(xs[1] - RAD, y, RAD, mid), "right": body(xs[2], y, RAD, mid)}[name]
        g += f'<g id="{pre}{name}">{b}</g>'
    g += f'<g id="{pre}center">' + (body(xs[1], ys[1], mid, mid) or f'<rect x="{xs[1]}" y="{ys[1]}" width="{mid}" height="{mid}" fill="none"/>') + "</g>"
    return f"<defs>{defs}</defs>{g}", 2 * C + mid

STRETCH = '<rect id="hint-stretch-borders" x="-30" y="-30" width="4" height="4" fill="#000" fill-opacity="0"/>'

def svg(w, h, body, css=""):
    return f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">{css}{body}{STRETCH}</svg>\n'

# --------------------------------------------------------------- taskbar, popups
CSS = ('<style type="text/css" id="current-color-scheme">.ColorScheme-Background{color:#f4f6fb;}.ColorScheme-Text{color:#1b1b1b;}'
       '.ColorScheme-Highlight{color:#3a60f2;}</style>')

def colored(body, bg="ColorScheme-Background"):
    return body.replace('fill="BG"', f'fill="currentColor" class="{bg}"')

def desktoptheme():
    d = share / "plasma" / "desktoptheme" / "windi"
    for sub in ("widgets", "dialogs", "translucent/widgets", "translucent/dialogs", "solid/widgets", "solid/dialogs"):
        (d / sub).mkdir(parents=True, exist_ok=True)
    (d / "metadata.json").write_text("""{
    "KPlugin": {
        "Authors": [{ "Name": "Windi project" }],
        "Description": "Taskbar and pop-ups for Windi",
        "Id": "windi",
        "License": "GPL-3.0-or-later",
        "Name": "Windi",
        "Version": "0.3.0"
    },
    "X-Plasma-API": "5.0"
}
""")
    (d / "plasmarc").write_text("[ContrastEffect]\nenabled=false\n\n[AdaptiveTransparency]\nenabled=true\n\n[BlurBehindEffect]\nenabled=true\n")
    hints = lambda l, t, r, b: (f'<rect id="hint-left-margin" x="0" y="-20" width="{l}" height="1" fill="none"/><rect id="hint-top-margin" x="0" y="-24" width="1" height="{t}" fill="none"/>'
                                f'<rect id="hint-right-margin" x="20" y="-20" width="{r}" height="1" fill="none"/><rect id="hint-bottom-margin" x="20" y="-24" width="1" height="{b}" fill="none"/>')
    def with_shadow(op, m, r, strength, margins):
        b = colored(frame("", 0, 0, m, r, "BG", "LINE", .13, op)).replace('fill="LINE"', 'fill="currentColor" class="ColorScheme-Text"')
        shadow, size = shadow_cells("shadow", 60, 0, strength)
        marg = "".join(f'<rect id="shadow-hint-{n}-margin" x="{60 + i * 40}" y="-40" width="{PAD}" height="{PAD}" fill="none"/>'
                       for i, n in enumerate(("top", "bottom", "left", "right")))
        return svg(80 + size, size + 80, b + shadow + marg + frame("mask", 0, 70, m, r, "#000000") + hints(*margins), CSS)
    # Rounded on every side, because the taskbar floats. When a window is maximised the
    # desktop leaves out the sides and it becomes a flat bar along the edge.
    panel = lambda op: with_shadow(op, 14, 12, .13, (6, 2, 6, 2))
    dialog = lambda op: with_shadow(op, 14, RAD, .22, (8, 8, 8, 8))
    for sub, op in (("", .96), ("translucent/", .80), ("solid/", 1)):
        (d / f"{sub}widgets/panel-background.svg").write_text(panel(op))
        (d / f"{sub}dialogs/background.svg").write_text(dialog(op if sub != "translucent/" else .90))
    # taskbar buttons: soft tile plus the little pill under running apps
    def task(prefix, y, tile, pill_w, pill_cls, pill_op):
        """48px tall cell; the visible tile is inset like a key on a keyboard"""
        m, mid, ix, iy, r = 10, 28, 2, 4, 5
        f = f'class="ColorScheme-Text" fill="currentColor" fill-opacity="{tile}"'
        cell = lambda x, yy, w, h: f'<rect x="{x}" y="{yy}" width="{w}" height="{h}" fill="#000" fill-opacity="0"/>'
        L, Rr, T, B = m, m + mid, y + m, y + m + mid        # inner edges
        x0, x1, y0, y1 = ix, 2 * m + mid - ix, y + iy, y + 2 * m + mid - iy   # tile edges
        g = {"center": cell(L, T, mid, mid) + f'<rect x="{L}" y="{T}" width="{mid}" height="{mid}" {f}/>',
             "top": cell(L, y, mid, m) + f'<rect x="{L}" y="{y0}" width="{mid}" height="{T - y0}" {f}/>',
             "bottom": cell(L, B, mid, m) + f'<rect x="{L}" y="{B}" width="{mid}" height="{y1 - B}" {f}/>',
             "left": cell(0, T, m, mid) + f'<rect x="{x0}" y="{T}" width="{L - x0}" height="{mid}" {f}/>',
             "right": cell(Rr, T, m, mid) + f'<rect x="{Rr}" y="{T}" width="{x1 - Rr}" height="{mid}" {f}/>'}
        for n, cx, cy, ex, ey, ox, oy in (("topleft", L, T, x0, y0, 0, y), ("topright", Rr, T, x1, y0, Rr, y),
                                          ("bottomleft", L, B, x0, y1, 0, B), ("bottomright", Rr, B, x1, y1, Rr, B)):
            sx, sy = (1 if ex > cx else -1), (1 if ey > cy else -1)
            g[n] = cell(ox, oy, m, m) + f'<path d="M{cx} {cy}L{ex} {cy}L{ex} {ey - sy*r}Q{ex} {ey} {ex - sx*r} {ey}L{cx} {ey}Z" {f}/>'
        if pill_w:
            g["bottom"] += f'<rect x="{m + mid/2 - pill_w/2}" y="{y1 - 3}" width="{pill_w}" height="3" rx="1.5" class="{pill_cls}" fill="currentColor" fill-opacity="{pill_op}"/>'
        return "".join(f'<g id="{prefix}-{n}">{v}</g>' for n, v in g.items())
    parts, y = "", 0
    for pre, tile, w, cls, op in (("normal", 0.0, 6, "ColorScheme-Text", .50), ("minimized", 0.0, 6, "ColorScheme-Text", .50),
                                  ("focus", 0.09, 16, "ColorScheme-Highlight", 1), ("hover", 0.08, 6, "ColorScheme-Text", .50),
                                  ("focus-hover", 0.12, 16, "ColorScheme-Highlight", 1), ("attention", 0.06, 16, "ColorScheme-Highlight", 1),
                                  ("launcher", 0.0, 0, "", 0), ("launcher-hover", 0.08, 0, "", 0), ("progress", 0.10, 0, "", 0)):
        parts += task(pre, y, tile, w, cls, op); y += 60
    (d / "widgets/tasks.svg").write_text(svg(48, y, parts, CSS))
    # where a window is about to go (Snap Layouts, or dragging to an edge): tinted glass, so that
    # what is behind it stays readable
    glass = frame("", 0, 0, 14, 10, "BG", "LINE", .85, .24).replace('fill="BG"', 'fill="currentColor" class="ColorScheme-Highlight"').replace('fill="LINE"', 'fill="currentColor" class="ColorScheme-Highlight"')
    (d / "widgets/translucentbackground.svg").write_text(svg(44, 44, glass + hints(6, 6, 6, 6), CSS))

for t in (LIGHT, DARK):
    colors(t)
desktoptheme()
