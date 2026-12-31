#!/usr/bin/env python3
"""Draws the Windi icon theme.

One family for everything: apps and settings are glossy tiles, folders are gold, and the
small icons in menus and toolbars are line icons that take the text colour. The glyphs in
assets/glyphs come from Phosphor Icons (MIT licence, see the LICENSE file there); the
tiles, folders and pictures are original. Everything else comes from KDE's Breeze icons.

Only plain shapes and gradients are used, because Qt's SVG renderer has no filters or clipping.

usage: make-icons.py SHARE_DIR      (SHARE_DIR is .../usr/share)
"""
import pathlib, re, sys

HERE = pathlib.Path(__file__).resolve().parent
share = pathlib.Path(sys.argv[1])
theme = share / "icons" / "Windi"
SVG = '<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="{s}" height="{s}" viewBox="0 0 {s} {s}">{b}</svg>\n'

def glyph(name):
    """the path data of one glyph; "gear-six-fill" and so on"""
    f = HERE / "glyphs" / f"{name}.svg"
    return " ".join(re.findall(r'<path[^>]* d="([^"]+)"', f.read_text()))

def put(sub, name, body, size=64):
    if SMALL and size == 64: sub += "-small"
    f = theme / sub / f"{name}.svg"; f.parent.mkdir(parents=True, exist_ok=True)
    if f.is_symlink(): f.unlink()
    f.write_text(SVG.format(s=size, b=body))
def alias(sub, name, *others):
    if SMALL: sub += "-small"
    for o in others:
        f = theme / sub / f"{o}.svg"
        if f.is_symlink() or f.exists(): f.unlink()
        f.symlink_to(f"{name}.svg")

# ------------------------------------------------------------------ building blocks
def lin(i, stops, x1=0, y1=0, x2=0, y2=64):
    s = "".join(f'<stop offset="{o}" stop-color="{c}"' + (f' stop-opacity="{a[0]}"' if a else "") + "/>" for o, c, *a in stops)
    return f'<linearGradient id="{i}" gradientUnits="userSpaceOnUse" x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}">{s}</linearGradient>'
def rad(i, cx, cy, r, stops):
    s = "".join(f'<stop offset="{o}" stop-color="{c}" stop-opacity="{a}"/>' for o, c, a in stops)
    return f'<radialGradient id="{i}" gradientUnits="userSpaceOnUse" cx="{cx}" cy="{cy}" fx="{cx}" fy="{cy}" r="{r}">{s}</radialGradient>'

def squircle(x, y, w, h, n=.62):
    """a rounded square whose corners flow into the sides instead of starting abruptly"""
    r = min(w, h) * .40; k = r * n
    X, Y = x + w, y + h
    return (f"M{x+r:.2f} {y}L{X-r:.2f} {y}C{X-r+k:.2f} {y} {X} {y+r-k:.2f} {X} {y+r:.2f}L{X} {Y-r:.2f}C{X} {Y-r+k:.2f} {X-r+k:.2f} {Y} {X-r:.2f} {Y}"
            f"L{x+r:.2f} {Y}C{x+r-k:.2f} {Y} {x} {Y-r+k:.2f} {x} {Y-r:.2f}L{x} {y+r:.2f}C{x} {y+r-k:.2f} {x+r-k:.2f} {y} {x+r:.2f} {y}Z")
def rrect(x, y, w, h, r):
    k = r * .448; X, Y = x + w, y + h
    return (f"M{x+r} {y}L{X-r} {y}C{X-k:.2f} {y} {X} {y+k:.2f} {X} {y+r}L{X} {Y-r}C{X} {Y-k:.2f} {X-k:.2f} {Y} {X-r} {Y}"
            f"L{x+r} {Y}C{x+k:.2f} {Y} {x} {Y-k:.2f} {x} {Y-r}L{x} {y+r}C{x} {y+k:.2f} {x+k:.2f} {y} {x+r} {y}Z")

def shadow(path, strength=1.0):
    """soft shadow: the shape a few times, a little lower and wider each time"""
    return "".join(f'<path d="{path}" transform="translate(0 {dy})" fill="#0a1230" fill-opacity="{a*strength:.3f}" stroke="#0a1230" stroke-opacity="{a*strength:.3f}" stroke-width="{w}"/>'
                   for dy, w, a in ((.7, .3, .13), (1.3, 1.6, .06), (1.9, 3.0, .04)))

SMALL = False      # menus and lists show icons at 16 to 24 pixels: no margin and no shadow there
def tile(c1, c2, inner="", glow="#ffffff", rim=.55):
    if SMALL:
        return ("<defs>" + lin("b", [(0, c1), (1, c2)], 4, 2, 44, 62) + rad("h", 14, 2, 50, [(0, glow, .30), (1, glow, 0)]) + "</defs>" +
                f'<path d="{squircle(2, 2, 60, 60)}" fill="url(#b)"/><path d="{squircle(2, 2, 60, 60)}" fill="url(#h)"/><g transform="translate(-4.6 -3.4) scale(1.144)">{inner}</g>')
    p = squircle(5, 4, 54, 54)
    q = squircle(5.5, 4.5, 53, 53)
    d = "<defs>" + lin("b", [(0, c1), (1, c2)], 8, 4, 40, 58) + rad("h", 18, 4, 46, [(0, glow, .42), (.55, glow, .10), (1, glow, 0)]) + \
        lin("r", [(0, "#ffffff", (rim,)), (.30, "#ffffff", (rim * .25,)), (.65, "#ffffff", (.03,)), (1, "#ffffff", (.10,))], 0, 4, 0, 58) + "</defs>"
    return (d + shadow(p) + f'<path d="{p}" fill="url(#b)"/><path d="{p}" fill="url(#h)"/>' + inner +
            f'<path d="{q}" fill="none" stroke="url(#r)" stroke-width="1"/>')

def mark(name, size=32, cx=32, cy=31, color="#ffffff", dark="#0b1440", drop=.22, op=1.0):
    """a glyph with a hint of depth"""
    s = size / 256; x, y = cx - size / 2, cy - size / 2; p = glyph(name)
    return (f'<path d="{p}" transform="translate({x:.2f} {y+1.1:.2f}) scale({s:.4f})" fill="{dark}" fill-opacity="{drop}"/>'
            f'<path d="{p}" transform="translate({x:.2f} {y:.2f}) scale({s:.4f})" fill="{color}" fill-opacity="{op}"/>')

