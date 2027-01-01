#!/usr/bin/env python3
"""Generates the app's bubble icon and LiveArea images:

    sce_sys/icon0.png                       128x128  bubble icon
    sce_sys/pic0.png                        960x544  splash shown while the app starts
    sce_sys/livearea/contents/startup.png   280x158
    sce_sys/livearea/contents/bg0.png       840x500

All 8-bit indexed PNGs, as the Vita requires. Pure standard library; the Vita and the basic shapes
come from make_ui.py.

The icon joins Steam's logo and a Vita: the arm of the logo, holding the console in place of its
upper joint. The wide images show the Vita sending out waves, like the app's own screens.
"""
import collections
import math
import multiprocessing
import os
import struct
import zlib

from make_ui import (GROUND, PAPER, WHITE, arc, box, circle, placed, scaled, union, vita_body,
                     vita_front, without)

ACCENT = (0x66, 0xc0, 0xf4)

# Steam's dark to light blue, from the top of the logo to the bottom
GRADIENT = [(0.0, (0x11, 0x1a, 0x2c)), (0.45, (0x10, 0x24, 0x5c)), (0.72, (0x13, 0x4a, 0x86)), (1.0, (0x17, 0x74, 0xad))]

TITLE = "Vita Steam Link"

# 5x7 pixel font, only the characters the title needs
FONT = {
    "V": ["10001", "10001", "10001", "10001", "01010", "01010", "00100"],
    "S": ["01111", "10000", "10000", "01110", "00001", "00001", "11110"],
    "L": ["10000", "10000", "10000", "10000", "10000", "10000", "11111"],
    "i": ["00100", "00000", "01100", "00100", "00100", "00100", "01110"],
    "t": ["01000", "01000", "11100", "01000", "01000", "01001", "00110"],
    "a": ["00000", "00000", "01110", "00001", "01111", "10001", "01111"],
    "e": ["00000", "00000", "01110", "10001", "11111", "10000", "01110"],
    "m": ["00000", "00000", "11010", "10101", "10101", "10101", "10101"],
    "n": ["00000", "00000", "10110", "11001", "10001", "10001", "10001"],
    "k": ["10000", "10000", "10010", "10100", "11000", "10100", "10010"],
    " ": ["00000"] * 7,
}


# Shapes ----------------------------------------------------------------------------------------

def rotated(shape, degrees, cx, cy):
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    return lambda x, y: shape(cx + (x - cx) * c + (y - cy) * s, cy - (x - cx) * s + (y - cy) * c)


def moved(shape, dx, dy):
    return lambda x, y: shape(x - dx, y - dy)


def taper(x0, y0, r0, x1, y1, r1):
    """Two circles and the straight edges that join them."""
    length = math.hypot(x1 - x0, y1 - y0)
    ux, uy = (x1 - x0) / length, (y1 - y0) / length
    k = (r0 - r1) / length
    q = math.sqrt(1 - k * k)

    def distance(x, y):
        along, across = (x - x0) * ux + (y - y0) * uy, abs((y - y0) * ux - (x - x0) * uy)
        t = along * q - across * k
        if t < 0:
            return math.hypot(along, across) - r0
        if t > length * q:
            return math.hypot(along - length, across) - r1
        return along * k + across * q - r0
    return distance


def icon_vita():
    """The Vita with fewer and larger controls than make_ui's, for an icon of 128 pixels."""
    return (vita_body, union(
        box(46.3, 65.02, 107.4, 61.96), box(17, 81.5, 20, 8), box(23, 75.5, 8, 20),
        *(circle(x, y, 3.9) for x, y in ((173, 76.6), (164.6, 85.6), (181.4, 85.6), (173, 94.6))),
        circle(31, 110, 7), circle(169, 110, 7)))


def mashup():
    """Drawn on a logo of 474 x 474."""
    x, y = 158, 336
    arm = taper(-60, y - 97, 46, x, y, 39)
    lever = without(union(circle(x, y, 74), taper(x, y, 74, 298, 178, 84)), without(circle(x, y, 52), arm))
    body, controls = (rotated(placed(shape, 1.74, 284, 166), -12, 284, 166) for shape in icon_vita())
    return union(without(union(lever, arm), lambda x, y: body(x, y) - 10), without(body, controls))


def sending_vita(scale, cx, cy):
    """(shape, colour) layers: the Vita with three waves to its right, centred on (cx, cy)."""
    x = cx - 79 * scale  # the group reaches from 80 left of the Vita's centre to 238 right of it
    waves = union(*(arc(0, 0, r, 16, 0.0, math.radians(32)) for r in (130, 180, 230)))
    return [(placed(without(vita_body, vita_front()), scale * 160 / 180, x, cy), PAPER),
            (moved(scaled(waves, scale), x, cy), ACCENT)]


