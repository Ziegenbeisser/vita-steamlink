#!/usr/bin/env python3
"""Generates the pictures the app's own screens are drawn with:

    ui/ui.png              all small shapes in one texture
    ui/console_front.png   the console in the touch zone editor
    ui/console_rear.png
    src/ui_sprites.h       where each shape sits in ui.png

White shapes are tinted when they are drawn. Every shape is a signed distance function (negative
inside), so edges are antialiased without supersampling. Pure standard library.
"""
import math
import os
import struct
import zlib

GROUND = (0x21, 0x31, 0x4a)
INK = (0x19, 0x29, 0x3a)
PAPER = (0xef, 0xf7, 0xf7)
BODY = (0x2c, 0x3f, 0x5e)
CONTROL = (0x4c, 0x63, 0x8a)
WHITE = (255, 255, 255)

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")


# Shapes ----------------------------------------------------------------------------------------

def circle(cx, cy, r):
    return lambda x, y: math.hypot(x - cx, y - cy) - r


def box(x0, y0, w, h, r=0.0):
    cx, cy, hw, hh = x0 + w / 2, y0 + h / 2, w / 2 - r, h / 2 - r

    def distance(x, y):
        dx, dy = abs(x - cx) - hw, abs(y - cy) - hh
        return math.hypot(max(dx, 0), max(dy, 0)) + min(max(dx, dy), 0) - r
    return distance


def line(x0, y0, x1, y1, thickness):
    dx, dy = x1 - x0, y1 - y0
    length = dx * dx + dy * dy

    def distance(x, y):
        t = min(1, max(0, ((x - x0) * dx + (y - y0) * dy) / length))
        return math.hypot(x - x0 - t * dx, y - y0 - t * dy) - thickness / 2
    return distance


def arc(cx, cy, r, thickness, direction, half):
    """Part of a ring, `half` radians to each side of `direction`, with straight ends."""
    def distance(x, y):
        d = math.hypot(x - cx, y - cy)
        angle = abs(math.remainder(math.atan2(y - cy, x - cx) - direction, 2 * math.pi))
        return max(abs(d - r) - thickness / 2, (angle - half) * d)
    return distance


def polygon(points):
    edges = list(zip(points, points[1:] + points[:1]))

    def distance(x, y):
        best, inside = 1e9, False
        for (ax, ay), (bx, by) in edges:
            ex, ey, px, py = bx - ax, by - ay, x - ax, y - ay
            t = min(1, max(0, (px * ex + py * ey) / (ex * ex + ey * ey)))
            best = min(best, math.hypot(px - t * ex, py - t * ey))
            if (ay > y) != (by > y) and px < ex * py / ey:
                inside = not inside
        return -best if inside else best
    return distance


def union(*shapes):
    return lambda x, y: min(s(x, y) for s in shapes)


def without(shape, hole):
    return lambda x, y: max(shape(x, y), -hole(x, y))


def outline(shape, thickness):
    return lambda x, y: abs(shape(x, y)) - thickness / 2


def scaled(shape, factor):
    return lambda x, y: shape(x / factor, y / factor) * factor


def turned(shape, quarter, size):
    """The shape turned clockwise by quarter turns inside a size x size square."""
    def distance(x, y):
        for _ in range(quarter):
            x, y = y, size - x
        return shape(x, y)
    return distance


def render(width, height, layers):
    """Layers of (shape, colour) from back to front -> rows of RGBA bytes."""
    rows = []
    for py in range(height):
        row = bytearray()
        for px in range(width):
            r = g = b = a = 0.0
            for shape, color in layers:
                c = min(1.0, max(0.0, 0.5 - shape(px + 0.5, py + 0.5)))
                if c > 0:
                    r, g, b = (color[0] * c + r * (1 - c), color[1] * c + g * (1 - c), color[2] * c + b * (1 - c))
                    a = c + a * (1 - c)
            if a > 0:
                row += bytes((round(r / a), round(g / a), round(b / a), round(a * 255)))
            else:
                # Keep the colour of the shape in transparent pixels so filtering cannot darken edges
                row += bytes(layers[0][1]) + b"\0"
        rows.append(bytes(row))
    return rows


# Sprites ---------------------------------------------------------------------------------------

SPRITES = []  # name, width, height, offset x, offset y, rows


def sprite(name, width, height, *layers, offset=(0, 0)):
    SPRITES.append((name, width, height, offset[0], offset[1], render(width, height, layers)))