# ----------------------------------------------------------------------------- apps
def apps():
    A = "apps"
    logo = re.search(r"<defs>(.*)</defs>(.*)</svg>", (HERE / "logo.svg").read_text(), re.S)
    ld, lg = (re.sub(r'(id="|url\(#)([a-d])\b', r"\1w\2", x) for x in logo.groups())
    def windi(x, y, size): return f'<defs>{ld}</defs><g transform="translate({x} {y}) scale({size/128})">{lg}</g>'
    # Settings
    put(A, "windi-settings", tile("#8b98b4", "#3d475f", mark("gear-six-fill", 39)))
    alias(A, "windi-settings", "preferences-system", "systemsettings", "org.kde.systemsettings")
    # App Store: a shopping bag with a smile
    bag = ('<path d="M24 24v-2.5a8 8 0 0 1 16 0V24" fill="none" stroke="#ffffff" stroke-width="3" stroke-linecap="round"/>'
           '<path d="M19.6 23h24.8c1.5 0 2.7 1.1 2.8 2.6l1.3 16.2c.2 2.8-1.9 5.2-4.7 5.2H20.2c-2.8 0-4.9-2.4-4.7-5.2l1.3-16.2c.1-1.5 1.3-2.6 2.8-2.6z" fill="#0b1440" fill-opacity=".2" transform="translate(0 1.2)"/>'
           '<path d="M19.6 23h24.8c1.5 0 2.7 1.1 2.8 2.6l1.3 16.2c.2 2.8-1.9 5.2-4.7 5.2H20.2c-2.8 0-4.9-2.4-4.7-5.2l1.3-16.2c.1-1.5 1.3-2.6 2.8-2.6z" fill="#ffffff"/>'
           '<path d="M24.5 32a7.5 7.5 0 0 0 15 0" fill="none" stroke="#5a5cf5" stroke-width="3" stroke-linecap="round"/>')
    put(A, "windi-store", tile("#4fa3ff", "#6a3df0", bag)); alias(A, "windi-store", "plasmadiscover", "org.kde.discover", "system-software-install", "muondiscover")
    # Notes: a page with a pen
    page = ('<defs>' + lin("pg", [(0, "#ffffff"), (1, "#e9eefc")], 0, 12, 0, 50) + lin("pn", [(0, "#ffb648"), (1, "#ff7a2f")], 32, 24, 48, 48) + '</defs>'
            f'<path d="{rrect(17, 13, 28, 37, 4)}" fill="#0b1440" fill-opacity=".20" transform="translate(0 1.2)"/><path d="{rrect(17, 13, 28, 37, 4)}" fill="url(#pg)"/>'
            '<path d="M22.5 21.5h17M22.5 27.5h17M22.5 33.5h11M22.5 39.5h7" stroke="#8ea0cc" stroke-width="2" stroke-linecap="round" fill="none"/>'
            '<g transform="translate(33.4 45.4) rotate(-45)"><path d="M0 0l5-3.2h17.5a2.4 2.4 0 0 1 2.4 2.4v1.6a2.4 2.4 0 0 1-2.4 2.4H5z" fill="url(#pn)"/><path d="M0 0l5-3.2v6.4z" fill="#ffe3c0"/><path d="M0 0l2-1.3v2.6z" fill="#3b2a20"/></g>')
    put(A, "windi-notes", tile("#4cc9f7", "#1a78e6", page)); alias(A, "windi-notes", "kate", "kwrite", "org.kde.kwrite", "accessories-text-editor", "org.kde.kate")
    # Calculator
    keys = f'<path d="{rrect(15.5, 13, 33, 9, 3)}" fill="#d9f0ff"/><path d="M41 19.6h4" stroke="#33415f" stroke-width="2" stroke-linecap="round"/>'
    for r in range(3):
        for c in range(4):
            last = c == 3
            keys += f'<path d="{rrect(15.5 + c * 8.6, 25.6 + r * 8.6, 7.2, 7.2, 2.2)}" fill="{"#ff9d3c" if last else "#ffffff"}" fill-opacity="{1 if last else (.92 if r or c else .92)}"/>'
    put(A, "windi-calculator", tile("#5b6b8f", "#222b45", keys)); alias(A, "windi-calculator", "accessories-calculator", "org.kde.kcalc", "kcalc")
    # Screenshot
    shot = ('<g fill="none" stroke="#ffffff" stroke-width="3.6" stroke-linecap="round" stroke-linejoin="round">'
            '<path d="M16.5 24v-5a4 4 0 0 1 4-4h5M38.5 15h5a4 4 0 0 1 4 4v5M47.5 38v5a4 4 0 0 1-4 4h-5M25.5 47h-5a4 4 0 0 1-4-4v-5"/></g>'
            '<circle cx="32" cy="32" r="8.4" fill="#0b1440" fill-opacity=".2"/><circle cx="32" cy="31" r="8.4" fill="#ffffff"/><circle cx="32" cy="31" r="4.6" fill="#0fa58e"/>')
    put(A, "windi-screenshot", tile("#3fe0b8", "#0b8f9c", shot)); alias(A, "windi-screenshot", "spectacle", "org.kde.spectacle", "applets-screenshooter")
    # Photos
    photo = ('<defs>' + lin("s1", [(0, "#ffffff"), (1, "#dfe7ff")], 0, 14, 0, 48) + lin("m1", [(0, "#3f7bff"), (1, "#7a4dff")], 16, 26, 40, 48) + lin("m2", [(0, "#22c3a6"), (1, "#1184d8")], 30, 28, 48, 48) + '</defs>'
             f'<path d="{rrect(13.5, 14, 37, 34, 6)}" fill="#0b1440" fill-opacity=".18" transform="translate(0 1.2)"/><path d="{rrect(13.5, 14, 37, 34, 6)}" fill="url(#s1)"/>'
             '<circle cx="40" cy="23.5" r="4" fill="#ffb021"/>'
             '<path d="M17 42.2l9.6-12.4a2.6 2.6 0 0 1 4.1 0L40.500 42.6V44.500H19a2 2 0 0 1-2-2.300z" fill="url(#m1)"/>'
             '<path d="M30.500 44.500l7.200-9a2.400 2.400 0 0 1 3.800 0l5.500 7v0a2 2 0 0 1-2 2z" fill="url(#m2)"/>')
    put(A, "windi-photos", tile("#ff8fb1", "#e8447f", photo)); alias(A, "windi-photos", "gwenview", "org.kde.gwenview")
    # Media Player
    play = ('<path d="M25.500 20.300v21.400a2.600 2.600 0 0 0 4 2.200l16.600-10.700a2.600 2.600 0 0 0 0-4.400L29.500 18.100a2.600 2.600 0 0 0-4 2.200z" fill="#0b1440" fill-opacity=".22" transform="translate(-1.500 1.200)"/>'
            '<path d="M25.500 20.300v21.400a2.600 2.600 0 0 0 4 2.200l16.600-10.700a2.600 2.600 0 0 0 0-4.400L29.500 18.100a2.600 2.600 0 0 0-4 2.200z" fill="#ffffff" transform="translate(-1.500 0)"/>')
    put(A, "windi-player", tile("#ffa04d", "#ee3d5e", play)); alias(A, "windi-player", "haruna", "org.kde.haruna", "multimedia-video-player", "multimedia-player")
    put(A, "windi-music", tile("#ff7ac0", "#a13cf0", mark("music-notes-fill", 36))); alias(A, "windi-music", "elisa", "org.kde.elisa", "multimedia-audio-player")
    # Terminal
    term = ('<defs>' + lin("tc", [(0, "#5ff0e0"), (1, "#4d8dff")], 16, 20, 46, 44) + '</defs>'
            '<path d="M18.500 22.500l9.500 8.500-9.500 8.500" fill="none" stroke="url(#tc)" stroke-width="4.200" stroke-linecap="round" stroke-linejoin="round"/>'
            '<path d="M32.500 40.500h13" stroke="#ffffff" stroke-width="4.200" stroke-linecap="round"/>')
    put(A, "windi-terminal", tile("#3a4260", "#10131f", term, glow="#9fb6ff", rim=.4)); alias(A, "windi-terminal", "utilities-terminal", "konsole", "org.kde.konsole", "terminal")
    # Task Manager
    pulse = ('<path d="M12.500 33h8l4.200-13.500 7.600 26 6-18.500 3.200 6h10" fill="none" stroke="#0b1440" stroke-opacity=".2" stroke-width="4" stroke-linecap="round" stroke-linejoin="round" transform="translate(0 1.200)"/>'
             '<path d="M12.500 33h8l4.200-13.500 7.600 26 6-18.500 3.200 6h10" fill="none" stroke="#ffffff" stroke-width="4" stroke-linecap="round" stroke-linejoin="round"/>')
    put(A, "windi-tasks", tile("#58e07f", "#0c9a63", pulse)); alias(A, "windi-tasks", "utilities-system-monitor", "org.kde.plasma-systemmonitor", "ksysguardd", "ksysguard")
    # Phone Link
    phone = (f'<path d="{rrect(22, 12, 20, 38, 5)}" fill="#0b1440" fill-opacity=".22" transform="translate(0 1.200)"/><path d="{rrect(22, 12, 20, 38, 5)}" fill="#ffffff"/>'
             f'<path d="{rrect(24.500, 15, 15, 30, 2.500)}" fill="#1f55e0"/><path d="M29.500 47.600h5" stroke="#9fb3e6" stroke-width="1.600" stroke-linecap="round"/>'
             '<path d="M28 33.500l3 3 5.500-6.500" fill="none" stroke="#ffffff" stroke-width="2.600" stroke-linecap="round" stroke-linejoin="round" transform="translate(0 -3)"/>')
    put(A, "windi-phone", tile("#59b6ff", "#2a55ea", phone)); alias(A, "windi-phone", "kdeconnect", "smartphone", "org.kde.kdeconnect.app")
    # Zip Files
    zipb = ('<path d="M32 4v26" stroke="#7a4a00" stroke-opacity=".55" stroke-width="6"/>' + "".join(f'<path d="M{30 if i % 2 else 32.500} {6 + i * 4}h3.500" transform="translate(-1.500 0)" stroke="#fff4d6" stroke-width="2.200"/>' for i in range(6)) +
            f'<path d="{rrect(27, 29, 10, 15, 4)}" fill="#0b1440" fill-opacity=".22" transform="translate(0 1.200)"/><path d="{rrect(27, 29, 10, 15, 4)}" fill="#ffffff"/><path d="{rrect(30, 36, 4, 5, 1.800)}" fill="#c9861a"/>')
    put(A, "windi-zip", tile("#ffd35c", "#f09a1a", zipb)); alias(A, "windi-zip", "ark", "org.kde.ark", "utilities-file-archiver")
    # Welcome, Install and Windows programs
    put(A, "windi-welcome", tile("#ffffff", "#dfe6fb", windi(13.500, 12.500, 37), rim=.9))
    put(A, "windi-install", tile("#1c2450", "#0a0e26", windi(15, 9, 34) + '<path d="M22 47.500h20" stroke="#ffffff" stroke-opacity=".25" stroke-width="3.400" stroke-linecap="round"/><path d="M22 47.500h12" stroke="#5fd8ff" stroke-width="3.400" stroke-linecap="round"/>', glow="#6f8bff", rim=.45))
    win = (f'<path d="{rrect(13.500, 16, 37, 30, 5)}" fill="#0b1440" fill-opacity=".22" transform="translate(0 1.200)"/><path d="{rrect(13.500, 16, 37, 30, 5)}" fill="#ffffff"/>'
           '<path d="M13.500 21a5 5 0 0 1 5-5h27a5 5 0 0 1 5 5v3h-37z" fill="#c9d6ff"/><circle cx="46" cy="20" r="1.500" fill="#5a6cf5"/><circle cx="41.500" cy="20" r="1.500" fill="#8b9af8"/>'
           '<path d="M28 29.500v10.500l9-5.200z" fill="#5a5cf5" stroke="#5a5cf5" stroke-width="1.500" stroke-linejoin="round"/>')
    put(A, "windi-exe", tile("#7d8bff", "#4a35d8", win)); alias(A, "windi-exe", "wine", "application-x-ms-dos-executable-app")
    for n, c1, c2, g in (("windi-emoji", "#ffd75e", "#ff9f2e", "smiley-fill"), ("windi-print", "#8fa3c4", "#4a5a7c", "printer-fill"), ("windi-help", "#59b6ff", "#2a55ea", "question-fill"),
                         ("windi-backup", "#58e0c0", "#0a8f9c", "clock-counter-clockwise-bold"), ("windi-disks", "#9aa6bd", "#4d586f", "hard-drives-fill"), ("windi-camera", "#6e7b97", "#2a3247", "camera-fill"),
                         ("windi-lock", "#8b98b4", "#3d475f", "lock-key-fill"), ("windi-game", "#b08bff", "#6a2ff0", "game-controller-fill"), ("windi-package", "#d6a878", "#9a6436", "package-fill"),
                         ("windi-search", "#59b6ff", "#2a55ea", "magnifying-glass-bold"), ("windi-app", "#a8b4cc", "#66738f", "app-window-fill"), ("windi-bluetooth", "#4fa3ff", "#1f4fe6", "bluetooth-bold")):
        put(A, n, tile(c1, c2, mark(g, 36)))
    # the "Add your apps" page of Welcome
    for n, c1, c2, g in (("chrome", "#6fb1ff", "#1f5fe0", "google-chrome-logo-fill"), ("spotify", "#3be477", "#0f9f45", "spotify-logo-fill"), ("discord", "#8f98ff", "#4a56e0", "discord-logo-fill"),
                         ("steam", "#4a78a8", "#0f1c30", "steam-logo-fill"), ("office", "#6be08a", "#148a3a", "file-text-fill"), ("vlc", "#ffbf5c", "#f0700f", "traffic-cone-fill"), ("zoom", "#5fb0ff", "#1060f0", "video-camera-fill"),
                         ("telegram", "#6fd0f8", "#1f86d0", "telegram-logo-fill"), ("mail", "#5aa0ff", "#2440c8", "envelope-simple-fill"), ("gimp", "#c0ae98", "#6a5844", "paint-brush-fill"),
                         ("obs", "#6b7795", "#1b2133", "broadcast-fill"), ("code", "#52b6ff", "#0a63b8", "code-bold")):
        put(A, "get-" + n, tile(c1, c2, mark(g, 38)))
    alias(A, "windi-emoji", "preferences-desktop-emoticons", "org.kde.plasma.emojier")
    # Widgets: four coloured cards
    cards = "".join(f'<path d="{rrect(x, y, w, h, 5)}" fill="url(#{i})"/>' for x, y, w, h, i in ((9, 9, 21, 27, "w1"), (34, 9, 21, 17, "w2"), (9, 40, 21, 15, "w3"), (34, 30, 21, 25, "w4")))
    put(A, "windi-widgets", "<defs>" + lin("w1", [(0, "#4ad8f5"), (1, "#2f7bf6")], 0, 9, 0, 36) + lin("w2", [(0, "#ffd25e"), (1, "#ff9a3c")], 0, 9, 0, 26) + lin("w3", [(0, "#ff8fc0"), (1, "#ec4f9a")], 0, 40, 0, 55) +
        lin("w4", [(0, "#a98bff"), (1, "#6a45f0")], 0, 30, 0, 55) + "</defs>" + cards)
    weather()
    alias(A, "windi-lock", "dialog-password")
    alias(A, "windi-settings", "kde-frameworks")        # windows of KDE's background service, like the Wi-Fi password
    alias(A, "windi-package", "package-x-generic", "applications-other-package")
    alias(A, "windi-app", "application-x-executable", "applications-other", "unknown-app")

