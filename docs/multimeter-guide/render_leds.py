"""08 - LED soldering order for the LEFT half (Sofle RGB v2.1 per-key SK6812 MINI-E).
Coordinates from the Sofle RGB v2.1 KiCad file, mirrored so the view matches the user's photo
(controller top-right, USB up). Run: python render_leds.py
"""
import math
from matplotlib.patches import Polygon, Rectangle, Circle, FancyBboxPatch
from render import fig, box, arrow, save, BG, PCB, FG, DIM, RED, GRN, YEL, BLU, ORG, PUR

# switch footprints: ref -> (x, y, rot) in KiCad mm
SW = {
    1: (120.5, 50, 180), 2: (139.5, 47.5, 180), 3: (158.6, 45, 180), 4: (177.6, 47.5, 180), 5: (196.7, 52.4, 180), 6: (215.8, 52.4, 180),
    7: (120.5, 69.1, 180), 8: (139.5, 66.6, 180), 9: (158.6, 64.09, 180), 10: (177.6, 66.5, 180), 11: (196.7, 71.3, 180), 12: (215.7, 71.3, 180),
    13: (120.5, 88.1, 180), 14: (139.5, 85.6, 180), 15: (158.6, 83.19, 180), 16: (177.6, 85.6, 180), 17: (196.7, 90.5, 180), 18: (215.7, 90.5, 180),
    19: (120.5, 107.1, 180), 20: (139.5, 104.7, 180), 21: (158.6, 102.19, 180), 22: (177.6, 104.7, 180), 23: (196.7, 109.5, 180), 24: (215.75, 109.5, 180),
    26: (96.71, 133.4, 120), 27: (117.6, 128.4, 195), 28: (139.5, 123.7, 180), 29: (158.6, 121.29, 180), 30: (177.6, 123.8, 180),
}
LEG = {1: "5", 2: "4", 3: "3", 4: "2", 5: "1", 6: "`", 7: "T", 8: "R", 9: "E", 10: "W", 11: "Q", 12: "ESC",
       13: "G", 14: "F", 15: "D", 16: "S", 17: "A", 18: "TAB", 19: "B", 20: "V", 21: "C", 22: "X", 23: "Z", 24: "SHIFT",
       26: "ENTER", 27: "LOWER", 28: "CTRL", 29: "ALT", 30: "GUI"}
# data chain from J4 'BL' (/backlight) - parsed from the KiCad nets
CHAIN = [30, 24, 18, 12, 6, 5, 11, 17, 23, 29, 28, 22, 16, 10, 4, 3, 9, 15, 21, 27, 26, 20, 14, 8, 2, 1, 19, 13, 7]

# map PCB mm -> drawing units (mirror X so it matches the photo / top view)
S = 0.85
OX, OY = 142, -2


def P(x, y):
    return (OX - (x - 90) * S, OY + (150 - y) * S)


def local(fx, fy, rot, px, py):
    t = math.radians(rot)
    return fx + px * math.cos(t) + py * math.sin(t), fy - px * math.sin(t) + py * math.cos(t)


