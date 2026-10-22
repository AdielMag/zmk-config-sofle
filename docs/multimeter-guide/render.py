"""Renders for the Sofle (PandaKB Sofle RGB MX v1 + SuperMini nRF52840) multimeter guide.
Run: python render.py  -> PNGs in ./renders
"""
import os
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch, Rectangle, Circle, FancyArrowPatch

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "renders")
os.makedirs(OUT, exist_ok=True)

BG = "#111418"; PCB = "#1b1f27"; FG = "#e8e8e8"; DIM = "#8a93a3"
RED = "#ff4d4d"; BLK = "#3a3a3a"; GRN = "#3ddc84"; YEL = "#ffd23f"; BLU = "#4da3ff"; ORG = "#ff9f43"; PUR = "#c38bff"


def fig(w, h, title, sub=None):
    f = plt.figure(figsize=(w, h), dpi=150, facecolor=BG)
    ax = f.add_axes([0, 0, 1, 1]); ax.set_xlim(0, w * 10); ax.set_ylim(0, h * 10); ax.axis("off")
    ax.set_facecolor(BG)
    ax.text(4, h * 10 - 5, title, color=FG, fontsize=20, weight="bold", va="center")
    if sub:
        ax.text(4, h * 10 - 10, sub, color=DIM, fontsize=11, va="center")
    return f, ax


def box(ax, x, y, w, h, text, fc=PCB, ec=FG, tc=FG, fs=10, lw=1.5, bold=False):
    ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle="round,pad=0.4,rounding_size=1.2", fc=fc, ec=ec, lw=lw))
    ax.text(x + w / 2, y + h / 2, text, color=tc, fontsize=fs, ha="center", va="center",
            weight="bold" if bold else "normal", linespacing=1.35)


def arrow(ax, x1, y1, x2, y2, c=FG, lw=2, style="-|>", ls="-"):
    ax.add_patch(FancyArrowPatch((x1, y1), (x2, y2), arrowstyle=style, mutation_scale=16, color=c, lw=lw, linestyle=ls))


def save(f, name):
    p = os.path.join(OUT, name); f.savefig(p, facecolor=BG); plt.close(f); print("wrote", p)


# ---------------------------------------------------------------- 1. power tree
def power_tree():
    f, ax = fig(16, 9, "1 · Where VCC comes from (and what can kill it)",
                "SuperMini nRF52840 on Sofle RGB. The MCU running (blue LED, keys type) does NOT mean the VCC pin works.")
    box(ax, 4, 58, 22, 12, "USB-C 5V", ec=BLU, bold=True, fs=12)
    box(ax, 4, 34, 22, 14, "LiPo battery\nJST on PCB\n(red = B+ !)", ec=ORG, bold=True, fs=11)
    box(ax, 32, 34, 18, 14, "PCB power\nswitch ON/OFF", ec=ORG)
    box(ax, 56, 46, 22, 16, "SuperMini\ncharger + B+/RAW pin\n(3.7-4.2V)", ec=ORG)
    box(ax, 84, 46, 22, 16, "3.3V regulator\n(LDO)\n= VDD pad on back", ec=GRN)
    box(ax, 84, 18, 22, 16, "nRF52840 MCU\nruns from VDD", ec=GRN)
    box(ax, 112, 46, 20, 16, "P0.13 switch\n(MOSFET)\n'ext_power'", ec=YEL, bold=True)
    box(ax, 138, 46, 18, 16, "VCC pin\n3.3V switched", ec=RED, bold=True, fs=12)
    arrow(ax, 26, 64, 66, 62.5, BLU); arrow(ax, 26, 41, 32, 41, ORG); arrow(ax, 50, 41, 60, 46, ORG)
    arrow(ax, 78, 54, 84, 54, GRN); arrow(ax, 95, 46, 95, 34, GRN); arrow(ax, 106, 54, 112, 54, GRN)
    arrow(ax, 132, 54, 138, 54, YEL); arrow(ax, 106, 26, 122, 46, DIM, ls="--")
    ax.text(110, 34, "firmware turns\nit on / off", color=DIM, fontsize=9)
    loads = [("36 x SK6812 LEDs\n(per-key + underglow)", RED), ("OLED 128x32", BLU),
             ("TRRS jack pin\n(NO cable in wireless!)", ORG), ("I2C pull-ups R1/R2", DIM)]
    for i, (t, c) in enumerate(loads):
        y = 74 - i * 0  # placeholder
    xs = [112, 136, 112, 136]; ys = [72, 72, 12, 12]
    for (t, c), x, y in zip(loads, xs, ys):
        box(ax, x + 2, y, 20, 10, t, ec=c, fs=9)
        arrow(ax, 147, 46 if y < 40 else 62, x + 12, y + (10 if y < 40 else 0), RED, lw=1.5)
    # suspects
    ax.text(4, 24, "Most likely killers of the VCC pin", color=YEL, fontsize=13, weight="bold")
    s = ["1. Short VCC-GND: solder bridge on an LED (VDD/GND pads are neighbours), OLED, or under the MCU",
         "2. Over-current: 36 LEDs at high brightness can pull 0.7-2 A through a tiny switch",
         "3. TRRS cable plugged / unplugged while powered (VCC rides on the jack)",
         "4. Battery reversed, or a probe slipping between VCC and GND while measuring",
         "5. NOT dead at all: ext_power turned OFF in firmware (ZMK remembers it) -> check first!"]
    for i, t in enumerate(s):
        ax.text(5, 19 - i * 3.6, t, color=FG if i < 4 else GRN, fontsize=10)
    save(f, "01_power_tree.png")


