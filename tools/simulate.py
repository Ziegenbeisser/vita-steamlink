#!/usr/bin/env python3
"""Runs the app's own code on the PC against a scripted Steam host and scripted buttons.

    python tools/simulate.py [--font FILE] [--bold FILE] OUTPUT_DIR

Writes a picture of every screen and a contact sheet, and reports layout and logic problems. The
Vita's fonts are not available on a PC, so text is drawn with a stand-in; try a wide one as well
(Verdana) to see that the layout has room to spare. Needs Pillow; on Windows gcc is used from WSL.
"""
import argparse
import os
import struct
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
CAP_HEIGHTS = (15.5, 19.5, 25.0, 67.0)  # as in src/text.c


def sized(path, cap):
    size = cap * 100 / -ImageFont.truetype(path, 100).getbbox("H", anchor="ls")[1]
    return ImageFont.truetype(path, size)


def bake_font(regular, bold, path):
    with open(path, "wb") as f:
        for i, cap in enumerate(CAP_HEIGHTS):
            font = sized(regular if i < 2 else bold, cap)
            for code in range(32, 256):
                char = chr(code)
                x0, y0, x1, y1 = font.getbbox(char, anchor="ls")
                w, h = max(0, int(x1 - x0) + 2), max(0, int(y1 - y0) + 2)
                image = Image.new("L", (w, h))
                ImageDraw.Draw(image).text((1 - int(x0), 1 - int(y0)), char, 255, font, anchor="ls")
                f.write(struct.pack("<5i", int(x0) - 1, 1 - int(y0), w, h, round(font.getlength(char) * 64)))
                f.write(image.tobytes())


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("output")
    parser.add_argument("--font", default="C:/Windows/Fonts/segoeui.ttf")
    parser.add_argument("--bold", default="C:/Windows/Fonts/segoeuib.ttf")
    args = parser.parse_args()
    work = os.path.abspath(args.output)
    os.makedirs(os.path.join(work, "data"), exist_ok=True)
    os.makedirs(os.path.join(work, "out"), exist_ok=True)
    for name in os.listdir(os.path.join(work, "out")):
        os.remove(os.path.join(work, "out", name))
    bake_font(args.font, args.bold, os.path.join(work, "data", "font.bin"))
    for name in ("ui.png", "console_front.png", "console_rear.png"):
        image = Image.open(os.path.join(ROOT, "ui", name)).convert("RGBA")
        with open(os.path.join(work, "data", name + ".rgba"), "wb") as f:
            f.write(struct.pack("<2i", *image.size) + image.tobytes())

    def unix(path):
        path = path.replace("\\", "/")
        return "/mnt/%s%s" % (path[0].lower(), path[2:]) if os.name == "nt" else path
    command = 'T=$(mktemp -d); bash "$0/tools/simulator/build.sh" "$T" && cd "$1" && "$T/simulator"; R=$?; rm -rf "$T"; exit $R'
    shell = ["wsl", "-d", os.environ.get("WSL_DISTRO", "Ubuntu-22.04"), "--"] if os.name == "nt" else []
    script = os.path.join(work, "run.sh")
    with open(script, "w", newline="\n") as f:
        f.write(command.replace("$0", unix(ROOT)).replace("$1", unix(work)) + "\n")
    result = subprocess.run(shell + ["bash", unix(script)])

    shots = sorted(n for n in os.listdir(os.path.join(work, "out")) if n.endswith(".ppm"))
    for name in shots:
        path = os.path.join(work, "out", name)
        Image.open(path).save(path[:-4] + ".png")
        os.remove(path)
    print("%d pictures in %s" % (len(shots), os.path.join(work, "out")))
    return result.returncode


if __name__ == "__main__":
    sys.exit(main())