# -------------------------------------------------------------------------- weather
def weather():
    """small pictures for the weather in Widgets: sun or moon, a cloud, and what falls out of it"""
    import math
    defs = ("<defs>" + lin("s", [(0, "#ffe27a"), (1, "#ff9d2e")], 0, 14, 0, 50) + lin("m", [(0, "#dcd3ff"), (1, "#8b98f0")], 0, 12, 0, 48) + lin("c", [(0, "#ffffff"), (1, "#b3c6ee")], 0, 14, 0, 50) +
            lin("g", [(0, "#c3cde0"), (1, "#8d9ab8")], 0, 20, 0, 50) + lin("r", [(0, "#6fc6ff"), (1, "#2f7bf6")], 0, 46, 0, 60) + "</defs>")
    def sun(cx, cy, r):
        rays = "".join(f'<path d="M{cx + math.cos(a) * r * 1.38:.1f} {cy + math.sin(a) * r * 1.38:.1f}L{cx + math.cos(a) * r * 1.75:.1f} {cy + math.sin(a) * r * 1.75:.1f}" stroke="#ffb23c" stroke-width="{r * .24:.1f}" stroke-linecap="round"/>' for a in (i * math.pi / 4 for i in range(8)))
        return rays + f'<circle cx="{cx}" cy="{cy}" r="{r}" fill="url(#s)"/>'
    def moon(x, y, k): return f'<path d="M22 4a18 18 0 1 0 18 24A15 15 0 0 1 22 4z" transform="translate({x} {y}) scale({k})" fill="url(#m)"/>'
    def cloud(x, y, k, fill="c"): return f'<path d="M14 34a10 10 0 0 1-.8-20A14 14 0 0 1 40 12.500a11 11 0 0 1 1.500 21.500z" transform="translate({x} {y}) scale({k})" fill="url(#{fill})"/>'
    drop = lambda x, y, l=7: f'<path d="M{x} {y}l-{l * .42:.1f} {l}" stroke="url(#r)" stroke-width="3.400" stroke-linecap="round"/>'
    flake = lambda x, y: "".join(f'<path d="M{x - math.cos(a) * 3.6:.1f} {y - math.sin(a) * 3.6:.1f}L{x + math.cos(a) * 3.6:.1f} {y + math.sin(a) * 3.6:.1f}" stroke="#8fc4ff" stroke-width="1.800" stroke-linecap="round"/>' for a in (math.pi / 6, math.pi / 2, math.pi * 5 / 6))
    bolt = '<path d="M34 38l-9 13h7l-3 11 11-14h-7l4-10z" fill="#ffc23c"/>'
    fog = "".join(f'<path d="M{x} {y}h{w}" stroke="#a9b7d3" stroke-width="3.600" stroke-linecap="round"/>' for x, y, w in ((14, 46, 36), (20, 53, 28), (12, 60, 24)))
    for name, body in (("clear", sun(32, 32, 14)), ("clear-night", moon(9, 8, 1.15)), ("partly", sun(42, 22, 10) + cloud(3, 20, 1)), ("partly-night", moon(26, 3, .75) + cloud(3, 20, 1)), ("cloudy", cloud(18, 8, .72, "g") + cloud(4, 17, 1.02)),
                       ("fog", cloud(6, 4, .98, "g") + fog), ("rain", cloud(5, 6, 1, "g") + drop(22, 45) + drop(33, 48, 9) + drop(44, 45)), ("snow", cloud(5, 6, 1) + flake(20, 49) + flake(32, 55) + flake(44, 49)), ("storm", cloud(5, 6, 1, "g") + bolt)):
        put("apps", "windi-weather-" + name, defs + body)