# ---------------------------------------------------------------- SuperMini pin map helper
TOP = ["006\nLED data", "008\nDATA", "GND", "GND", "017\nSDA", "020\nSCL", "022", "024", "100", "011", "104", "106"]
BOT = ["B+/RAW", "GND", "RST", "VCC", "031", "029", "002", "115", "113", "111", "010", "009"]


def pincolor(lbl):
    if lbl.startswith("GND"): return BLK, FG
    if lbl.startswith("VCC"): return RED, "white"
    if lbl.startswith("B+"): return ORG, "black"
    if "SDA" in lbl or "SCL" in lbl: return BLU, "black"
    if "LED" in lbl: return PUR, "black"
    return "#555c69", FG


def supermini(ax, x0, y0, pitch=7.2, bare=False, nums=None):
    w = pitch * 12 + 6; h = 40
    if not bare:
        ax.add_patch(FancyBboxPatch((x0, y0), w, h, boxstyle="round,pad=0.3,rounding_size=2", fc="#0c0d10", ec=DIM, lw=1.5))
        ax.add_patch(Rectangle((x0 - 10, y0 + 15), 14, 16, fc="#b8bcc4", ec=DIM))
        ax.text(x0 - 3, y0 + 23, "USB", color="black", fontsize=8, ha="center", va="center", rotation=90)
        ax.text(x0 + w / 2, y0 + h / 2 + 3, "SuperMini nRF52840  (label side up, as in your photo)", color=DIM, fontsize=9, ha="center")
        # SWD pads
        for i, t in enumerate(["VDD", "DIO", "CLK", "GND"]):
            cx = x0 + 50 + i * 6; cy = y0 + 13
            ax.add_patch(Rectangle((cx - 1.8, cy - 1.8), 3.6, 3.6, fc=GRN if t == "VDD" else "#c8a24a", ec="none"))
            ax.text(cx, cy + 3.5, t, color=GRN if t == "VDD" else DIM, fontsize=8, ha="center")
    else:
        ax.add_patch(Rectangle((x0, y0), w, h, fc="none", ec=DIM, lw=1, ls="--"))
        ax.text(x0 + w / 2, y0 + h / 2 + 8, "bare controller footprint on the PCB (controller removed)", color=DIM, fontsize=9, ha="center")
        # OLED jumpers inside the footprint
        for i in range(4):
            jx = x0 + 62 + i * 5; jy = y0 + 20
            ax.add_patch(Rectangle((jx - 2, jy - 2.5), 1.8, 5, fc="#c8a24a")); ax.add_patch(Rectangle((jx + 0.4, jy - 2.5), 1.8, 5, fc="#c8a24a"))
        ax.text(x0 + 70, y0 + 13, "4 OLED jumpers (approx. spot)", color=YEL, fontsize=8, ha="center")
    pos = {}
    for row, labels, yy, va in ((0, TOP, y0 + h - 5, "bottom"), (1, BOT, y0 + 5, "top")):
        for i, lbl in enumerate(labels):
            cx = x0 + 7 + i * pitch; fc, tc = pincolor(lbl)
            ax.add_patch(Circle((cx, yy), 2.5, fc=fc, ec="#c8a24a", lw=2))
            ty = yy + 3.5 if row == 0 else yy - 3.5
            ax.text(cx, ty, lbl, color=FG, fontsize=7, ha="center", va=va, linespacing=1.1)
            pos[(row, i)] = (cx, yy)
    return pos