def board(ax):
    # keys + LEDs
    led_pos = {}
    for n, (x, y, r) in SW.items():
        corners = [P(*local(x, y, r, cx, cy)) for cx, cy in [(-9.2, -9.2), (9.2, -9.2), (9.2, 9.2), (-9.2, 9.2)]]
        ax.add_patch(Polygon(corners, closed=True, fc=PCB, ec=DIM, lw=1.2))
        kx, ky = P(x, y)
        ax.text(kx, ky - 3, LEG[n], color=FG, fontsize=9.5, ha="center", va="center", weight="bold", zorder=6,
                bbox=dict(boxstyle="round,pad=0.15", fc=PCB, ec="none"))
        led_pos[n] = P(*local(x, y, r, 0, 5.5))
    # chain arrows
    for a, b in zip(CHAIN, CHAIN[1:]):
        (x1, y1), (x2, y2) = led_pos[a], led_pos[b]
        arrow(ax, x1, y1, x2, y2, c=ORG, lw=1.4)
    for i, n in enumerate(CHAIN, 1):
        lx, ly = led_pos[n]
        c = GRN if i == 1 else (YEL if i == len(CHAIN) else ORG)
        ax.add_patch(Circle((lx, ly), 2.3, fc=c, ec=BG, lw=1.5, zorder=5))
        ax.text(lx, ly, str(i), color=BG, fontsize=7.5, ha="center", va="center", weight="bold", zorder=6)
    # encoder
    ex, ey = P(100, 104.5)
    ax.add_patch(Circle((ex, ey), 6, fc=PCB, ec=DIM, lw=1.2, ls="--"))
    ax.text(ex, ey, "encoder\n(no LED)", color=DIM, fontsize=7, ha="center", va="center")
    # controller (Pro Micro footprint ~18 x 33 mm around U1)
    ux, uy = P(101, 56)
    w, h = 18 * S, 33 * S
    ax.add_patch(FancyBboxPatch((ux - w / 2, uy - h / 2), w, h, boxstyle="round,pad=0.2", fc="#0d2a1a", ec=GRN, lw=1.5))
    ax.text(ux, uy + 3, "SuperMini", color=GRN, fontsize=8, ha="center", weight="bold")
    ax.text(ux, uy - 2, "USB ↑", color=GRN, fontsize=7.5, ha="center")
    # J1
    jx, jy = P(107.9, 81.1)
    ax.text(jx, jy, "J1\nGND/LED/VCC", color=BLU, fontsize=6.5, ha="center", va="center")
    # jumpers
    def jumper(name, pads, bridge, color, label, dx=0, dy=0):
        pts = [P(*p) for p in pads]
        if bridge:
            a, b = pts[bridge[0]], pts[bridge[1]]
            ax.plot([a[0], b[0]], [a[1], b[1]], color=GRN, lw=5, solid_capstyle="round", zorder=3)
        for p in pts:
            ax.add_patch(Circle(p, 0.9, fc=YEL, ec=BG, lw=0.8, zorder=4))
        cx = sum(p[0] for p in pts) / 3; cy = sum(p[1] for p in pts) / 3
        ax.text(cx + dx, cy + dy, f"{name}\n{label}", color=color, fontsize=7, ha="center", va="center", weight="bold",
                bbox=dict(boxstyle="round,pad=0.2", fc=BG, ec=color, lw=0.8), zorder=7)
    jumper("J6", [(112.5, 80.5), (112.5, 83.0), (112.5, 85.6)], (0, 1), GRN, "BYP+mid", dx=0, dy=-6)
    jumper("J4", [(185.5, 101.15), (185.5, 98.65), (185.5, 96.05)], (0, 1), GRN, "BL+mid", dx=-5, dy=0)
    jumper("J5", [(176.327, 114.7066), (178.827, 114.7066), (181.427, 114.7066)], None, RED, "OPEN", dx=0, dy=5)
    # legend
    ax.add_patch(Circle((6, 99), 2.3, fc=GRN, ec=BG)); ax.text(10, 99, "LED 1 = first in chain (GUI)", color=FG, fontsize=9, va="center")
    ax.add_patch(Circle((60, 99), 2.3, fc=YEL, ec=BG)); ax.text(64, 99, "LED 29 = last (T)", color=FG, fontsize=9, va="center")
    ax.text(4, 6, "Orange arrows = data flow. An LED only lights if every LED BEFORE it is fitted and working.",
            color=ORG, fontsize=9, va="center")
    ax.text(4, 2, "View = same as your photo: controller top-right, USB pointing up, keys to the left.",
            color=DIM, fontsize=9, va="center")