# -------------------------------------------------------------------------- folders
GOLD = dict(back=("#f2a92b", "#dd8a12"), front=("#ffdc78", "#ffb735"), line="#fff3c9", ink="#a5640a")
# the colours Files offers for a folder; "yellow" is the normal one
COLOURS = {   # back, front, ink
    "red": ("#e5484d", "#b4232f", "#ff9a94", "#f0525a", "#7d1420"), "orange": ("#f07a24", "#cc5508", "#ffb87f", "#fb8536", "#7e3503"), "green": ("#3aa65a", "#1f7f41", "#8fe3a2", "#43bf6a", "#0f5227"),
    "cyan": ("#1fa3b8", "#0c7d92", "#83e4ee", "#2dbfd3", "#075463"), "blue": ("#3b7ef0", "#1f55cc", "#8fc4ff", "#4688f7", "#15357f"), "violet": ("#8a55e8", "#6431c2", "#c6a6ff", "#9465f2", "#40197f"),
    "magenta": ("#d6489a", "#ab2a78", "#ffa3d4", "#e75aae", "#6d1149"), "brown": ("#a2714a", "#7b5030", "#dcb590", "#b98660", "#4d2e18"), "grey": ("#8a94a8", "#667085", "#cfd6e2", "#a3adc0", "#3b4458"),
    "black": ("#3d4557", "#232938", "#7b8598", "#4c566c", "#0f1320")}
BLUE = dict(back=("#ffc845", "#f0a01c"), front=("#58b0ff", "#3a5cf2"), line="#cfe6ff", ink="#17308f")
def folder(g=None, c=GOLD, extra="", paper=True, size=22):
    back = "M9 12.500h13.800c1.500 0 2.900.700 3.800 1.900l2.300 3.100H55a5 5 0 0 1 5 5V46a5 5 0 0 1-5 5H9a5 5 0 0 1-5-5V17.500a5 5 0 0 1 5-5z"
    front = "M9 23h46a5 5 0 0 1 5 5v20.500a5 5 0 0 1-5 5H9a5 5 0 0 1-5-5V28a5 5 0 0 1 5-5z"
    d = "<defs>" + lin("fb", [(0, c["back"][0]), (1, c["back"][1])], 0, 12, 0, 50) + lin("ff", [(0, c["front"][0]), (1, c["front"][1])], 10, 22, 34, 56) + \
        lin("fl", [(0, c["line"], (.95,)), (.5, c["line"], (.25,)), (1, c["line"], (0,))], 0, 23, 0, 40) + lin("fp", [(0, "#ffffff"), (1, "#e6ebf7")], 0, 16, 0, 30) + "</defs>"
    b = d + shadow(front, .9) + f'<path d="{back}" fill="url(#fb)"/>'
    if paper: b += f'<path d="{rrect(9, 19, 46, 16, 3)}" fill="url(#fp)"/>'
    b += (f'<path d="{front}" fill="#7a4a00" fill-opacity=".20" transform="translate(0 -1.300)"/><path d="{front}" fill="url(#ff)"/>'
          '<path d="M9 23.500h46a4.500 4.500 0 0 1 4.500 4.500v20.500a4.500 4.500 0 0 1-4.500 4.500H9a4.500 4.500 0 0 1-4.500-4.500V28A4.500 4.500 0 0 1 9 23.500z" fill="none" stroke="url(#fl)" stroke-width="1"/>')
    if g:
        s = size / 256; p = glyph(g); x, y = 32 - size / 2, 38.300 - size / 2
        b += (f'<path d="{p}" transform="translate({x} {y+.800}) scale({s:.4f})" fill="#ffffff" fill-opacity=".55"/><path d="{p}" transform="translate({x} {y}) scale({s:.4f})" fill="{c["ink"]}" fill-opacity=".82"/>')
    return b + extra