# ---------------------------------------------------------------- 2. live voltage test
def live_probe():
    f, ax = fig(16, 10, "2 · Live test on the OLD controller (USB plugged, battery unplugged)",
                "Meter on DC V (20V range). Black probe on a GND pin and keep it there. Red probe touches ONE point at a time.")
    pos = supermini(ax, 16, 36)
    g = pos[(1, 1)]; v = pos[(1, 3)]; b = pos[(1, 0)]
    ax.annotate("BLACK probe\nGND", xy=g, xytext=(g[0] - 4, 14), color=FG, fontsize=10, ha="center",
                arrowprops=dict(arrowstyle="-|>", color=FG, lw=2))
    ax.annotate("A: RED on VCC", xy=v, xytext=(v[0] + 20, 16), color=RED, fontsize=11, weight="bold",
                arrowprops=dict(arrowstyle="-|>", color=RED, lw=2))
    ax.annotate("B: RED on B+", xy=b, xytext=(b[0] - 8, 24), color=ORG, fontsize=11, weight="bold",
                arrowprops=dict(arrowstyle="-|>", color=ORG, lw=2))
    ax.annotate("C: RED on VDD pad", xy=(66, 49), xytext=(78, 24), color=GRN, fontsize=11, weight="bold",
                arrowprops=dict(arrowstyle="-|>", color=GRN, lw=2))
    rows = [("Reading", "Meaning", ""),
            ("C = 3.3V, A = 3.3V", "VCC fine -> look at OLED jumpers / OLED / firmware", GRN),
            ("C = 3.3V, A = 0V", "Try &ext_power EP_ON / settings reset. Still 0V = switch dead", YEL),
            ("C = 3.3V, A = 0.3-3.0V", "Board is DRAGGING VCC down: short/overload. UNPLUG", RED),
            ("C = 0V", "Regulator dead (MCU would not run either)", RED),
            ("B = 4.0-4.3V", "Charger OK (no battery: odd/flicker is normal)", DIM)]
    for i, (a, m, c) in enumerate(rows):
        y = 84 - i * 8
        ax.text(114, y, a, color=FG if i else YEL, fontsize=10.5, weight="bold")
        ax.text(114, y - 3.2, m, color=c or YEL, fontsize=9)
    ax.text(114, 30, "Probe tips are bigger than the gap between pins.\nSlipping from VCC onto GND = another short.\n"
            "Clip the black lead (alligator clip),\ntouch the TOP of the joint, not the side.",
            color=ORG, fontsize=9.5, linespacing=1.4)
    save(f, "02_live_voltage_test.png")


