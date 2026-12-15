#!/usr/bin/env python3
"""Genera docs/wiring.svg: schema di collegamento delle periferiche sui connettori della WT32-SC01-PLUS.
Uso: python tools/gen_wiring_svg.py
"""
import os

W, H = 680, 590
FONT = "font-family=\"Segoe UI, Helvetica, Arial, sans-serif\""
PIN_FILL, PIN_STROKE, PIN_TEXT = "#F1EFE8", "#5F5E5A", "#2C2C2A"
BLK_FILL, BLK_STROKE, BLK_TITLE, BLK_TEXT = "#E1F5EE", "#0F6E56", "#04342C", "#085041"
RED, GREY, BLUE, AMBER = "#E24B4A", "#888780", "#378ADD", "#BA7517"

o = []
def add(s): o.append(s)

def text(x, y, s, size=14, weight=400, fill="#2C2C2A", anchor="start"):
    add('<text x="%d" y="%d" %s font-size="%d" font-weight="%d" fill="%s" text-anchor="%s" dominant-baseline="central">%s</text>'
        % (x, y, FONT, size, weight, fill, anchor, s))

def pin(y, label):
    add('<rect x="40" y="%d" width="130" height="28" rx="4" fill="%s" stroke="%s" stroke-width="0.8"/>' % (y - 14, PIN_FILL, PIN_STROKE))
    text(52, y, label, 14, 400, PIN_TEXT)

def block(y, h, title, title_y, rows):
    add('<rect x="450" y="%d" width="200" height="%d" rx="8" fill="%s" stroke="%s" stroke-width="0.8"/>' % (y, h, BLK_FILL, BLK_STROKE))
    text(640, title_y, title, 14, 500, BLK_TITLE, "end")
    for ry, label in rows:
        text(462, ry, label, 12, 400, BLK_TEXT)

add('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" width="%d" height="%d" role="img">' % (W, H, W, H))
add('<title>Schema di collegamento delle periferiche</title>')
add('<desc>Connettore Extended IO (J5) della WT32-SC01-PLUS collegato a LED WS2812B, sensore BME280, comando del relè del riscaldamento e pulsante; connettore altoparlante J4; alimentazione 3,3 V del sensore da J3 pin 2.</desc>')
add('<rect width="%d" height="%d" fill="#FFFFFF"/>' % (W, H))

text(40, 30, "Extended IO (J5)", 14, 500)
for i, lab in enumerate(["1 · +5V", "2 · GND", "3 · IO10", "4 · IO11", "5 · IO12", "6 · IO13", "7 · IO14", "8 · IO21"]):
    pin(64 + 36 * i, lab)
text(40, 466, "Speaker (J4)", 14, 500)
pin(492, "1 · SPK+")
pin(528, "2 · SPK-")

def line(d, color):
    add('<path d="%s" fill="none" stroke="%s" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round"/>' % (d, color))

line("M170 64H450", RED)
line("M170 100H450", GREY)
line("M170 136H450", BLUE)
line("M170 172H450", BLUE)
line("M170 208H450", BLUE)
line("M170 280H345V370H450", BLUE)
line("M170 316H310V430H450", BLUE)
line("M170 492H450", AMBER)
line("M170 528H450", AMBER)

block(46, 106, "LED WS2812B", 64, [(64, "+5V"), (100, "GND"), (136, "DIN")])
block(160, 136, "GY-BME280", 172, [(172, "SDA"), (208, "SCL"), (244, "VCC ← J3 pin 2 (+3,3 V)"), (280, "GND ← J5 pin 2")])
block(322, 74, "Relè (2N2222)", 340, [(340, "+5V ← J5 pin 1"), (370, "IN → 1 kΩ → base")])
block(410, 56, "Pulsante", 430, [(430, "SW (altro capo a GND)")])
block(474, 76, "Speaker 4 Ω", 492, [(492, "+"), (528, "-")])
add('</svg>')

out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "wiring.svg")
with open(out, "w", encoding="utf-8", newline="\n") as f:
    f.write("\n".join(o) + "\n")
print("scritto", out)