def wave(name, r, thickness, degrees):
    """An arc around an origin to its left; the offset is where to draw it relative to the origin."""
    half = math.radians(degrees)
    left = math.floor((r - thickness / 2) * math.cos(half)) - 2
    up = math.ceil((r + thickness / 2) * math.sin(half)) + 2
    sprite(name, math.ceil(r + thickness / 2) - left + 2, up * 2,
           (arc(-left, up, r, thickness, 0.0, half), WHITE), offset=(left, -up))


def make_sprites():
    for radius in (6, 10, 11, 14, 15, 20):
        sprite("DISC%d" % radius, radius * 2, radius * 2, (circle(radius, radius, radius), WHITE))

    sprite("SYM_CROSS", 28, 28, (union(line(9, 9, 19, 19, 3), line(19, 9, 9, 19, 3)), WHITE))
    sprite("SYM_CIRCLE", 28, 28, (outline(circle(14, 14, 6), 3), WHITE))
    sprite("SYM_SQUARE", 28, 28, (outline(box(8.5, 8.5, 11, 11), 3), WHITE))
    sprite("SYM_TRIANGLE", 28, 28, (outline(polygon([(14, 7.5), (20.5, 18.5), (7.5, 18.5)]), 3), WHITE))

    sprite("DPAD", 32, 32, (union(box(11, 1, 10, 30, 2), box(1, 11, 30, 10, 2)), WHITE))
    for quarter, name in enumerate(("UP", "RIGHT", "DOWN", "LEFT")):
        sprite("DPAD_" + name, 32, 32, (turned(box(11, 1, 10, 12, 2), quarter, 32), WHITE))
    sprite("ARROW_RIGHT", 12, 18, (polygon([(1, 1), (11, 9), (1, 17)]), WHITE))
    sprite("ARROW_LEFT", 12, 18, (polygon([(11, 1), (1, 9), (11, 17)]), WHITE))

    up = -math.pi / 2
    wifi = union(*(arc(15, 21, r, 3.5, up, 0.73) for r in (8, 14, 20)), circle(15, 20, 3))
    sprite("WIFI", 30, 24, (wifi, WHITE))
    sprite("WIFI_OFF", 30, 24, (union(without(wifi, line(4, 1, 26, 23, 8)), line(5, 2, 25, 22, 3)), WHITE))

    pointer = polygon([(2, 2), (2, 25), (8, 20), (12, 29), (16, 27), (12, 18), (20, 18)])
    sprite("CURSOR", 24, 32, (union(pointer, outline(pointer, 2.5)), INK), (without(pointer, outline(pointer, 2.5)), WHITE))

    s = 160 / 180
    sprite("PAD", 160, 74, (placed(without(vita_body, vita_front()), s, 80, 37), PAPER))

    wave("WAVE1", 130, 16, 32)
    wave("WAVE2", 180, 16, 32)
    wave("WAVE3", 230, 16, 32)
    wave("DIAL", 440, 4, 27)


# The Vita --------------------------------------------------------------------------------------
# Drawn after the picture of a Vita the project was given, in that picture's own coordinates: the
# body is 180 x 82 units around (100, 98.5).

VITA_X, VITA_Y = 100.0, 98.5


def placed(shape, factor, cx, cy):
    """The shape enlarged by `factor`, with the Vita's centre at (cx, cy)."""
    return lambda x, y: shape((x - cx) / factor + VITA_X, (y - cy) / factor + VITA_Y) * factor


def vita_body(x, y):
    """Straight at the top and bottom, rounded at the sides (a superellipse)."""
    u, v = max(0.0, abs(x - VITA_X) - BODY_STRAIGHT) / (90.0 - BODY_STRAIGHT), abs(y - VITA_Y) / 41.1
    if u == 0 or v == 0:
        return max((u - 1) * (90.0 - BODY_STRAIGHT), (v - 1) * 41.1)
    p, q = u ** BODY_POWER, v ** BODY_POWER
    f = (p + q) ** (1 / BODY_POWER)
    slope = f ** (1 - BODY_POWER)
    return (f - 1) / math.hypot(slope * p / u / (90.0 - BODY_STRAIGHT), slope * q / v / 41.1)


BODY_STRAIGHT, BODY_POWER = 56.0, 2.0


def mirrored(shape):
    """The shape on the left half, and its mirror image on the right."""
    return lambda x, y: shape(x if x < VITA_X else 2 * VITA_X - x, y)


