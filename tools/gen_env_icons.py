#!/usr/bin/env python3
"""Genera components/ui/icons_env.c e icons_env.h: icone A8 disegnate a mano (termometro, goccia, manometro, cronometro)
per i valori del sensore BME280. Non servono font esterni, solo Pillow.

Uso: python tools/gen_env_icons.py
"""
import math
import os

from PIL import Image, ImageDraw

SIDE = 28
SS = 8   # supersampling per avere bordi lisci


def new():
    return Image.new("L", (SIDE * SS, SIDE * SS), 0)


def p(v):
    return int(round(v * SS))


def thermometer():
    img = new()
    d = ImageDraw.Draw(img)
    # stelo: rettangolo arrotondato; bulbo: cerchio; il vuoto interno mostra il livello
    d.rounded_rectangle([p(10.5), p(2), p(17.5), p(19)], radius=p(3.5), fill=255)
    d.ellipse([p(6.5), p(15), p(21.5), p(26)], fill=255)
    d.rounded_rectangle([p(12.6), p(6), p(15.4), p(18)], radius=p(1.4), fill=0)   # canale vuoto sopra il livello
    # tacche a destra
    for y in (5, 9, 13):
        d.rectangle([p(19.5), p(y), p(23.5), p(y + 1.4)], fill=255)
    return img


def drop():
    img = new()
    d = ImageDraw.Draw(img)
    cx, cy, r = 14, 17.5, 8
    d.ellipse([p(cx - r), p(cy - r), p(cx + r), p(cy + r)], fill=255)
    # punta: triangolo tangente al cerchio
    tip = (cx, 2)
    ang = math.acos(r / (cy - tip[1]))
    pts = [tip,
           (cx + r * math.sin(ang), cy - r * math.cos(ang)),
           (cx - r * math.sin(ang), cy - r * math.cos(ang))]
    d.polygon([(x * SS, y * SS) for x, y in pts], fill=255)
    # riflesso
    d.arc([p(cx - 5), p(cy - 5), p(cx + 5), p(cy + 5)], start=100, end=170, fill=0, width=p(1.6))
    return img


def gauge():
    img = new()
    d = ImageDraw.Draw(img)
    cx, cy, r = 14, 15, 11.5
    d.arc([p(cx - r), p(cy - r), p(cx + r), p(cy + r)], start=150, end=390, fill=255, width=p(2.6))
    # tacche
    for a in (180, 225, 270, 315, 360):
        rad = math.radians(a)
        x1, y1 = cx + (r - 3.2) * math.cos(rad), cy + (r - 3.2) * math.sin(rad)
        x2, y2 = cx + (r - 6) * math.cos(rad), cy + (r - 6) * math.sin(rad)
        d.line([(x1 * SS, y1 * SS), (x2 * SS, y2 * SS)], fill=255, width=p(1.4))
    # lancetta
    rad = math.radians(300)
    d.line([(cx * SS, cy * SS), ((cx + 7.5 * math.cos(rad)) * SS, (cy + 7.5 * math.sin(rad)) * SS)], fill=255, width=p(2.2))
    d.ellipse([p(cx - 2.4), p(cy - 2.4), p(cx + 2.4), p(cy + 2.4)], fill=255)
    return img


def stopwatch():
    img = new()
    d = ImageDraw.Draw(img)
    cx, cy, r = 14, 16, 10
    d.ellipse([p(cx - r), p(cy - r), p(cx + r), p(cy + r)], outline=255, width=p(2.4))
    d.rounded_rectangle([p(11), p(1.5), p(17), p(4.2)], radius=p(1), fill=255)       # pulsante in alto
    d.rectangle([p(13), p(3.5), p(15), p(6)], fill=255)
    d.line([(p(22.5), p(7)), (p(24.5), p(9))], fill=255, width=p(2))                   # pulsante laterale
    d.line([(p(cx), p(cy)), (p(cx + 3.6), p(cy - 5.4))], fill=255, width=p(2.2))       # lancetta
    d.ellipse([p(cx - 1.8), p(cy - 1.8), p(cx + 1.8), p(cy + 1.8)], fill=255)
    return img


def flame():
    img = new()
    d = ImageDraw.Draw(img)
    # fiamma: goccia con punta in alto leggermente piegata, e fiamma interna vuota
    cx, cy, r = 14, 18, 8.5
    d.ellipse([p(cx - r), p(cy - r), p(cx + r), p(cy + r)], fill=255)
    pts = [(16.5, 1.5), (cx + r * 0.95, cy - 3), (cx - r * 0.95, cy - 3), (10.5, 9)]
    d.polygon([(x * SS, y * SS) for x, y in pts], fill=255)
    d.ellipse([p(cx - 3.6), p(cy - 0.5), p(cx + 3.6), p(cy + 6.7)], fill=0)
    d.polygon([(x * SS, y * SS) for x, y in [(cx, cy - 4.5), (cx + 3.4, cy + 3), (cx - 3.4, cy + 3)]], fill=0)
    return img


def calendar():
    img = new()
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([p(3), p(5), p(25), p(25)], radius=p(3), outline=255, width=p(2.2))
    d.rectangle([p(3), p(5), p(25), p(10.5)], fill=255)
    for x in (9, 19):
        d.rounded_rectangle([p(x - 1), p(2), p(x + 1), p(7)], radius=p(1), fill=255)
    for yy in (14.5, 19.5):
        for xx in (8, 13, 18):
            d.rectangle([p(xx), p(yy), p(xx + 2.4), p(yy + 2.4)], fill=255)
    return img


ICONS = [("heat", flame, 40), ("heat", flame, 28), ("cal", calendar, 28), ("temp", thermometer, 28), ("hum", drop, 28), ("press", gauge, 28), ("timer", stopwatch, 40)]


def main():
    out_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "components", "ui")
    c = ['/* GENERATO da tools/gen_env_icons.py: non modificare a mano. */', '#include "icons_env.h"', '']
    h = ['/* GENERATO da tools/gen_env_icons.py: non modificare a mano. */', '#pragma once', '#include "lvgl.h"', '']
    for name, fn, side in ICONS:
        img = fn().resize((side, side), Image.LANCZOS)
        data = img.tobytes()
        sym = "icon_%s_%d" % (name, side)
        c.append("static const uint8_t %s_map[] __attribute__((aligned(4))) = {" % sym)
        for i in range(0, len(data), 24):
            c.append("    " + ", ".join("0x%02x" % v for v in data[i:i + 24]) + ",")
        c.append("};")
        c.append("const lv_image_dsc_t %s = {" % sym)
        c.append("    .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8, .flags = 0, "
                 ".w = %d, .h = %d, .stride = %d}," % (side, side, side))
        c.append("    .data_size = %d," % len(data))
        c.append("    .data = %s_map," % sym)
        c.append("};")
        c.append("")
        h.append("extern const lv_image_dsc_t %s;   /* %dx%d */" % (sym, side, side))
        # anteprima ASCII per controllo
        for y in range(0, side, 2):
            print("".join("#" if img.getpixel((x, y)) > 128 else "." for x in range(side)))
        print()
    with open(os.path.join(out_dir, "icons_env.c"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(c))
    with open(os.path.join(out_dir, "icons_env.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(h) + "\n")


if __name__ == "__main__":
    main()
