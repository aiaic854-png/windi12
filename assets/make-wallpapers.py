#!/usr/bin/env python3
"""Draws the Aurora wallpaper (original artwork) as SVG, in a light and a dark version.
The silk wallpapers come from make-silk.py.

usage: make-wallpapers.py OUTPUT_DIR
writes NAME-light.svg and NAME-dark.svg for every wallpaper
"""
import math, random, sys, pathlib

W, H = 3840, 2160

def svg(defs, body):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">'
            f'<defs>{defs}</defs>{body}</svg>\n')

def stops(colors, opacity=None):
    n = len(colors) - 1
    return "".join(f'<stop offset="{i / n:.3f}" stop-color="{c}"' + (f' stop-opacity="{opacity[i]}"' if opacity else "") + '/>'
                   for i, c in enumerate(colors))

def linear(id, colors, x1=0, y1=0, x2=0, y2=1, opacity=None, user=False):
    unit = ' gradientUnits="userSpaceOnUse"' if user else ""
    return f'<linearGradient id="{id}" x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}"{unit}>{stops(colors, opacity)}</linearGradient>'

def glow(id, color, cx, cy, r, strength, squash=1.0):
    """a soft light, as a gradient that fades out smoothly (no blur filter needed)"""
    fade = "".join(f'<stop offset="{i / 10}" stop-color="{color}" stop-opacity="{strength * (0.5 + 0.5 * math.cos(math.pi * i / 10)) ** 1.5:.4f}"/>' for i in range(11))
    return (f'<radialGradient id="{id}" gradientUnits="userSpaceOnUse" cx="{cx}" cy="{cy}" r="{r}" gradientTransform="translate(0 {cy * (1 - squash):.1f}) scale(1 {squash})">{fade}</radialGradient>',
            f'<rect width="{W}" height="{H}" fill="url(#{id})"/>')

# ------------------------------------------------------------------ Aurora
# A sheet of silk made of hundreds of fine lines between moving curves.
def aurora(dark):
    sky = ("#03050f", "#070b22", "#0d1238") if dark else ("#f7f9ff", "#e9effd", "#dfe6fb")
    d, b = linear("sky", sky, 0, 0, 0.3, 1), f'<rect width="{W}" height="{H}" fill="url(#sky)"/>'
    lights = ([("#0a5bd6", 900, 1500, 1700, .55), ("#7a2ff0", 2900, 1100, 1600, .48), ("#00c2c7", 350, 700, 1100, .26), ("#ff4d9d", 3500, 1900, 1100, .30)] if dark else
              [("#8fc7ff", 800, 1500, 1700, .75), ("#c9a8ff", 2900, 1000, 1600, .62), ("#8ff0e6", 300, 600, 1200, .50), ("#ffb0d2", 3500, 1900, 1200, .60)])
    for i, (c, x, y, r, s) in enumerate(lights):
        g, rect = glow(f"l{i}", c, x, y, r, s, 0.72); d += g; b += rect
    ink = ["#2ff3e0", "#25a8ff", "#4b6bff", "#9a5cff", "#ff5fb0"] if dark else ["#12b8c9", "#1b86f0", "#3f5cf0", "#8a4bf0", "#ee4f9e"]
    d += linear("ink", ink, 0, 0, W, 0, user=True)
    d += linear("fill", ink, 0, 0, W, 0, user=True)
    def curve(k, sheet):
        """k: 0..1 across the sheet"""
        pts = []
        for s in range(0, 97):
            t = s / 96
            twist = math.sin(math.pi * (1.35 * t + sheet * 0.62 + 0.10))
            spread = 560 * twist * (k - 0.5)
            y = (H * (0.60 - 0.10 * sheet) + 330 * math.sin(math.pi * (1.9 * t + 0.25 + sheet * 0.45)) - 520 * (t - 0.35) * (0.9 - 0.5 * sheet)
                 + spread + 130 * math.sin(math.pi * (3.1 * t + 1.6 * k + sheet)) * (0.35 + 0.65 * k))
            pts.append((W * (1.04 * t - 0.02), y))
        return pts
    def smooth(p):
        o = f"M{p[0][0]:.0f} {p[0][1]:.1f}"
        for i in range(len(p) - 1):
            p0, p1, p2, p3 = p[max(i - 1, 0)], p[i], p[i + 1], p[min(i + 2, len(p) - 1)]
            o += (f"C{p1[0] + (p2[0] - p0[0]) / 6:.0f} {p1[1] + (p2[1] - p0[1]) / 6:.1f} {p2[0] - (p3[0] - p1[0]) / 6:.0f} "
                  f"{p2[1] - (p3[1] - p1[1]) / 6:.1f} {p2[0]:.0f} {p2[1]:.1f}")
        return o
    for sheet, (lines, op) in enumerate(((84, .50), (66, .34))):
        bands = 14
        for i in range(bands):                                   # the cloth
            a, z = curve(i / bands, sheet), curve((i + 1) / bands, sheet)
            back = smooth(z[::-1]).replace("M", "L", 1)
            b += f'<path d="{smooth(a)}{back}Z" fill="url(#fill)" opacity="{(.105 if dark else .085) * (0.5 + 0.9 * i / bands) * (1 - .3 * sheet):.3f}"/>'
        for i in range(lines):                                   # the threads
            k = i / (lines - 1)
            edge = 1 if i in (0, lines - 1) else 0
            b += f'<path d="{smooth(curve(k, sheet))}" fill="none" stroke="url(#ink)" stroke-width="{3.2 if edge else 1.5}" opacity="{min(1, op * (0.25 + 0.75 * k) + edge * .45):.3f}"/>'
    if dark:
        rnd = random.Random(12)
        for _ in range(230):
            x, y = rnd.uniform(0, W), rnd.uniform(0, H * .62) ** 1.0
            b += f'<circle cx="{x:.0f}" cy="{y:.0f}" r="{rnd.choice((1.2, 1.6, 2.1, 2.9))}" fill="#fff" opacity="{rnd.uniform(.12, .75) * (1 - y / H):.2f}"/>'
    return svg(d, b)

ALL = {"aurora": aurora}

if __name__ == "__main__":
    out = pathlib.Path(sys.argv[1]); out.mkdir(parents=True, exist_ok=True)
    for name, draw in ALL.items():
        for mode in ("light", "dark"):
            (out / f"{name}-{mode}.svg").write_text(draw(mode == "dark"))
