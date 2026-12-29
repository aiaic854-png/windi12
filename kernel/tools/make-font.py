#!/usr/bin/env python3
"""Draws the letters of the text screen: make-font.py FONT.ttf OUT.bin

The font is Noto Sans Mono (SIL Open Font License). Lines and blocks are drawn by hand, so
they meet at the edges. Layout: "WFNT", count, sizes; the character codes; then for every
size width, height and one brightness (0-15) per pixel, two pixels in a byte."""
import struct
import sys
from PIL import Image, ImageDraw, ImageFont

CODES = (list(range(0x20, 0x7f)) + list(range(0xa0, 0x180)) + [0x192, 0x218, 0x219, 0x21a, 0x21b, 0x2c6, 0x2dc] +
         list(range(0x391, 0x3aa)) + list(range(0x3b1, 0x3ca)) + list(range(0x410, 0x450)) + [0x401, 0x451] +
         [0x2010, 0x2013, 0x2014, 0x2018, 0x2019, 0x201a, 0x201c, 0x201d, 0x201e, 0x2020, 0x2022, 0x2026, 0x2030, 0x2039, 0x203a, 0x20ac, 0x2122] +
         [0x2190, 0x2191, 0x2192, 0x2193, 0x2194, 0x2195, 0x21b5, 0x2202, 0x2211, 0x221a, 0x221e, 0x2248, 0x2260, 0x2264, 0x2265] +
         list(range(0x2500, 0x2580)) + list(range(0x2580, 0x25a0)) + [0x25a0, 0x25b2, 0x25b6, 0x25bc, 0x25c0, 0x25c6, 0x25cb, 0x25cf, 0x2713, 0x2717, 0xfffd])
SIZES = ((8, 16, 13), (10, 20, 16.5), (16, 32, 26))

# weight of the arms (left, right, up, down) of each line drawing character: 1 thin, 2 thick, 3 double
ARMS = {0x2500: '1100', 0x2501: '2200', 0x2502: '0011', 0x2503: '0022', 0x250c: '0101', 0x250f: '0202', 0x2510: '1001', 0x2513: '2002',
        0x2514: '0110', 0x2517: '0220', 0x2518: '1010', 0x251b: '2020', 0x251c: '0111', 0x2523: '0222', 0x2524: '1011', 0x252b: '2022',
        0x252c: '1101', 0x2533: '2202', 0x2534: '1110', 0x253b: '2220', 0x253c: '1111', 0x254b: '2222', 0x2550: '3300', 0x2551: '0033',
        0x2554: '0303', 0x2557: '3003', 0x255a: '0330', 0x255d: '3030', 0x2560: '0333', 0x2563: '3033', 0x2566: '3303', 0x2569: '3330',
        0x256c: '3333', 0x256d: '0101', 0x256e: '1001', 0x256f: '1010', 0x2570: '0110', 0x2574: '1000', 0x2575: '0010', 0x2576: '0100', 0x2577: '0001'}


def lines(code, w, h):
    im = Image.new('L', (w, h), 0)
    d = ImageDraw.Draw(im)
    left, right, up, down = (int(c) for c in ARMS[code])
    cx, cy, t = w // 2, h // 2, max(1, w // 8)
    for dist in ((0,) if 3 not in (left, right, up, down) else (-t * 1.5, t * 1.5)):
        o = int(dist)
        for n, box in ((left, (0, cy + o, cx + t, cy + o + t)), (right, (cx, cy + o, w, cy + o + t)),
                       (up, (cx + o, 0, cx + o + t, cy + t)), (down, (cx + o, cy, cx + o + t, h))):
            if n:
                x0, y0, x1, y1 = box
                if n == 2:
                    x1, y1 = (x1, y1 + t) if x1 - x0 > t else (x1 + t, y1)
                d.rectangle((x0, y0, x1 - 1, y1 - 1), fill=255)
    return im


def block(code, w, h):
    im = Image.new('L', (w, h), 0)
    d = ImageDraw.Draw(im)
    if code == 0x2580: d.rectangle((0, 0, w, h // 2 - 1), fill=255)
    elif 0x2581 <= code <= 0x2588: d.rectangle((0, h - h * (code - 0x2580) // 8, w, h), fill=255)
    elif 0x2589 <= code <= 0x258f: d.rectangle((0, 0, w * (0x2590 - code) // 8 - 1, h), fill=255)
    elif code == 0x2590: d.rectangle((w // 2, 0, w, h), fill=255)
    elif 0x2591 <= code <= 0x2593: d.rectangle((0, 0, w, h), fill=64 * (code - 0x2590))
    elif code == 0x2594: d.rectangle((0, 0, w, h // 8 - 1), fill=255)
    elif code == 0x2595: d.rectangle((w - w // 8, 0, w, h), fill=255)
    else:
        q = {0x2596: 4, 0x2597: 8, 0x2598: 1, 0x2599: 13, 0x259a: 9, 0x259b: 7, 0x259c: 11, 0x259d: 2, 0x259e: 6, 0x259f: 14}[code]
        for b, (x, y) in enumerate(((0, 0), (w // 2, 0), (0, h // 2), (w // 2, h // 2))):
            if q >> b & 1:
                d.rectangle((x, y, x + w // 2 - 1, y + h // 2 - 1), fill=255)
    return im


out = b'WFNT' + struct.pack('<II', len(CODES), len(SIZES)) + struct.pack(f'<{len(CODES)}I', *CODES)
for w, h, pt in SIZES:
    font = ImageFont.truetype(sys.argv[1], pt)
    asc, desc = font.getmetrics()
    base = round(h * 0.78)
    out += struct.pack('<II', w, h)
    adv = font.getlength('M')
    for c in CODES:
        if c in ARMS:
            im = lines(c, w, h)
        elif 0x2580 <= c <= 0x259f:
            im = block(c, w, h)
        else:
            im = Image.new('L', (w, h), 0)
            ImageDraw.Draw(im).text(((w - adv) / 2, base), chr(c), font=font, fill=255, anchor='ls')
        px = [min(15, (v + 8) // 17) for v in im.getdata()]
        out += bytes(px[i] | px[i + 1] << 4 for i in range(0, len(px), 2))
open(sys.argv[2], 'wb').write(out)
print(len(CODES), 'letters,', len(out), 'bytes')
