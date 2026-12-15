#!/usr/bin/env python3
"""Genera docs/relay.svg (comando del rele' con 2N2222) e docs/transistor-pinout.svg.
Uso: python tools/gen_relay_svg.py
"""
import os

FONT = 'font-family="Segoe UI, Helvetica, Arial, sans-serif"'
INK, MUTED, FILL, EDGE = "#2C2C2A", "#5F5E5A", "#F1EFE8", "#5F5E5A"
RED, GREY, BLUE, AMBER = "#E24B4A", "#888780", "#378ADD", "#BA7517"


class Svg:
    def __init__(self, w, h, title, desc):
        self.o = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" width="%d" height="%d" role="img">' % (w, h, w, h),
                  "<title>%s</title>" % title, "<desc>%s</desc>" % desc,
                  '<rect width="%d" height="%d" fill="#FFFFFF"/>' % (w, h)]

    def add(self, s):
        self.o.append(s)

    def text(self, x, y, s, size=14, weight=400, fill=INK, anchor="start"):
        self.add('<text x="%d" y="%d" %s font-size="%d" font-weight="%d" fill="%s" text-anchor="%s" '
                 'dominant-baseline="central">%s</text>' % (x, y, FONT, size, weight, fill, anchor, s))

    def line(self, d, color=INK, width=1.6, dash=""):
        extra = ' stroke-dasharray="%s"' % dash if dash else ""
        self.add('<path d="%s" fill="none" stroke="%s" stroke-width="%s" stroke-linecap="round" '
                 'stroke-linejoin="round"%s/>' % (d, color, width, extra))

    def box(self, x, y, w, h, fill=FILL, stroke=EDGE, rx=8):
        self.add('<rect x="%d" y="%d" width="%d" height="%d" rx="%d" fill="%s" stroke="%s" stroke-width="0.8"/>'
                 % (x, y, w, h, rx, fill, stroke))

    def dot(self, x, y, color=INK, r=3.5):
        self.add('<circle cx="%d" cy="%d" r="%s" fill="%s"/>' % (x, y, r, color))

    def save(self, name):
        out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", name)
        with open(out, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(self.o + ["</svg>"]) + "\n")
        print("scritto", out)


def relay():
    s = Svg(680, 390, "Heating relay wiring",
            "GPIO14 drives a 2N2222 through 1 kOhm; the transistor switches a 5 V relay coil with a flyback diode; "
            "the relay COM and NO contacts go to the boiler room thermostat terminals.")
    s.box(30, 35, 130, 330)
    s.text(95, 150, "WT32-SC01-PLUS", 13, 600, INK, "middle")
    s.text(95, 170, "connector J5", 12, 400, MUTED, "middle")
    s.text(152, 60, "+5 V · pin 1", 12, 400, INK, "end")
    s.text(152, 250, "IO14 · pin 7", 12, 400, INK, "end")
    s.text(152, 340, "GND · pin 2", 12, 400, INK, "end")
    s.line("M160 60H360V110", RED)
    s.line("M270 60V121", RED)
    s.line("M270 145V200H360")
    s.line("M360 160V226L345 241")
    s.line("M345 234V266", INK, 3)
    s.line("M160 250H220", BLUE)
    s.line("M290 250H345", BLUE)
    s.line("M345 259L360 274")
    s.add('<path d="M360 274l-12 -3l9 -9z" fill="%s"/>' % INK)   # freccia NPN sull'emettitore
    s.line("M360 274V340H160", GREY)
    s.line("M190 250V270M190 320V340", GREY)
    s.box(220, 240, 70, 20, "#FFFFFF", INK, 2)     # 1 kOhm
    s.box(180, 270, 20, 50, "#FFFFFF", INK, 2)     # 10 kOhm
    s.add('<circle cx="354" cy="250" r="28" fill="none" stroke="%s" stroke-width="1.2"/>' % INK)
    s.line("M258 121H282")
    s.add('<path d="M258 145H282L270 121Z" fill="none" stroke="%s" stroke-width="1.6"/>' % INK)
    s.box(340, 110, 40, 50, "#FFFFFF", INK, 2)     # bobina
    s.line("M325 88H495V184H325Z", GREY, 1, "6 5")  # corpo del rele'
    s.line("M470 110H560M470 160H560", AMBER)
    s.line("M470 160L452 118", AMBER)
    s.line("M380 135H458", GREY, 1, "3 4")
    for p in [(270, 60), (360, 200), (190, 250), (190, 340)]:
        s.dot(*p)
    s.dot(470, 110, AMBER)
    s.dot(470, 160, AMBER)
    s.text(372, 74, "Relay G5LE, 5 V coil", 14, 600)
    s.text(390, 122, "coil", 12, 400, MUTED)
    s.text(528, 101, "NO", 12, 600, INK, "middle")
    s.text(528, 175, "COM", 12, 600, INK, "middle")
    s.box(560, 85, 100, 100)
    s.text(610, 120, "Boiler", 14, 600, INK, "middle")
    s.text(610, 142, "TA terminals", 12, 400, MUTED, "middle")
    s.text(610, 162, "22 V AC", 12, 400, MUTED, "middle")
    s.text(250, 127, "1N4007 diode", 12, 400, INK, "end")
    s.text(250, 143, "band to +5 V", 12, 400, MUTED, "end")
    s.text(255, 228, "1 kΩ", 12, 400, INK, "middle")
    s.text(208, 296, "10 kΩ", 12)
    s.text(394, 254, "2N2222", 14, 600)
    s.text(320, 240, "B", 12, 600, INK, "middle")
    s.text(372, 216, "C", 12, 600)
    s.text(372, 298, "E", 12, 600)
    s.save("relay.svg")


def pinout():
    s = Svg(680, 320, "2N2222 TO-92 pinout and multimeter check",
            "Flat face towards you and legs down, the usual order is emitter, base, collector. In diode test the red "
            "probe on the base reads about 0.6 to 0.7 V towards both other legs.")
    s.text(150, 30, "Front view (flat face)", 14, 600, INK, "middle")
    s.box(95, 55, 110, 105, "#444441", INK, 6)
    s.text(150, 100, "2N2222", 14, 600, "#FFFFFF", "middle")
    s.line("M115 160V240M150 160V240M185 160V240", GREY, 4)
    for x, t in [(115, "E"), (150, "B"), (185, "C")]:
        s.text(x, 262, t, 15, 700, INK, "middle")
    s.text(150, 288, "usual order: check it", 12, 400, MUTED, "middle")
    s.text(345, 30, "Bottom view", 14, 600, INK, "middle")
    s.text(345, 74, "flat face up", 12, 400, MUTED, "middle")
    s.add('<path d="M295 90H395A50 50 0 0 1 295 90Z" fill="%s" stroke="%s" stroke-width="1"/>' % (FILL, INK))
    for x, t in [(317, "E"), (345, "B"), (373, "C")]:
        s.dot(x, 104, INK, 5)
        s.text(x, 165, t, 15, 700, INK, "middle")
    s.text(545, 30, "Multimeter, diode test", 14, 600, INK, "middle")
    for y, a, b in [(55, "Red probe on B", "keep it on the base"),
                    (125, "Black on E: 0.6-0.7 V", "slightly higher reading"),
                    (189, "Black on C: 0.6-0.7 V", "slightly lower reading")]:
        s.box(450, y, 190, 52)
        s.text(545, y + 19, a, 13, 600, INK, "middle")
        s.text(545, y + 37, b, 12, 400, MUTED, "middle")
    s.text(545, 266, "Between E and C: no reading", 12, 400, MUTED, "middle")
    s.save("transistor-pinout.svg")


relay()
pinout()