def side(ax):
    X = 162
    # jumpers card
    ax.text(X, 103, "① Set jumpers first (once)", color=FG, fontsize=13, weight="bold")
    rows = [("J6  Ind bypass", ["BYP", "mid", "IND"], (0, 1), "BYP ↔ middle  (skip indicator LED)"),
            ("J4  Light Sel", ["BL", "mid", "UND"], (0, 1), "BL ↔ middle  (go straight to key LEDs)"),
            ("J5  Backlight en.", ["ENA", "mid", "—"], None, "NO solder  (underglow not fitted)")]
    for i, (n, pads, br, txt) in enumerate(rows):
        y = 95 - i * 8
        ax.text(X, y, n, color=YEL, fontsize=9.5, weight="bold", va="center")
        for k, lab in enumerate(pads):
            px = X + 31 + k * 6
            ax.add_patch(Circle((px, y), 1.4, fc=YEL, ec=BG))
            ax.text(px, y - 3.2, lab, color=DIM, fontsize=6.5, ha="center")
        if br:
            ax.plot([X + 31 + br[0] * 6, X + 31 + br[1] * 6], [y, y], color=GRN, lw=6, solid_capstyle="round", zorder=1)
        ax.text(X + 50, y, txt, color=GRN if br else RED, fontsize=8.5, va="center")

    # per-LED orientation card
    ax.text(X, 64, "② Each LED: find VDD with the meter", color=FG, fontsize=13, weight="bold")
    cx, cy = X + 14, 46
    ax.add_patch(Rectangle((cx - 4, cy - 4), 8, 8, fc=BG, ec=DIM, lw=1))
    ax.text(cx, cy, "hole", color=DIM, fontsize=6.5, ha="center", va="center")
    pads = {"VDD": (cx - 7, cy + 5), "?": (cx + 7, cy + 5), "GND": (cx + 7, cy - 5), "??": (cx - 7, cy - 5)}
    for lab, (px, py) in pads.items():
        c = RED if lab == "VDD" else (FG if lab == "GND" else DIM)
        ax.add_patch(Rectangle((px - 2.5, py - 1.6), 5, 3.2, fc="#c9a227", ec=c, lw=2 if lab in ("VDD", "GND") else 0.5))
        ax.text(px, py + 3.3 if py > cy else py - 3.6, "beeps to J1 VCC" if lab == "VDD" else ("beeps to J1 GND" if lab == "GND" else "data"),
                color=c, fontsize=6.5, ha="center", va="center")
    # notch marker
    ax.add_patch(Polygon([(cx - 9.5, cy + 6.6), (cx - 7.5, cy + 6.6), (cx - 9.5, cy + 4.6)], fc=RED, ec=RED))
    steps = ["USB unplugged. Dial on •))) beep.",
             "Probe on J1 VCC, touch each of the 4 pads:",
             "  the ONE that beeps = VDD pad.",
             "LED's NOTCHED / cut leg goes on VDD.",
             "GND = diagonally opposite (beeps to J1 GND).",
             "Solder, then beep neighbour legs: NO beep."]
    for i, s in enumerate(steps):
        ax.text(X + 32, 56 - i * 4.2, s, color=RED if "NOTCH" in s else FG, fontsize=8.5, va="center")

    # test card
    ax.text(X, 25, "③ After EACH LED: USB in, look + measure", color=FG, fontsize=13, weight="bold")
    res = [(GRN, "Lights + VCC 3.3V", "good → unplug, next LED"),
           (YEL, "Dark + VCC 3.3V", "bad joint / dead LED → reflow or swap"),
           (RED, "VCC < 3V or warm", "UNPLUG NOW → that LED is reversed/shorted")]
    for i, (c, a, b) in enumerate(res):
        y = 18 - i * 5.5
        ax.add_patch(Circle((X + 2, y), 1.6, fc=c, ec=BG))
        ax.text(X + 6, y, a, color=c, fontsize=9, weight="bold", va="center")
        ax.text(X + 40, y, b, color=FG, fontsize=8.5, va="center")
    ax.text(X, 2.5, "Use NEW LEDs. Firmware: RGB on at start, 20% brightness - no reflash needed.", color=DIM, fontsize=8)


def main():
    f, ax = fig(26, 11.5, "8 · LED soldering order - left half (29 key LEDs, one at a time)",
                "Fit LED 1 first, test, then LED 2, and so on. Every new LED should light up the moment it is soldered.")
    ax.plot([157, 157], [2, 104], color=DIM, lw=0.8, ls=":")
    board(ax)
    side(ax)
    save(f, "08_led_order.png")


if __name__ == "__main__":
    main()
