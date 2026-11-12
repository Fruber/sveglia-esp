#!/usr/bin/env python3
"""Genera components/ui/icons.c e icons.h: icone A8 (solo trasparenza) per LVGL da Material Icons.

Uso:
    python tools/gen_icons.py <MaterialIcons-Regular.ttf> <MaterialIcons-Regular.codepoints>

Il carattere (Google Material Icons, licenza Apache 2.0) si scarica da
https://github.com/google/material-design-icons/tree/master/font e non e' nel repository.
Richiede Pillow. Le icone si colorano da codice con image_recolor.
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

# (nome in icons.h, nome Material Icons, lato in pixel)
ICONS = [
    ("home", "home", 40),
    ("radio", "radio", 40),
    ("lightbulb", "lightbulb", 40),
    ("alarm", "alarm", 40),
    ("settings", "settings", 40),
    ("radio", "radio", 32),
    ("lightbulb", "lightbulb", 32),
]
FILL = 0.92   # quanto del lato occupa il glifo


def load_codepoints(path):
    cps = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            parts = line.split()
            if len(parts) == 2:
                cps[parts[0]] = int(parts[1], 16)
    return cps


def render(ttf, cp, side):
    ch = chr(cp)
    size = side
    for _ in range(3):   # adatta la dimensione del carattere in modo che il glifo riempia il lato
        font = ImageFont.truetype(ttf, size)
        l, t, r, b = font.getbbox(ch)
        size = max(1, round(size * side * FILL / max(r - l, b - t)))
    font = ImageFont.truetype(ttf, size)
    l, t, r, b = font.getbbox(ch)
    img = Image.new("L", (side, side), 0)
    x = (side - (r - l)) / 2 - l
    y = (side - (b - t)) / 2 - t
    ImageDraw.Draw(img).text((x, y), ch, font=font, fill=255)
    return img


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    ttf, cp_file = sys.argv[1], sys.argv[2]
    cps = load_codepoints(cp_file)
    out_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "components", "ui")

    c = ['/* GENERATO da tools/gen_icons.py: non modificare a mano.',
         ' * Icone: Google Material Icons (Apache License 2.0). Immagini A8: si colorano con image_recolor. */',
         '#include "icons.h"', '']
    h = ['/* GENERATO da tools/gen_icons.py: non modificare a mano. */',
         '#pragma once', '#include "lvgl.h"', '']
    for name, mat, side in ICONS:
        if mat not in cps:
            sys.exit("icona non trovata nel file dei codepoint: " + mat)
        data = render(ttf, cps[mat], side).tobytes()
        sym = "icon_%s_%d" % (name, side)
        rows = []
        for i in range(0, len(data), 24):
            rows.append("    " + ", ".join("0x%02x" % v for v in data[i:i + 24]) + ",")
        c.append("static const uint8_t %s_map[] __attribute__((aligned(4))) = {" % sym)
        c.extend(rows)
        c.append("};")
        c.append("const lv_image_dsc_t %s = {" % sym)
        c.append("    .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8, .flags = 0, "
                 ".w = %d, .h = %d, .stride = %d}," % (side, side, side))
        c.append("    .data_size = %d," % len(data))
        c.append("    .data = %s_map," % sym)
        c.append("};")
        c.append("")
        h.append("extern const lv_image_dsc_t %s;   /* %s, %dx%d */" % (sym, mat, side, side))

    with open(os.path.join(out_dir, "icons.c"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(c))
    with open(os.path.join(out_dir, "icons.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(h) + "\n")
    print("generate %d icone in components/ui/icons.c/.h" % len(ICONS))


if __name__ == "__main__":
    main()