def vita_shoulders():
    """The shoulder buttons, and the chrome at the lower corners."""
    lower_edge = circle(30.94, 50.97, 13.36)
    angle = math.radians(27)

    def lens(x, y):
        x, y = x - 33.2, y - 133.1
        u, v = x * math.cos(angle) + y * math.sin(angle), y * math.cos(angle) - x * math.sin(angle)
        return math.hypot(u, abs(v) + 9.6) - 11.7  # where two large circles overlap
    return mirrored(union(lambda x, y: max(vita_body(x, y) + 1.1, lower_edge(x, y)), lens))


def vita_front():
    """Everything that is cut out of the body at the front."""
    speaker = union(*(circle(x, y, 0.75) for x, y in (
        (18.2, 104.4), (15.8, 105.7), (20.6, 105.7), (18.2, 107.1), (15.8, 108.5), (20.6, 108.5), (18.2, 109.9))))
    return union(
        box(46.3, 65.02, 107.4, 61.96),
        box(18.1, 82.2, 17.9, 6.7), box(23.7, 76.6, 6.7, 17.9),
        *(circle(x, y, 3.25) for x, y in ((173, 78), (165.6, 85.6), (180.6, 85.6), (173, 92.9))),
        circle(164.3, 72.6, 2.15), circle(32, 107, 6.05), circle(168, 107, 6.05),
        circle(30.6, 121.7, 4.1), circle(165.2, 122, 3.75), circle(174.2, 121.8, 3.55),
        mirrored(speaker), vita_shoulders())


def console(rear):
    """At this size the touch panel is at 233, 38 (494 x 285) in front, and 233, 101 (494 x 202) at the back."""
    size = 4.6
    layers = [(placed(vita_body, size, 480, 192), CONTROL)]
    if rear:
        layers += [
            (placed(union(mirrored(box(17.5, 78, 19, 41, 9.5)), vita_shoulders()), size, 480, 192), GROUND),
            (union(box(225, 93, 510, 218, 16), circle(480, 52, 12)), GROUND),
            (box(233, 101, 494, 202, 9), INK),
            # The pad's pattern of dots, repeated every 26 pixels
            (lambda x, y: math.hypot((x - 233) % 26 - 13, (y - 98) % 26 - 13) - 2
             if 233 <= x < 727 and 98 <= y < 306 else 9.0, BODY),
        ]
    else:
        layers += [(placed(vita_front(), size, 480, 192), GROUND), (box(233, 38, 494, 285), INK)]
    return render(960, 384, layers)


# Output ----------------------------------------------------------------------------------------

def write_png(path, width, height, rows):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(b"".join(b"\0" + row for row in rows), 9)) + chunk(b"IEND", b""))
    print("wrote %s (%dx%d, %d bytes)" % (os.path.normpath(path), width, height, os.path.getsize(path)))


def main():
    make_sprites()
    size, gap = 512, 2
    sheet = [bytearray(size * 4) for _ in range(size)]
    x = y = shelf = 0
    places = {}
    for name, w, h, _, _, rows in sorted(SPRITES, key=lambda s: -s[2]):
        if x + w > size:
            x, y, shelf = 0, y + shelf + gap, 0
        assert y + h <= size, "the sprites do not fit"
        for i, row in enumerate(rows):
            sheet[y + i][x * 4:(x + w) * 4] = row
        places[name] = (x, y)
        x, shelf = x + w + gap, max(shelf, h)
    write_png(os.path.join(ROOT, "ui", "ui.png"), size, size, [bytes(row) for row in sheet])

    with open(os.path.join(ROOT, "src", "ui_sprites.h"), "w", newline="\n") as f:
        f.write("/* Generated by tools/make_ui.py */\n#pragma once\n\ntypedef enum Sprite {\n")
        f.write("".join("    SPRITE_%s,\n" % s[0] for s in SPRITES))
        f.write("    SPRITE_COUNT,\n} Sprite;\n\n/* Place in ui.png, and the offset from the point it is drawn at */\n")
        f.write("static const struct {\n    short x, y, w, h, dx, dy;\n} SpriteRects[SPRITE_COUNT] = {\n")
        for name, w, h, dx, dy, _ in SPRITES:
            f.write("        {%d, %d, %d, %d, %d, %d}, /* %s */\n" % (*places[name], w, h, dx, dy, name))
        f.write("};\n")

    write_png(os.path.join(ROOT, "ui", "console_front.png"), 960, 384, console(False))
    write_png(os.path.join(ROOT, "ui", "console_rear.png"), 960, 384, console(True))


if __name__ == "__main__":
    main()
