#!/usr/bin/env python3
"""Renders the silk wallpapers: ribbons of cloth with real light and shade.

Every ribbon is a height map (soft folds) that gets lit from the upper left, so the
folds have a bright side, a dark side and a highlight. No photos, no 3D program.

usage: make-silk.py NAME light|dark WIDTH FILE.png      (NAME is one of LOOKS)
"""
import sys
import numpy as np
from PIL import Image

RIBBONS = [  # wave height, waves per screen, start, position, slope, width, twist
    (.17, 1.05, 0.35, 0.90, -.36, .50, 1.1), (.15, 0.98, 1.25, 1.02, -.34, .42, 1.4),
    (.14, 1.08, 2.25, 1.08, -.27, .36, 1.7), (.12, 1.16, 3.20, 1.17, -.22, .32, 2.0)]
LOOKS = {
    "Silk": dict(cloth=[("#22e0d0", "#1a8cf5", "#1d46e0"), ("#26c6ff", "#3560ff", "#6a35f0"), ("#4a7dff", "#7a45ff", "#c93cf0"), ("#7a58ff", "#d043e8", "#ff6aa8")],
                 dark=("#050a1c", "#0a1030", "#120a2c", "#1b2f9c", "#6a2fd0"), light=("#dff3ff", "#e9edff", "#ffe6f4"), move=(0, 0)),
    "Ember": dict(cloth=[("#ffb03a", "#ff6a3d", "#e8306a"), ("#ff8a3d", "#f7406a", "#b02ce0"), ("#ff5f6d", "#d93a9a", "#7a35e8"), ("#ffa24a", "#ff5a7a", "#c93cf0")],
                  dark=("#12060f", "#220a22", "#2a0a1c", "#8a2350", "#c0482a"), light=("#fff1dc", "#ffe9e6", "#f4e4ff"), move=(.9, .7)),
    "Lagoon": dict(cloth=[("#b6f06a", "#2fd08a", "#0f9aa8"), ("#5ff0c0", "#18b8b0", "#1a78d8"), ("#3fe0d0", "#1a9ad8", "#3a5cf0"), ("#8af0a0", "#20c8a8", "#2a86e8")],
                   dark=("#03110f", "#06201f", "#071a2c", "#0c6a66", "#1a4fa0"), light=("#e6fbe9", "#e0f7f4", "#e2efff"), move=(1.9, .35)),
    "Blossom": dict(cloth=[("#ffd1dc", "#ff8fb4", "#e0529a"), ("#ffb8a8", "#ff7f9f", "#c94fc0"), ("#ff9ec4", "#c86ae0", "#7a5cf0"), ("#ffd9b0", "#ff9aa8", "#e060b8")],
                    dark=("#130812", "#1f0c22", "#160a2a", "#7a1f5a", "#4a2a9a"), light=("#fff3ee", "#ffeaf2", "#f3ecff"), move=(2.7, .52)),
    "Graphite": dict(cloth=[("#8fa3bd", "#5b6d8a", "#36435c"), ("#a9b7cb", "#6c7d99", "#3d4a66"), ("#7fb3c8", "#4d7f9c", "#2c4a68"), ("#b7bfcd", "#7d879c", "#474f66")],
                     dark=("#07090d", "#0c1017", "#0a0d14", "#22304a", "#1b3a4a"), light=("#f4f6f9", "#eaeef4", "#e6ebf3"), move=(4.1, .18))}
F = np.float32

def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t)
def rgb(h):
    return np.array([(int(h[i:i + 2], 16) / 255) ** 2.2 for i in (1, 3, 5)], F)
def blend(colours, t):
    at = np.linspace(0, 1, len(colours)); cs = [rgb(c) for c in colours]
    return np.stack([np.interp(t, at, [c[k] for c in cs]).astype(F) for k in range(3)], -1)

def silk(look, dark, W, H):
    asp = W / H
    x = np.broadcast_to(np.linspace(0, asp, W, dtype=F)[None, :], (H, W)); y = np.broadcast_to(np.linspace(0, 1, H, dtype=F)[:, None], (H, W))
    u = x / asp; dp, dq = look["move"]
    if dark:
        img = blend(look["dark"][:3], u * .6 + y * .4)
        for cx, cy, sx, sy, c, k in ((.55, .62, .9, .55, look["dark"][3], .55), (.9, .30, .6, .5, look["dark"][4], .35)):
            img += np.exp(-(((x - cx * asp) / sx) ** 2 + ((y - cy) / sy) ** 2) * 1.5)[..., None] * rgb(c) * k
    else:
        img = blend(look["light"], u * .6 + y * .4)
    light = np.array([-.45, -.65, .62], F); light /= np.linalg.norm(light)
    half = light + np.array([0, 0, 1], F); half /= np.linalg.norm(half)
    for i, ((a, f, p, y0, s, w, tw), cloth) in enumerate(zip(RIBBONS, look["cloth"])):
        p += dp
        middle = y0 + s * u * 1.25 + a * np.sin(2 * np.pi * f * u * .8 + p) + .04 * np.sin(2 * np.pi * 2.1 * u + p * 2)
        wide = w * (.72 + .30 * np.sin(2 * np.pi * (u * tw * .55 + .21 * i + .05 + dq)))      # it turns, so its width changes
        v = (y - middle) / wide + .5                                                         # 0 to 1 across the ribbon
        fold = np.sin(np.pi * (2.2 * v + 1.6 * u * tw + i * .7) + .9 * np.sin(2 * np.pi * (u * 1.1 + v * .35) + i))
        gy, gx = np.gradient(fold * F(.050), 1 / H, asp / W)
        size = np.sqrt(gx * gx + gy * gy + 1)
        lit = smooth(.28, .86, np.clip((-gx * light[0] - gy * light[1] + light[2]) / size, 0, 1))[..., None]
        shine = (np.clip((-gx * half[0] - gy * half[1] + half[2]) / size, 0, 1) ** 60)[..., None]
        col = blend(cloth, u * .75 + v * .35 - .05)
        # folds turned away from the light get deeper, not grey
        deep = col ** (1.22 if dark else 1.18) * (.36 if dark else .74)
        c = deep + (col * (1.10 if dark else 1.02) + (.01 if dark else .10) - deep) * lit + shine * (.50 if dark else .42) * (.6 + .4 * col)
        edge = np.exp(-((v - .006) / .010) ** 2) * .9 + np.exp(-((v - .994) / .012) ** 2) * .35
        c += edge[..., None] * (.55 * col + .30)
        below = np.where(v > 1, np.exp(-np.clip(v - 1, 0, None) * wide / .055) * .42, 0) + np.where(v < 0, np.exp(-np.clip(-v, 0, None) * wide / .03) * .18, 0)
        img *= (1 - below * (.75 if dark else .42))[..., None]
        cover = (smooth(-.004, .004, v) * smooth(-.004, .004, 1 - v) * (.95 - .08 * smooth(.2, 1, v)))[..., None]
        img = img * (1 - cover) + c.astype(F) * cover
    img = img / (1 + img * .18) if dark else img / (1 + img * .12) * 1.10
    grain = np.random.default_rng(3).normal(0, .003, (H, W, 1)).astype(F)                    # keeps smooth areas free of stripes
    return Image.fromarray((np.clip(np.clip(img, 0, 1) ** (1 / 2.2) + grain, 0, 1) * 255 + .5).astype("uint8"))

if __name__ == "__main__":
    name, mode, width, out = sys.argv[1:5]
    silk(LOOKS[name], mode == "dark", int(width), int(width) * 9 // 16).save(out, compress_level=1)
