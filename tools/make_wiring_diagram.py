#!/usr/bin/env python3
"""Generates docs/public/wiring-diagram.svg (self-contained, no scripts, no external resources).

Usage: tools/make_wiring_diagram.py [OUT.svg]   (default docs/public/wiring-diagram.svg)
Pins must match firmware/central/src/board_pins.h. PNG: headless Chrome, --force-device-scale-factor=2,
--window-size=2100,1340, then crop to 4200x2350.
"""
import os
import sys

W, H = 2100, 1175
out = []
def a(s): out.append(s)

FONT = "font-family=\"Helvetica, Arial, sans-serif\""
def text(x, y, s, size=18, weight="normal", anchor="start", fill="#000"):
    s = s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
    a(f'<text x="{x}" y="{y}" font-size="{size}" font-weight="{weight}" text-anchor="{anchor}" fill="{fill}">{s}</text>')
def line(x1, y1, x2, y2, color, w=4, dash=None):
    d = f' stroke-dasharray="{dash}"' if dash else ""
    a(f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" stroke="{color}" stroke-width="{w}" stroke-linecap="round"{d}/>')
def poly(points, color, w=4):
    p = " ".join(f"{x},{y}" for x, y in points)
    a(f'<polyline points="{p}" fill="none" stroke="{color}" stroke-width="{w}" stroke-linejoin="round" stroke-linecap="round"/>')
def wire(points, color):
    if color == "#ffffff":  # white wire: outlined
        poly(points, "#000", 7); poly(points, "#fff", 4)
    else:
        poly(points, color, 4)
def dot(x, y, r=7):
    a(f'<circle cx="{x}" cy="{y}" r="{r}" fill="#000"/>')
def box(x, y, w, h, fill="#fff", stroke="#000", sw=3, rx=8):
    a(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{rx}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}"/>')
def resistor_v(x, y1, y2, label, color):
    """Vertical wire from y1 to y2 with a resistor box in the middle."""
    m = (y1 + y2) / 2
    line(x, y1, x, m - 22, color); line(x, m + 22, x, y2, color)
    box(x - 11, m - 22, 22, 44, rx=2, sw=3)
    text(x + 18, m + 6, label, 17, "bold")
def resistor_h(x1, x2, y, label, color, above=True):
    m = (x1 + x2) / 2
    line(x1, y, m - 24, y, color); line(m + 24, y, x2, y, color)
    box(m - 24, y - 10, 48, 20, rx=2, sw=3)
    text(m, y - 16 if above else y + 32, label, 17, "bold", "middle")
def cap_h(x1, x2, y, label, color):
    m = (x1 + x2) / 2
    line(x1, y, m - 6, y, color); line(m + 6, y, x2, y, color)
    line(m - 6, y - 14, m - 6, y + 14, "#000", 4); line(m + 6, y - 14, m + 6, y + 14, "#000", 4)
    text(m, y + 34, label, 17, "bold", "middle")

# ---- rails (board pins) ---------------------------------------------------------------------------------------
X0, X1 = 300, 2080
RAILS = [  # key, label, colour, y
    ("3V3", "3V3", "#d40000", 340),
    ("5V", "5V", "#e06a00", 390),
    ("8", "pin 8  SDA", "#0050d0", 440),
    ("9", "pin 9  SCL", "#a87800", 490),
    ("4", "pin 4  1-Wire", "#008a3a", 540),
    ("1", "pin 1  current", "#7a2bbf", 590),
    ("6", "pin 6  water A", "#007c80", 640),
    ("2", "pin 2  water sense", "#8b4513", 690),
    ("7", "pin 7  water B", "#c0157a", 740),
    ("GND", "GND", "#000000", 850),
]
Y = {k: y for k, _, _, y in RAILS}
C = {k: c for k, _, c, _ in RAILS}

a(f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}" {FONT}>')
a('<title>Knot Worried monitor: wiring diagram</title>')
a(f'<rect x="0" y="0" width="{W}" height="{H}" fill="#ffffff"/>')

text(30, 44, "Knot Worried monitor — wiring diagram", 32, "bold")
text(30, 76, "Board: ESP32-S3 N16R8. Pin names as printed on the board. Lines that cross connect ONLY where there is a dot.", 19)

# board block
box(20, 300, 270, 600, fill="#f2f2f2", sw=4)
text(155, 335 - 60, "ESP32-S3 board", 24, "bold", "middle")
text(155, 880, "(N16R8)", 18, "normal", "middle")
for k, label, color, y in RAILS:
    line(X0, y, X1, y, color, 6)
    a(f'<rect x="268" y="{y-11}" width="22" height="22" fill="{color}" stroke="#000" stroke-width="2"/>')
    text(258, y + 7, label, 19, "bold", "end")
    text(1745, y - 10, label, 15, "bold", "end", color)

# module box helper: returns x of each named pin at the bottom edge
TOP, MOD_H = 120, 90
def module(x, w, title, sub, pins):
    box(x, TOP, w, MOD_H, fill="#fffbe6", sw=3)
    text(x + w / 2, TOP + 30, title, 21, "bold", "middle")
    if sub:
        text(x + w / 2, TOP + 54, sub, 16, "normal", "middle")
    xs = {}
    step = w / (len(pins) + 1)
    for i, p in enumerate(pins):
        px = round(x + step * (i + 1))
        xs[p] = px
        text(px, TOP + MOD_H - 8, p, 15, "bold", "middle")
    return xs
BOT = TOP + MOD_H

def drop(px, rail, color=None):
    color = color or C[rail]
    line(px, BOT, px, Y[rail], color)
    dot(px, Y[rail])

# 1. DS3231
m = module(330, 220, "Clock DS3231", "+ CR2032 battery", ["VCC", "GND", "SDA", "SCL"])
drop(m["VCC"], "3V3"); drop(m["GND"], "GND"); drop(m["SDA"], "8"); drop(m["SCL"], "9")

# 2. INA226
m = module(580, 260, "Voltage INA226", "up to 36 V (12/24 V)", ["VCC", "GND", "SDA", "SCL", "VBUS"])
drop(m["VCC"], "3V3"); drop(m["GND"], "GND"); drop(m["SDA"], "8"); drop(m["SCL"], "9")
vx = m["VBUS"]
resistor_v(vx, BOT, 270, "", "#d40000")
text(vx + 16, 244, "1 kΩ", 17, "bold")
a(f'<polygon points="{vx},{268} {vx-9},{286} {vx+9},{286}" fill="#d40000"/>')
text(vx + 14, 300, "to battery +", 16, "bold", "start", "#d40000")
text(vx + 14, 320, "12/24 V only", 16, "bold", "start", "#d40000")

# 3. SHT
m = module(880, 200, "Humidity", "SHT31 / SHT4x (optional)", ["VCC", "GND", "SDA", "SCL"])
drop(m["VCC"], "3V3"); drop(m["GND"], "GND"); drop(m["SDA"], "8"); drop(m["SCL"], "9")

# 4. DS18B20
m = module(1110, 190, "Temperature", "DS18B20 (optional)", ["red", "yel", "blk"])
rx_, yx, bx = m["red"], m["yel"], m["blk"]
line(rx_, BOT, rx_, Y["3V3"], "#d40000"); dot(rx_, Y["3V3"])
line(yx, BOT, yx, Y["4"], "#c8a000"); dot(yx, Y["4"])
line(bx, BOT, bx, Y["GND"], "#000"); dot(bx, Y["GND"])
dot(rx_, 260); dot(yx, 260)
resistor_h(rx_, yx, 260, "", "#000")
text(yx + 10, 292, "4.7 kΩ", 17, "bold")

# 5. current sensor
m = module(1330, 400, "Current sensor HSTS016L", "50 A, 5 V version (around ONE pump wire)", ["red", "black", "yellow", "white"])
rx_, bx, yx, wx = m["red"], m["black"], m["yellow"], m["white"]
line(rx_, BOT, rx_, Y["5V"], "#d40000"); dot(rx_, Y["5V"])
line(bx, BOT, bx, Y["GND"], "#000"); dot(bx, Y["GND"])
resistor_v(yx, BOT, 262, "10 kΩ", "#c8a000")
line(yx, 262, yx, Y["1"], "#c8a000"); dot(yx, Y["1"])
dot(yx, 276); dot(bx, 276)
resistor_h(bx, yx, 276, "", "#000")
text(bx - 12, 282, "10 kΩ", 17, "bold", "end")
dot(yx, 312); dot(bx, 312)
cap_h(bx, yx, 312, "", "#000")
text((bx + yx) / 2, 342 - 4, "", 1)
text(bx - 12, 318, "100 nF (optional)", 15, "bold", "end")
wire([(wx, BOT), (wx, 246)], "#ffffff")
line(wx - 10, 246 - 10, wx + 10, 246 + 10, "#000", 4); line(wx - 10, 246 + 10, wx + 10, 246 - 10, "#000", 4)
text(wx + 18, 236, "white (Vref):", 16, "bold")
text(wx + 18, 256, "NOT connected", 16, "bold", "start", "#d40000")

# 6. water sensor (electrodes) - below the rails, right side
EX = 1740
box(EX, 930, 345, 175, fill="#e8f4ff", sw=3)
text(EX + 12, 958, "Bilge water sensor", 21, "bold")
text(EX + 12, 982, "electrodes 1 and 2", 16)
e1, e2 = 1960, 2040
for ex, lab in ((e1, "1"), (e2, "2")):
    a(f'<rect x="{ex-9}" y="1010" width="18" height="75" fill="#9aa4ad" stroke="#000" stroke-width="2"/>')
    text(ex - 16, 1070, lab, 20, "bold", "end")
nx, n2 = 1880, 1790
poly([(e1, 1010), (e1, 900), (nx, 900)], "#007c80")
dot(nx, 900)
text(nx + 10, 920, "N", 18, "bold")
resistor_v(nx, 900, Y["6"], "10 kΩ", "#007c80")
dot(nx, Y["6"])
poly([(nx, 900), (n2, 900)], "#8b4513")
resistor_v(n2, 900, Y["2"], "1 kΩ", "#8b4513")
dot(n2, Y["2"])
resistor_v(e2, 1010, Y["7"], "1 kΩ", "#c0157a")
dot(e2, Y["7"])

# 7. power - bottom left, outputs go up just right of the board
box(20, 920, 1000, 185, fill="#fff0f0", sw=3)
text(372, 948, "Power on the boat (test on the bench with USB only first)", 19, "bold")
# converter
a('<rect x="40" y="965" width="210" height="80" rx="6" fill="#fff" stroke="#000" stroke-width="3"/>')
text(130, 992, "Step-down", 17, "bold", "middle")
text(130, 1013, "converter", 17, "bold", "middle")
text(240, 991, "OUT+", 13, "bold", "end", "#e06a00"); text(240, 1031, "OUT−", 13, "bold", "end")
text(52, 1036, "IN−  IN+", 14, "bold")
poly([(250, 985), (312, 985), (312, Y["5V"])], "#e06a00"); dot(312, Y["5V"])
poly([(250, 1025), (345, 1025), (345, Y["GND"])], "#000"); dot(345, Y["GND"])
text(320, 905, "5 V", 16, "bold", "start", "#e06a00")
text(353, 880, "GND", 16, "bold")
# fuse and battery
poly([(70, 1045), (70, 1095), (720, 1095), (720, 1060)], "#000")
poly([(110, 1045), (110, 1078), (545, 1078)], "#d40000")
a('<rect x="545" y="1066" width="60" height="24" rx="12" fill="#fff" stroke="#000" stroke-width="3"/>')
text(575, 1084, "1 A", 16, "bold", "middle")
text(575, 1058, "fuse", 16, "bold", "middle")
text(372, 986, "Fuse 1 A, close to battery +", 15, "bold", "start", "#b00000")
text(372, 1006, "DC rating ≥ 32 V (12/24 V)", 15, "bold", "start", "#b00000")
text(372, 1026, "≥ 60 V DC on 48 V systems", 15, "bold", "start", "#b00000")
poly([(605, 1078), (650, 1078), (650, 1060)], "#d40000")
a('<rect x="620" y="975" width="140" height="85" rx="6" fill="#fff" stroke="#000" stroke-width="3"/>')
text(690, 1005, "Battery", 18, "bold", "middle")
text(690, 1028, "12–48 V DC", 16, "normal", "middle")
text(650, 1052, "+", 22, "bold", "middle", "#d40000"); text(720, 1052, "−", 22, "bold", "middle")

for i, t in enumerate(["After the fuse:", "1 kΩ → INA226 VBUS", "(12/24 V only,", "never on 48 V;", "24 V: + TVS SMBJ30A", "VBUS → GND)"]):
    text(780, 985 + i * 19, t, 15, "bold", "start", "#d40000")
# legend
text(30, 1137, "Never 5 V or battery voltage straight on a numbered pin. Current sensor around ONE pump wire. No USB while powered from the converter.", 17, "bold", "start", "#b00000")
text(30, 1164, "Check polarity with a multimeter before connecting (battery voltage without a minus sign). Use a converter with reverse-polarity protection or a Schottky diode (see the guide).", 17, "bold", "start", "#b00000")
a('</svg>')

open(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "docs", "public", "wiring-diagram.svg"), "w").write("\n".join(out) + "\n")