# Images ----------------------------------------------------------------------------------------

def gradient(t):
    for (a, c), (b, d) in zip(GRADIENT, GRADIENT[1:]):
        if t <= b:
            return tuple(c[i] + (d[i] - c[i]) * (t - a) / (b - a) for i in range(3))
    return GRADIENT[-1][1]


def paint(pixels, shape, color):
    """color: a colour, or a function of y that returns one."""
    for py, row in enumerate(pixels):
        ink = color(py + 0.5) if callable(color) else color
        for px, old in enumerate(row):
            c = min(1.0, max(0.0, 0.5 - shape(px + 0.5, py + 0.5)))
            if c > 0:
                row[px] = tuple(old[i] + (ink[i] - old[i]) * c for i in range(3))


def write_title(pixels, y0, scale):
    x0 = (len(pixels[0]) - (len(TITLE) * 6 - 1) * scale) // 2
    for index, char in enumerate(TITLE):
        for gy, line in enumerate(FONT[char]):
            for gx, bit in enumerate(line):
                if bit == "1":
                    left = x0 + (index * 6 + gx) * scale
                    for y in range(y0 + gy * scale, y0 + (gy + 1) * scale):
                        pixels[y][left:left + scale] = [PAPER] * scale


def blank(width, height):
    return [[GROUND] * width for _ in range(height)]


def icon():
    pixels = [[gradient((y + 0.5) / 128)] * 128 for y in range(128)]
    paint(pixels, scaled(mashup(), 128 / 474), WHITE)
    return pixels


def startup():
    """The icon as a round badge above the title."""
    size, left, top = 104, 88, 9
    pixels = blank(280, 158)
    disc = circle(left + size / 2, top + size / 2, size / 2)
    logo = moved(scaled(mashup(), size / 474), left, top)
    paint(pixels, disc, lambda y: gradient(min(1.0, max(0.0, (y - top) / size))))
    paint(pixels, lambda x, y: max(logo(x, y), disc(x, y)), WHITE)
    write_title(pixels, 126, 2)
    return pixels


def wide(width, height, scale, cy, title_y, title_scale):
    pixels = blank(width, height)
    for shape, color in sending_vita(scale, width / 2, cy):
        paint(pixels, shape, color)
    write_title(pixels, title_y, title_scale)
    return pixels


def quantize(pixels):
    """The 256 most frequent colours; the few others, all on edges, become the nearest of them."""
    rows = [[tuple(round(c) for c in color) for color in row] for row in pixels]
    counts = collections.Counter(color for row in rows for color in row)
    palette = [color for color, _ in counts.most_common(256)]
    index = {color: i for i, color in enumerate(palette)}
    for color in counts:
        if color not in index:
            index[color] = min(range(len(palette)), key=lambda i: sum((a - b) ** 2 for a, b in zip(palette[i], color)))
    return palette, [bytes(index[color] for color in row) for row in rows]


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)


def write_png(path, pixels):
    palette, rows = quantize(pixels)
    raw = b"".join(b"\x00" + row for row in rows)
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", len(pixels[0]), len(pixels), 8, 3, 0, 0, 0))
    # Always a full 256 entry palette. A shorter one is valid PNG, but the Vita's LiveArea did not
    # show images written with a partial palette, while a working homebrew's images all carry 256.
    entries = palette + [(0, 0, 0)] * (256 - len(palette))
    png += chunk(b"PLTE", b"".join(bytes(c) for c in entries))
    png += chunk(b"IDAT", zlib.compress(raw, 9))
    png += chunk(b"IEND", b"")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(png)
    print("wrote %s (%dx%d, %d colours)" % (os.path.normpath(path), len(pixels[0]), len(pixels), len(palette)))


IMAGES = {
    "icon0.png": (icon,),
    "livearea/contents/startup.png": (startup,),
    "livearea/contents/bg0.png": (wide, 840, 500, 1.1, 190, 360, 5),
    "pic0.png": (wide, 960, 544, 1.2, 208, 402, 6),
}


def generate(name):
    draw, *arguments = IMAGES[name]
    sce_sys = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "sce_sys")
    write_png(os.path.join(sce_sys, *name.split("/")), draw(*arguments))


if __name__ == "__main__":
    with multiprocessing.Pool() as pool:
        pool.map(generate, IMAGES, chunksize=1)