FOLDERS = {"folder": None, "user-desktop": "desktop-fill", "folder-documents": "file-text-fill", "folder-download": "download-simple-bold", "folder-music": "music-notes-fill",
           "folder-pictures": "image-fill", "folder-videos": "film-strip-fill", "user-home": "house-fill", "folder-publicshare": "users-fill", "folder-templates": "copy-fill",
           "folder-remote": "globe-bold", "folder-cloud": "cloud-fill", "folder-favorites": "star-fill", "folder-recent": "clock-fill", "folder-games": "game-controller-fill",
           "folder-development": "code-bold", "folder-locked": "lock-key-fill", "folder-tar": "file-zip-fill", "folder-mail": "envelope-fill", "folder-network": "share-network-fill",
           "folder-camera": "camera-fill", "folder-important": "warning-fill", "folder-books": "books-fill", "folder-root": "hard-drives-fill"}
def places():
    P = "places"
    for n, g in FOLDERS.items(): put(P, n, folder(g))
    alias(P, "folder", "inode-directory", "folder-yellow", "folder-new-big", "folder-drag-accept", "folder-visiting", "folder-open", "stock_folder")
    alias(P, "folder-download", "folder-downloads"); alias(P, "folder-publicshare", "folder-public"); alias(P, "user-home", "folder-home")
    alias(P, "folder-documents", "folder-text"); alias(P, "folder-pictures", "folder-image", "folder-images", "folder-photo"); alias(P, "folder-videos", "folder-video"); alias(P, "folder-music", "folder-sound")
    alias(P, "folder-recent", "document-open-recent-folder"); alias(P, "folder-network", "network-workgroup", "folder-html")
    alias(P, "folder-development", "folder-script", "folder-git", "folder-projects")
    alias(P, "user-desktop", "folder-desktop")
    for n, (b1, b2, f1, f2, ink) in COLOURS.items(): put(P, "folder-" + n, folder(None, dict(back=(b1, b2), front=(f1, f2), line="#ffffff", ink=ink)))
    put("apps", "windi-files", folder(None, BLUE, extra=f'<path d="{rrect(22, 41, 20, 4, 2)}" fill="#ffffff" fill-opacity=".9"/>'))
    alias("apps", "windi-files", "system-file-manager", "org.kde.dolphin", "dolphin")
    # Recycle Bin
    def bin_(full):
        body = "M15.500 19h33l-3 31.500a5 5 0 0 1-5 4.500h-17a5 5 0 0 1-5-4.500z"
        d = "<defs>" + lin("g1", [(0, "#f4f9ff", (.96,)), (1, "#a9c4ea", (.95,))], 16, 18, 44, 56) + lin("g2", [(0, "#ffffff"), (1, "#c5d6f0")], 0, 14, 0, 22) + lin("g3", [(0, "#4fa3ff"), (1, "#3a5cf2")], 22, 26, 42, 48) + "</defs>"
        paper = ('<path d="M20 18l4-10 9 3 2 7z" fill="#ffffff"/><path d="M29 18l3-12 11 3-1 9z" fill="#dfe7f8"/><path d="M36 18l7-7 5 4-1 3z" fill="#ffffff"/><path d="M33 9.500l6 1.600M32.300 12.500l6 1.600" stroke="#9fb1d6" stroke-width="1.200" stroke-linecap="round"/>') if full else ""
        s = 21 / 256
        return (d + shadow(body, .9) + paper + f'<path d="{body}" fill="url(#g1)"/><path d="M20.500 22l2.300 29M43.500 22l-2.300 29" stroke="#ffffff" stroke-opacity=".7" stroke-width="1.400" stroke-linecap="round"/>'
                f'<path d="{glyph("recycle-fill")}" transform="translate({32-10.500} {37-10.500}) scale({s:.4f})" fill="url(#g3)"/>'.replace('fill="url(#g3)"', 'fill="#3f6df5"') +
                f'<path d="{rrect(12, 15.500, 40, 5.500, 2.700)}" fill="url(#g2)"/><path d="{rrect(12.500, 16, 39, 4.500, 2.200)}" fill="none" stroke="#ffffff" stroke-width=".8"/>')
    put(P, "user-trash", bin_(False)); put(P, "user-trash-full", bin_(True)); alias(P, "user-trash", "trash-empty"); alias(P, "user-trash-full", "trash-full")

# -------------------------------------------------------------------------- devices
def devices():
    D = "devices"
    scr = ("<defs>" + lin("d1", [(0, "#4a5470"), (1, "#1d2335")], 0, 9, 0, 45) + lin("d2", [(0, "#46d6f2"), (.5, "#3f6df5"), (1, "#8a4df5")], 10, 14, 54, 40) + lin("d3", [(0, "#c8d1e4"), (1, "#8b97b3")], 0, 44, 0, 57) + "</defs>")
    mon = (scr + '<path d="M26 44h12l1.600 8h-15.200z" fill="url(#d3)"/>' + f'<path d="{rrect(18, 51, 28, 4.500, 2.200)}" fill="url(#d3)"/>' + shadow(rrect(5, 9, 54, 37, 5), .8) +
           f'<path d="{rrect(5, 9, 54, 37, 5)}" fill="url(#d1)"/><path d="{rrect(8, 12, 48, 30, 2.800)}" fill="url(#d2)"/>'
           '<path d="M8 34c10-13 18-13 27-4s14 4 21-6v15.200a2.800 2.800 0 0 1-2.800 2.800H10.800A2.800 2.800 0 0 1 8 39.200z" fill="#ffffff" fill-opacity=".20"/><path d="M8 38c9-9 17-7 26-2s15 2 22-5v8.200a2.800 2.800 0 0 1-2.800 2.800H10.800A2.800 2.800 0 0 1 8 39.200z" fill="#ffffff" fill-opacity=".22"/>')
    put(D, "computer", mon); alias(D, "computer", "video-display", "preferences-desktop-display-big", "monitor")
    lap = (scr + shadow(rrect(10, 13, 44, 30, 4), .8) + f'<path d="{rrect(10, 13, 44, 30, 4)}" fill="url(#d1)"/><path d="{rrect(12.500, 15.500, 39, 24.500, 2)}" fill="url(#d2)"/>'
           '<path d="M12.500 33c8-10 15-10 22-3s11 3 17-5v13a2 2 0 0 1-2 2h-35a2 2 0 0 1-2-2z" fill="#ffffff" fill-opacity=".25"/><path d="M4 43h56v2.500a5 5 0 0 1-5 5H9a5 5 0 0 1-5-5z" fill="url(#d3)"/>')
    put(D, "computer-laptop", lap); alias(D, "computer-laptop", "laptop")
    def drive(accent, badge=None, light=True):
        d = "<defs>" + lin("h1", [(0, "#f6f8fd"), (1, "#c3cde0")], 0, 18, 0, 40) + lin("h2", [(0, "#a9b5cd"), (1, "#7d8aa6")], 0, 38, 0, 50) + "</defs>"
        o = (d + shadow(rrect(6, 17, 52, 33, 6), .8) + f'<path d="{rrect(6, 17, 52, 33, 6)}" fill="url(#h2)"/><path d="{rrect(6, 17, 52, 24, 6)}" fill="url(#h1)"/>'
             f'<circle cx="50" cy="45.500" r="2" fill="{accent}"/><path d="M12 45.500h16" stroke="#ffffff" stroke-opacity=".6" stroke-width="2" stroke-linecap="round"/>')
        if badge: o += f'<path d="{glyph(badge)}" transform="translate(21.500 18.500) scale({21/256:.4f})" fill="#5a6a8c"/>'
        return o
    put(D, "drive-harddisk", drive("#39d98a", "hard-drive-fill")); alias(D, "drive-harddisk", "drive-harddisk-root", "drive-partition", "drive-multidisk", "drive-harddisk-solidstate")
    put(D, "drive-removable-media", drive("#4fa3ff", "usb-fill")); alias(D, "drive-removable-media", "drive-removable-media-usb", "drive-removable-media-usb-pendrive", "media-removable", "media-flash", "drive-harddisk-usb")
    put(D, "drive-optical", drive("#ffb021", "disc-fill")); alias(D, "drive-optical", "media-optical", "media-optical-data", "media-optical-audio", "media-optical-video", "drive-optical-recordable")
    put(D, "network-server", drive("#39d98a", "globe-bold")); alias(D, "network-server", "network-server-database", "folder-remote-smb")
    tele = "<defs>" + lin("p1", [(0, "#4a5470"), (1, "#1d2335")], 0, 5, 0, 58) + lin("p2", [(0, "#46d6f2"), (.5, "#3f6df5"), (1, "#8a4df5")], 18, 8, 46, 54) + "</defs>" + shadow(rrect(17, 5, 30, 52, 6), .8) + f'<path d="{rrect(17, 5, 30, 52, 6)}" fill="url(#p1)"/><path d="{rrect(19.500, 8, 25, 46, 3.500)}" fill="url(#p2)"/><path d="M28 10.500h8" stroke="#10131f" stroke-width="2.400" stroke-linecap="round"/>'
    put(D, "phone", tele); alias(D, "phone", "smartphone", "multimedia-player-apple-ipod-touch", "tablet")
    for n, g, c1, c2, al in (("printer", "printer-fill", "#8fa3c4", "#4a5a7c", ("printer-laser", "printer-network")), ("camera-photo", "camera-fill", "#6e7b97", "#2a3247", ("camera", "camera-web", "camera-video")),
                             ("audio-headphones", "headphones-fill", "#ff7ac0", "#a13cf0", ("audio-headset", "audio-headphones-bluetooth")), ("audio-card", "speaker-high-fill", "#ff8fb1", "#e8447f", ("audio-speakers", "speaker")),
                             ("input-keyboard", "keyboard-fill", "#8b98b4", "#3d475f", ()), ("input-mouse", "mouse-simple-fill", "#8b98b4", "#3d475f", ()), ("input-gaming", "game-controller-fill", "#b08bff", "#6a2ff0", ()),
                             ("audio-input-microphone", "microphone-fill", "#ff9f7a", "#e8445f", ())):
        put(D, n, tile(c1, c2, mark(g, 36))); alias(D, n, *al)