# ---------------------------------------------------------------- 3. bare PCB tests
def bare_tests():
    f, ax = fig(16, 11, "3 · Bare PCB tests (controller removed, USB + battery unplugged, switch OFF)",
                "Meter on continuity (beep) first, then Ohms. NEVER measure Ohms on a powered board.")
    pos = supermini(ax, 8, 58, bare=True)
    tests = [
        ("T1", (1, 3), (1, 1), "VCC <-> GND", "NO beep. Ohms: > 1 kOhm, often climbing (caps charging). < 50 Ohm = SHORT", RED),
        ("T2", (1, 0), (1, 1), "B+ <-> GND (switch ON and OFF)", "NO beep in both positions", ORG),
        ("T3", (1, 0), (1, 3), "B+ <-> VCC", "NO beep (battery must not feed LEDs directly)", ORG),
        ("T4", (0, 0), (1, 3), "LED data <-> VCC / GND", "NO beep", PUR),
        ("T5", (0, 4), (0, 3), "SDA, SCL <-> GND", "NO beep", BLU),
        ("T6", (0, 4), (1, 3), "SDA, SCL <-> VCC (OLED fitted)", "a few kOhm (pull-ups). 0 Ohm = wrong jumpers", BLU),
        ("T7", None, None, "Every pad <-> its neighbour", "NO beep, except GND<->GND (the two top GNDs)", YEL),
    ]
    for k, (t, a, b, name, exp, c) in enumerate(tests):
        if a:
            pa, pb = pos[a], pos[b]
            same = a[0] == b[0]
            rad = (0.5 if a[0] == 1 else -0.5) if same else 0.0
            ax.add_patch(FancyArrowPatch(pa, pb, arrowstyle="-", connectionstyle=f"arc3,rad={rad}", color=c, lw=2, alpha=.9))
            mx = (pa[0] + pb[0]) / 2; my = (pa[1] + pb[1]) / 2
            dy = (-3 - abs(pa[0] - pb[0]) * 0.25) if (same and a[0] == 1) else ((3 + abs(pa[0] - pb[0]) * 0.25) if same else 0)
            ax.text(mx + (0 if same else 2), my + dy, t, color=c, fontsize=10, weight="bold", ha="center", va="center")
        y = 42 - k * 5.3
        ax.text(6, y, t, color=c, fontsize=11, weight="bold")
        ax.text(13, y, name, color=FG, fontsize=10.5, weight="bold")
        ax.text(55, y, exp, color=DIM, fontsize=10)
    ax.text(112, 100, "T8  OLED path (OLED soldered)", color=YEL, fontsize=12, weight="bold")
    ax.text(112, 95, "Probe OLED pin -> controller pad. Must beep:", color=FG, fontsize=10)
    for i, (o, p, c) in enumerate([("OLED GND", "GND pad", BLK), ("OLED VCC", "VCC pad", RED),
                                   ("OLED SCL", "020 pad", BLU), ("OLED SDA", "017 pad", BLU)]):
        ax.text(114, 89 - i * 4.5, f"{o:9s} ->  {p}", color=FG if c != BLK else "#bbbbbb", fontsize=10, family="monospace")
    ax.text(112, 66, "OLED GND beeps to VCC (or VCC to GND)\n= jumpers on the WRONG side.\nDo NOT power until fixed.",
            color=RED, fontsize=10, weight="bold", linespacing=1.4)
    ax.text(112, 50, "T9  Battery polarity (no controller!)", color=ORG, fontsize=12, weight="bold")
    ax.text(112, 40, "DC V. Plug battery, switch ON.\nRED probe B+ pad, BLACK GND.\n"
            "+3.7..4.2V = OK\nNEGATIVE number = reversed -> STOP\nSwitch OFF -> 0V", color=FG, fontsize=10, linespacing=1.45)
    save(f, "03_bare_pcb_tests.png")


# ---------------------------------------------------------------- 4. OLED jumpers
def oled_jumpers():
    f, ax = fig(16, 8, "4 · OLED jumpers (inside the controller footprint)",
                "From the Sofle RGB KiCad file: 4 jumpers on each side. Bridge ONE side only - the side the OLED + controller sit on.")
    front = [("JP4", "OLED pin 1", "SDA"), ("JP3", "OLED pin 2", "SCL"), ("JP2", "OLED pin 3", "VCC"), ("JP1", "OLED pin 4", "GND")]
    back = [("JP8", "OLED pin 1", "GND"), ("JP7", "OLED pin 2", "VCC"), ("JP6", "OLED pin 3", "SCL"), ("JP5", "OLED pin 4", "SDA")]
    for col, (title, data, bridged, c) in enumerate([("TOP side (controller/OLED side)", front, True, GRN),
                                                     ("BOTTOM side (hot-swap socket side)", back, False, DIM)]):
        x0 = 8 + col * 58
        ax.text(x0, 64, title, color=c, fontsize=13, weight="bold")
        ax.text(x0, 59, "BRIDGE all 4" if bridged else "leave all 4 OPEN (your photo: open = good)", color=c, fontsize=10)
        for i, (jp, op, net) in enumerate(data):
            y = 48 - i * 9
            ax.add_patch(Rectangle((x0 + 2, y - 3), 4, 6, fc="#c8a24a")); ax.add_patch(Rectangle((x0 + 8, y - 3), 4, 6, fc="#c8a24a"))
            if bridged:
                ax.add_patch(Rectangle((x0 + 5, y - 2), 4, 4, fc="#d9d9d9"))
            ax.text(x0 + 15, y, f"{jp}: {op} -> {net}", color=FG if bridged else DIM, fontsize=10.5, va="center")
    ax.text(124, 64, "If BOTH sides are bridged:", color=RED, fontsize=12, weight="bold")
    ax.text(124, 44, "SDA tied to GND\nSCL tied to VCC\n-> OLED dead, MCU pins fight\n    the VCC rail.", color=FG, fontsize=10.5, linespacing=1.5)
    ax.text(124, 30, "If NO side bridged:", color=YEL, fontsize=12, weight="bold")
    ax.text(124, 20, "OLED gets no power at all.\n(Very common 'OLED dead' cause,\nhidden under the controller.)", color=FG, fontsize=10.5, linespacing=1.5)
    ax.text(8, 5, "Check these while the old controller is OFF the board - it's your only chance to see them before the new one goes on.",
            color=YEL, fontsize=11, weight="bold")
    save(f, "04_oled_jumpers.png")


# ---------------------------------------------------------------- 5. flowchart
def flowchart():
    f, ax = fig(16, 12, "5 · Decision flow", "Go top to bottom. Red box = stop and fix before any power.")
    B = lambda x, y, t, c=FG, w=40, h=9: box(ax, x, y, w, h, t, ec=c, fs=9.5)
    B(60, 103, "Old controller on, USB in, battery out\nmeasure VDD pad and VCC pin (sheet 2)", BLU)
    B(8, 86, "VCC = 3.3V\n-> power OK", GRN); B(60, 86, "VCC = 0V\ntry &ext_power EP_ON", YEL); B(112, 86, "VCC sags 0.3-3V\n-> UNPLUG, short/overload", RED)
    B(60, 70, "Still 0V -> VCC switch dead.\nUnplug. Desolder old controller", YEL)
    B(60, 54, "Bare PCB tests T1-T7 (sheet 3)\nVCC-GND, B+-GND, B+-VCC, neighbours", BLU)
    B(8, 38, "Any beep / < 50 Ohm\n-> find short (sheet 6)", RED); B(60, 38, "All pass -> check OLED jumpers\n+ T8 OLED path + T9 battery", GRN)
    B(112, 38, "Jumpers wrong / missing\n-> fix, re-test T8", RED)
    B(60, 22, "Firmware: cap RGB brightness\nflash NEW controller off-board, test VCC", GRN)
    B(60, 6, "Solder new controller -> re-run T1-T3\n-> bring-up sequence (sheet 7)", GRN)
    for (x1, y1, x2, y2) in [(80, 103, 28, 95), (80, 103, 80, 95), (80, 103, 132, 95), (80, 86, 80, 79), (80, 70, 80, 63),
                             (132, 86, 100, 63), (28, 86, 70, 63), (80, 54, 28, 47), (80, 54, 80, 47), (80, 38, 132, 47),
                             (80, 38, 80, 31), (80, 22, 80, 15), (28, 38, 62, 54), (132, 38, 100, 45)]:
        arrow(ax, x1, y1, x2, y2, DIM, lw=1.4)
    ax.text(30, 78, "(desolder anyway if\nreplacing - then test)", color=DIM, fontsize=8.5)
    save(f, "05_flowchart.png")