# ------------------------------------------------------------------- settings pages
BLUE1, INDIGO, VIOLET, PINK, RED = ("#59b6ff", "#2a55ea"), ("#8a9bff", "#4a3fe0"), ("#b08bff", "#6a2ff0"), ("#ff8fc0", "#e0389a"), ("#ff8a80", "#e33a4e")
ORANGE, YELLOW, GREEN, TEAL, SLATE, DARK = ("#ffb25c", "#f0692a"), ("#ffd75e", "#f5a01f"), ("#6be08a", "#0f9f5f"), ("#4fe0cc", "#0a8f9c"), ("#9aa6bd", "#55617c"), ("#5b6785", "#232c45")
SETTINGS = {   # glyph, colours, icon names
    "gear-six-fill": (SLATE, "preferences-system-misc preferences-desktop-peripherals"), "sliders-horizontal-fill": (SLATE, "preferences-desktop"),
    "wifi-high-bold": (BLUE1, "preferences-system-network preferences-system-network-connection"), "globe-bold": (BLUE1, "preferences-web-browser-shortcuts preferences-system-network-proxy applications-internet internet-web-browser"),
    "bluetooth-bold": (BLUE1, "preferences-system-bluetooth"), "shield-check-fill": (GREEN, "preferences-security-firewall preferences-security security-high-big"),
    "monitor-fill": (BLUE1, "preferences-desktop-display-randr preferences-desktop-display"), "moon-stars-fill": (INDIGO, "preferences-desktop-nightlight lighttable"), "sun-fill": (YELLOW, "preferences-desktop-brightness"),
    "speaker-high-fill": (PINK, "preferences-desktop-sound preferences-desktop-multimedia"), "bell-fill": (RED, "preferences-desktop-notification-bell preferences-desktop-notification"),
    "battery-high-fill": (GREEN, "battery preferences-system-power-management preferences-system-power"), "leaf-fill": (GREEN, "preferences-system-energy"),
    "paint-brush-fill": (PINK, "preferences-desktop-theme-global preferences-desktop-theme preferences-desktop-theme-applications"), "palette-fill": (ORANGE, "preferences-desktop-color"),
    "image-fill": (TEAL, "preferences-desktop-wallpaper"), "text-aa-bold": (SLATE, "preferences-desktop-font preferences-desktop-font-installer"), "smiley-fill": (YELLOW, "preferences-desktop-icons"),
    "cursor-fill": (DARK, "preferences-desktop-cursors"), "app-window-fill": (INDIGO, "preferences-system-windows preferences-desktop-theme-windowdecorations preferences-system-windows-actions preferences-system-tabbox"),
    "sparkle-fill": (VIOLET, "preferences-desktop-effects preferences-desktop-animations preferences-system-splash"), "squares-four-fill": (VIOLET, "applications-all preferences-desktop-default-applications preferences-desktop-virtual preferences-desktop-activities"),
    "keyboard-fill": (SLATE, "preferences-desktop-keyboard preferences-desktop-keyboard-shortcut input-keyboard-virtual"), "mouse-simple-fill": (SLATE, "preferences-desktop-mouse"), "hand-tap-fill": (SLATE, "preferences-desktop-touchpad preferences-desktop-touchscreen preferences-desktop-gestures"),
    "pencil-line-fill": (SLATE, "preferences-desktop-tablet"), "game-controller-fill": (VIOLET, "preferences-desktop-gaming applications-games"), "printer-fill": (SLATE, "preferences-devices-printer"),
    "clock-fill": (ORANGE, "preferences-system-time"), "translate-bold": (BLUE1, "preferences-desktop-locale"), "users-fill": (ORANGE, "preferences-system-users preferences-desktop-user system-users-big"),
    "lock-key-fill": (DARK, "preferences-system-login preferences-desktop-screensaver"), "magnifying-glass-bold": (BLUE1, "preferences-desktop-search preferences-desktop-baloo plasma-search krunner"),
    "person-simple-circle-fill": (BLUE1, "preferences-desktop-accessibility"), "info-fill": (BLUE1, "hwinfo ktip"), "rocket-launch-fill": (RED, "preferences-system-startup system-run"),
    "hard-drives-fill": (SLATE, "preferences-system-disks"), "file-fill": (ORANGE, "preferences-desktop-filetype-association"), "arrows-clockwise-bold": (GREEN, "system-software-update"),
    "hash-fill": (SLATE, "preferences-system-session-services preferences-desktop-plasma-theme"), "chart-bar-fill": (GREEN, "preferences-desktop-feedback office-chart-bar-big"),
    "code-bold": (DARK, "applications-development"), "text-a-underline-bold": (BLUE1, "tools-check-spelling"), "graduation-cap-fill": (BLUE1, "applications-education"), "paint-roller-fill": (PINK, "applications-graphics"), "film-strip-fill": (RED, "applications-multimedia applications-multimedia-big"),
    "briefcase-fill": (ORANGE, "applications-office"), "wrench-fill": (SLATE, "applications-system applications-utilities"), "flask-fill": (TEAL, "applications-science applications-engineering"), "calculator-fill": (DARK, "applications-education-mathematics")}