# ---------------------------------------------------------------- 6. short hunting
def short_hunt():
    f, ax = fig(16, 9, "6 · If VCC-GND is shorted: find it", "Most common on this board: a bridge on one of the 36 SK6812 MINI-E LEDs.")
    # SK6812 mini-e drawing
    x0, y0 = 14, 30
    ax.add_patch(Rectangle((x0, y0), 34, 34, fc="#e9e2d0", ec=DIM, lw=2))
    ax.add_patch(Circle((x0 + 17, y0 + 17), 9, fc="#fff8e6", ec=DIM))
    pads = [("VDD", x0 - 8, y0 + 22, RED), ("DOUT", x0 - 8, y0 + 4, PUR), ("GND", x0 + 36, y0 + 22, BLK), ("DIN", x0 + 36, y0 + 4, PUR)]
    for t, x, y, c in pads:
        ax.add_patch(Rectangle((x, y), 6, 8, fc="#c8a24a", ec=c, lw=3))
        ax.text(x + 3, y - 3, t, color=FG, fontsize=10, ha="center", weight="bold")
    ax.text(x0 + 17, y0 - 9, "SK6812 MINI-E (check silkscreen for the\nreal pin order on your PCB)", color=DIM, fontsize=9, ha="center")
    steps = ["1. Look first: loupe / phone macro on every LED, the OLED header, TRRS jack, controller pads.",
             "    Look for solder balls, bridged pads, flux crust, a cut lead lying across pads.",
             "2. Unsolder the OLED (or its 4 pins) -> re-test VCC-GND. Short gone = OLED / jumpers.",
             "3. Meter on 200 Ohm: probe VCC and GND AT each LED's own pads. The LED with the lowest",
             "    reading (e.g. 0.3 Ohm vs 0.8 Ohm elsewhere) is closest to the short.",
             "4. Reflow / wick the suspect LED, re-test. Repeat. A heat-killed LED can short internally:",
             "    remove it -> if short clears, replace it.",
             "5. Re-test until T1 shows no beep and > 1 kOhm. Only THEN fit the new controller."]
    for i, s in enumerate(steps):
        ax.text(66, 72 - i * 6.5, s, color=FG if s[0].isdigit() else DIM, fontsize=10.5)
    save(f, "06_short_hunt.png")


# ---------------------------------------------------------------- 7. bring-up
def bringup():
    f, ax = fig(16, 7, "7 · Safe bring-up of the NEW controller", "One variable at a time. If anything gets hot or VCC sags: unplug immediately.")
    steps = [("1", "Off-board", "Flash ZMK with RGB\nbrightness capped.\nUSB only, measure\nVCC = 3.3V", BLU),
             ("2", "Solder", "USB + battery OUT,\nswitch OFF.\nTrim leads flush.", FG),
             ("3", "Re-test", "T1 VCC-GND,\nT2 B+-GND,\nT3 B+-VCC,\nneighbour bridges", YEL),
             ("4", "USB only", "Battery out.\nVCC 3.3V?\nKeys type?\nFinger-test heat", GRN),
             ("5", "OLED + RGB", "OLED shows?\nRGB on at LOW\nbrightness, VCC\nstays > 3.1V", GRN),
             ("6", "Battery", "T9 polarity first.\nThen plug, switch\nON, unplug USB,\nstill works?", ORG)]
    for i, (n, t, d, c) in enumerate(steps):
        x = 6 + i * 26
        box(ax, x, 12, 22, 38, "", ec=c)
        ax.text(x + 11, 44, n, color=c, fontsize=22, weight="bold", ha="center")
        ax.text(x + 11, 36, t, color=c, fontsize=12, weight="bold", ha="center")
        ax.text(x + 11, 24, d, color=FG, fontsize=9.5, ha="center", va="center", linespacing=1.4)
        if i < 5:
            arrow(ax, x + 22.5, 31, x + 25.5, 31, DIM)
    ax.text(6, 4, "Never connect the TRRS cable on a wireless build. Consider a cheap USB-C power meter: >150 mA with RGB off = something is wrong.",
            color=ORG, fontsize=10)
    save(f, "07_bringup.png")


# ---------------------------------------------------------------- 0. meter setup (user's DT830-style meter)
def meter():
    import math
    f, ax = fig(16, 10, "0 · YOUR multimeter: the 4 dial positions you need",
                "Leads stay as they are now: BLACK in COM, RED in VΩmA. Never use the 10A DC jack.")
    cx, cy, R = 46, 54, 19
    ax.add_patch(Circle((cx, cy), R + 9, fc="#ff5a1f", ec="#222", lw=3))
    ax.add_patch(Circle((cx, cy), R - 5, fc="#1a1a1a", ec="#000", lw=2))
    # positions clockwise from top (OFF), angle in degrees (0 = up, clockwise +)
    pos = ["OFF", "V~600", "V~200", "A 2000µ", "A 20m", "A 200m", "A 10A", "NPN", "PNP", "SQ wave",
           "Ω 200 / beep", "Ω 2000", "Ω 20k", "Ω 200k", "Ω 2000k", "VDC 200m", "VDC 2000m", "VDC 20", "VDC 200", "VDC 600"]
    use = {"VDC 20": (GRN, "① VOLTS"), "Ω 200 / beep": (YEL, "② BEEP + short-hunt"),
           "Ω 2000k": (BLU, "③ T1 VCC-GND"), "Ω 20k": (BLU, "④ T6 pull-ups")}
    danger = {"A 2000µ", "A 20m", "A 200m", "A 10A", "SQ wave"}
    n = len(pos)
    for i, t in enumerate(pos):
        ang = math.radians(i * 360 / n)
        x = cx + (R + 4) * math.sin(ang); y = cy + (R + 4) * math.cos(ang)
        tx = cx + (R + 14) * math.sin(ang); ty = cy + (R + 13) * math.cos(ang)
        c, lbl = use.get(t, (RED if t in danger else "#2a2a2a", None))
        ax.add_patch(Circle((x, y), 1.6, fc=c, ec="black"))
        ax.text(tx, ty, t, color=c if (t in use or t in danger) else DIM, fontsize=8.5, ha="center", va="center",
                weight="bold" if t in use else "normal")
    # knob pointer at V 20
    ang = math.radians(17 * 360 / n)
    ax.plot([cx, cx + (R - 7) * math.sin(ang)], [cy, cy + (R - 7) * math.cos(ang)], color="#ddd", lw=5, solid_capstyle="round")
    ax.text(cx, cy - 6, "(knob shown on VDC 20,\nwhere yours is now: 0.00)", color=DIM, fontsize=8, ha="center")
    # jacks
    for jx, t, c in ((26, "10A DC", RED), (46, "COM", "#888"), (66, "VΩmA", "#ff6b6b")):
        ax.add_patch(Circle((jx, 6), 3, fc="#111", ec=c, lw=3)); ax.text(jx, 11, t, color=FG, fontsize=9, ha="center")
    ax.text(26, 1, "NOT used", color=RED, fontsize=8, ha="center"); ax.text(46, 1, "BLACK", color=FG, fontsize=8, ha="center"); ax.text(66, 1, "RED", color=RED, fontsize=8, ha="center")
    rows = [(GRN, "①  VDC 20  (DC volts)", "Board POWERED. VCC / VDD / B+ / battery.\nExpect 0.00 .. 4.30. A '-' sign = probes reversed."),
            (YEL, "②  Ω 200 + •))) beep", "Board UNPOWERED. Shorts & bridges (T2-T5, T7, T8).\nTouch tips together first: beeps, reads ~0.3 (= lead resistance)."),
            (BLU, "③  Ω 2000k", "T1 VCC-GND. '1' at left = open = GOOD.\nReading climbs = caps charging = fine. Tiny number = short."),
            (BLU, "④  Ω 20k", "T6 SDA/SCL-VCC: expect ~2..10 (kΩ) with OLED fitted."),
            (RED, "✖  A ranges + SQ", "NEVER on the board. Red is in VΩmA, so on any A range\nthe meter IS a short. SQ outputs a signal. Turn OFF after.")]
    for i, (c, t, d) in enumerate(rows):
        y = 86 - i * 16
        ax.text(95, y, t, color=c, fontsize=12, weight="bold")
        ax.text(95, y - 6, d, color=FG, fontsize=9.5, linespacing=1.4)
    save(f, "00_meter_setup.png")


if __name__ == "__main__":
    meter(); power_tree(); live_probe(); bare_tests(); oled_jumpers(); flowchart(); short_hunt(); bringup()