def settings():
    for g, ((c1, c2), names) in SETTINGS.items():
        names = names.split(); put("preferences", names[0], tile(c1, c2, mark(g, 38))); alias("preferences", names[0], *names[1:])

# ------------------------------------------------------------------------ documents
def mimetypes():
    M = "mimetypes"
    def page(c1, c2, g=None, text=None, body=""):
        sheet = "M17 4h20.500L52 18.500V54a5 5 0 0 1-5 5H17a5 5 0 0 1-5-5V9a5 5 0 0 1 5-5z"
        d = "<defs>" + lin("a1", [(0, "#ffffff"), (1, "#e4eaf7")], 0, 4, 0, 59) + lin("a2", [(0, c1), (1, c2)], 14, 28, 50, 56) + lin("a3", [(0, "#ffffff"), (1, "#c3cee6")], 38, 16, 48, 8) + "</defs>"
        o = d + ("" if SMALL else shadow(sheet, .9)) + f'<path d="{sheet}" fill="url(#a1)"/><path d="M37.500 4L52 18.500H41.500a4 4 0 0 1-4-4z" fill="url(#a3)"/>' + body
        if g and SMALL: o += f'<path d="{squircle(8, 22, 40, 40)}" fill="url(#a2)"/>' + mark(g, 28, 28, 42, drop=0)
        elif g: o += f'<path d="{squircle(19, 25, 26, 26)}" fill="url(#a2)"/>' + mark(g, 17, 32, 38, drop=.15)
        return o
    KIND = {
        ("text-x-generic", "file-text-fill", "#8fa3c4", "#5a6a8c"): "text-plain text-x-log text-x-readme application-text txt text-x-changelog text-rtf application-rtf",
        ("application-pdf", "file-pdf-fill", "#ff7a6b", "#e0283f"): "application-x-bzpdf application-x-gzpdf application-postscript image-x-eps",
        ("image-x-generic", "image-fill", "#4fe0cc", "#1184d8"): "image-png image-jpeg image-gif image-webp image-bmp image-tiff image-svg+xml image-heif image-avif image-x-icon image-jxl image-x-portable-pixmap application-x-krita",
        ("audio-x-generic", "music-notes-fill", "#ff8fd0", "#a13cf0"): "audio-mpeg audio-flac audio-ogg audio-x-wav audio-mp4 audio-x-vorbis+ogg audio-x-opus+ogg audio-aac audio-x-mpegurl audio-ac3",
        ("video-x-generic", "film-strip-fill", "#ffa04d", "#ee3d5e"): "video-mp4 video-x-matroska video-webm video-quicktime video-x-msvideo video-mpeg video-ogg video-x-flv video-3gpp",
        ("application-x-archive", "file-zip-fill", "#ffd35c", "#e98b12"): "application-zip application-x-tar application-x-compressed-tar application-x-7z-compressed application-x-rar application-vnd.rar application-gzip application-x-bzip application-x-bzip-compressed-tar application-x-xz application-x-xz-compressed-tar application-zstd application-x-compress package-x-zip",
        ("application-x-ms-dos-executable", "app-window-fill", "#7d8bff", "#4a35d8"): "application-x-msi application-x-msdownload application-vnd.microsoft.portable-executable application-x-msdos-program application-x-ms-installer",
        ("application-x-deb", "package-fill", "#d6a878", "#9a6436"): "application-vnd.debian.binary-package application-x-rpm application-vnd.flatpak application-vnd.flatpak.ref application-vnd.appimage application-x-iso9660-appimage application-x-java-archive",
        ("application-x-cd-image", "disc-fill", "#9aa6bd", "#55617c"): "application-x-iso application-vnd.efi.iso application-x-raw-disk-image",
        ("text-x-script", "terminal-window-fill", "#5b6785", "#232c45"): "application-x-shellscript text-x-python text-x-python3 application-x-perl application-x-ruby",
        ("text-x-source", "code-bold", "#59b6ff", "#2a55ea"): "text-x-csrc text-x-c++src text-x-chdr text-x-java application-json application-javascript text-javascript text-css application-xml text-xml text-x-qml text-x-go text-x-rust application-yaml text-x-markdown text-markdown application-x-yaml",
        ("text-html", "globe-bold", "#59b6ff", "#2a55ea"): "application-xhtml+xml text-uri-list",
        ("x-office-document", "text-align-left-bold", "#59b6ff", "#1f4fd6"): "application-msword application-vnd.openxmlformats-officedocument.wordprocessingml.document application-vnd.oasis.opendocument.text",
        ("x-office-spreadsheet", "table-fill", "#6be08a", "#0f8f55"): "application-vnd.ms-excel application-vnd.openxmlformats-officedocument.spreadsheetml.sheet application-vnd.oasis.opendocument.spreadsheet text-csv",
        ("x-office-presentation", "presentation-chart-fill", "#ffa04d", "#e0502a"): "application-vnd.ms-powerpoint application-vnd.openxmlformats-officedocument.presentationml.presentation application-vnd.oasis.opendocument.presentation",
        ("font-x-generic", "text-aa-bold", "#8b98b4", "#3d475f"): "font-ttf font-otf application-x-font-ttf application-x-font-otf",
        ("application-epub+zip", "book-open-fill", "#58e0c0", "#0a8f9c"): "application-x-mobipocket-ebook",
        ("x-office-calendar", "calendar-fill", "#ff8a80", "#e33a4e"): "text-calendar", ("text-x-vcard", "user-fill", "#ffb25c", "#f0692a"): "text-vcard", ("application-pgp-encrypted", "lock-key-fill", "#8b98b4", "#3d475f"): "application-pgp-keys application-x-x509-ca-cert"}
    for (n, g, c1, c2), names in KIND.items(): put(M, n, page(c1, c2, g)); alias(M, n, *names.split())
    put(M, "unknown", page("#fff", "#fff")); alias(M, "unknown", "application-octet-stream", "application-x-zerosize", "none", "application-x-desktop", "application-x-trash")

# --------------------------------------------------------------- line icons for text
def line_icons():
    """toolbar, menu and tray icons; KDE paints "currentColor" in the colour of the text"""
    CSS = '<style type="text/css" id="current-color-scheme">.ColorScheme-Text{color:#232629;}</style>'
    d = theme / "symbolic"; d.mkdir(parents=True, exist_ok=True)
    def save(name, body, box=256):
        (d / f"{name}.svg").write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="22" height="22" viewBox="0 0 {box} {box}">{CSS}<g class="ColorScheme-Text" fill="currentColor">{body}</g></svg>\n')
    def names(first, *more):
        for n in (first, *more):
            for m in (n, n + "-symbolic"):
                f = d / f"{m}.svg"
                if not f.exists() and not f.is_symlink(): f.symlink_to(f"{first}.svg")
    for l in (HERE / "icon-names.txt").read_text().splitlines():
        if not l.strip() or l.startswith("#"): continue
        g, *n = l.split()
        # these have colourful versions that win at large sizes; the plain name stays free for them
        save(n[0], f'<path d="{glyph(g + LINE)}"/>'); names(*n)
    # lists use the "-symbolic" pair as a small "there is more" arrow
    for n, g in (("go-next-symbolic", "caret-right"), ("go-previous-symbolic", "caret-left")):
        (d / f"{n}.svg").unlink(); save(n, f'<path d="{glyph(g + LINE)}"/>')
    # Wi-Fi strength: all the waves are there, the missing ones are pale
    for g, n in (("wifi-medium", "network-wireless-connected-50"), ("wifi-low", "network-wireless-connected-25"), ("wifi-none", "network-wireless-connected-00")):
        f = d / f"{n}.svg"
        if f.is_symlink(): f = d / str(f.readlink())
        f.write_text(f.read_text().replace('<path ', f'<path fill-opacity=".32" d="{glyph("wifi-high" + LINE)}"/><path ', 1))
    # an Ethernet socket
    save("network-wired", '<path d="M52 44h152a20 20 0 0 1 20 20v128a20 20 0 0 1-20 20H52a20 20 0 0 1-20-20V64a20 20 0 0 1 20-20zm0 16a4 4 0 0 0-4 4v128a4 4 0 0 0 4 4h20v-28a8 8 0 0 1 8-8h16v-20a8 8 0 0 1 8-8h48a8 8 0 0 1 8 8v20h16a8 8 0 0 1 8 8v28h20a4 4 0 0 0 4-4V64a4 4 0 0 0-4-4z"/>'
         '<path d="M80 80h14v32H80zM107 80h14v32h-14zM135 80h14v32h-14zM162 80h14v32h-14z"/>'); names("network-wired", "network-wired-activated", "network-wired-acquiring")
    # batteries, filled to the level they stand for
    for pct in range(0, 101, 10):
        for plug in (False, True):
            n = f"battery-{pct:03d}" + ("-charging" if plug else "")
            w = round(136 * pct / 100)
            b = ('<path d="M40 64h152a24 24 0 0 1 24 24v80a24 24 0 0 1-24 24H40a24 24 0 0 1-24-24V88a24 24 0 0 1 24-24zm0 16a8 8 0 0 0-8 8v80a8 8 0 0 0 8 8h152a8 8 0 0 0 8-8V88a8 8 0 0 0-8-8zM232 104a8 8 0 0 1 8 8v32a8 8 0 0 1-16 0v-32a8 8 0 0 1 8-8z"/>')
            if w: b += f'<rect x="48" y="96" width="{max(w, 12)}" height="64" rx="6"' + (' fill-opacity=".45"' if plug else "") + "/>"
            if plug: b += '<path d="M128 84l-34 50h22l-8 38 36-52h-23z"/>'
            save(n, b); extra = {0: ("battery-empty", "battery-caution"), 20: ("battery-low",), 60: ("battery-good",), 100: ("battery-full",)}.get(pct, ())
            names(n, *(f"battery-{pct:03d}{'-charging' if plug else ''}-profile-{p}" for p in ("powersave", "balanced", "performance")), *(e + ("-charging" if plug else "") for e in extra))
    save("battery-missing", '<path d="M40 64h152a24 24 0 0 1 24 24v80a24 24 0 0 1-24 24H40a24 24 0 0 1-24-24V88a24 24 0 0 1 24-24zm0 16a8 8 0 0 0-8 8v80a8 8 0 0 0 8 8h152a8 8 0 0 0 8-8V88a8 8 0 0 0-8-8z"/>'); names("battery-missing")

LINE = ""         # "" is a thin line, "-bold" a stronger one
if theme.exists():
    import shutil; shutil.rmtree(theme)
for SMALL in (False, True): apps(); places(); devices(); settings(); mimetypes()
line_icons()

# Look-up order matters: a program asking for "folder" at 16 pixels should still get the
# gold one, so the line icons come last and the names both have are only taken by "-symbolic"
colour = {f.name for sub in ("apps", "places", "devices", "preferences", "mimetypes") for f in (theme / sub).iterdir()}
for f in list((theme / "symbolic").iterdir()):
    if f.name in colour: 
        twin = f.with_name(f.stem + "-symbolic.svg")
        if not f.is_symlink():                      # the drawing itself: move it to the twin
            if twin.exists() or twin.is_symlink(): twin.unlink()
            f.rename(twin)
            for o in (theme / "symbolic").iterdir():
                if o.is_symlink() and str(o.readlink()) == f.name: o.unlink(); o.symlink_to(twin.name)
        else: f.unlink()

# When a theme lacks "edit-none", KDE tries "edit" in the same theme before it looks at the
# next one, so instead of Breeze's picture for "nothing here" people would see a pencil. Point
# every name that would go wrong like this at Breeze's own picture. A colourful name may fall
# back on another colourful one ("folder-android" on "folder"): that is less wrong than a
# picture in a different style.
breeze = share / "icons" / "breeze"
def borrow():
    ours = {f.stem for f in theme.rglob("*.svg")}; line = {f.stem for f in (theme / "symbolic").iterdir()}
    theirs = {}
    for size in ("32", "24", "16", "22"):      # the last one found wins: 22 pixels is what our line icons are made for
        theirs |= {f.stem: f for f in breeze.glob(f"*/{size}/*.svg") if f.exists()}
    n = 0
    for name, f in sorted(theirs.items()):
        if name in ours: continue
        short = name
        while "-" in short:
            short = short.rsplit("-", 1)[0].removesuffix("-x")
            if short in ours:
                if short in line or "-symbolic" in name:
                    (theme / "symbolic" / f"{name}.svg").symlink_to("../../breeze/" + str(f.relative_to(breeze))); n += 1
                break
    return n
borrowed = borrow() if breeze.exists() else 0

sections = [(s, c) for s, c in (("apps", "Applications"), ("places", "Places"), ("devices", "Devices"), ("preferences", "Categories"), ("mimetypes", "MimeTypes"))]
idx = ["[Icon Theme]", "Name=Windi", "Comment=The icons of Windi", "Inherits=breeze,hicolor", "Example=folder", "FollowsColorScheme=true",
       "DesktopDefault=48", "DesktopSizes=16,22,32,48,64,128,256", "ToolbarDefault=22", "ToolbarSizes=16,22,32,48", "MainToolbarDefault=22", "MainToolbarSizes=16,22,32,48", "SmallDefault=16", "SmallSizes=16,22,32,48", "PanelDefault=48", "PanelSizes=16,22,32,48,64,128,256", "DialogDefault=32", "DialogSizes=16,22,32,48,64,128,256",
       "Directories=" + ",".join([f"{s}-small,{s}" for s, _ in sections] + ["symbolic"])]
for s, c in sections:
    idx += ["", f"[{s}-small]", f"Context={c}", "Size=22", "MinSize=8", "MaxSize=28", "Type=Scalable", "", f"[{s}]", f"Context={c}", "Size=64", "MinSize=29", "MaxSize=1024", "Type=Scalable"]
idx += ["", "[symbolic]", "Context=Actions", "Size=22", "MinSize=8", "MaxSize=1024", "Type=Scalable"]
(theme / "index.theme").write_text("\n".join(idx) + "\n")
dangling = [str(f) for f in theme.rglob("*.svg") if not f.exists()]
if dangling: sys.exit("icons pointing nowhere: " + ", ".join(dangling))
if borrowed: print(f"    {borrowed} names point at Breeze's own picture")
print(f"    {sum(1 for f in theme.rglob('*.svg') if not f.is_symlink())} drawings, {sum(1 for f in theme.rglob('*.svg'))} names")
