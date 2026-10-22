# Sofle (left half) — multimeter guide before swapping the SuperMini

Board: PandaKB Sofle RGB MX v1 (wireless variant: JST + power switch). Controller: SuperMini nRF52840 (nice!nano clone).
Net facts below come from the official Sofle RGB KiCad file (`josefadamcik/SofleKeyboard`, `Sofle_RGB/PCB`). PandaKB's board may differ slightly, so check the silkscreen.

Renders: `renders/00..07_*.png`. Regenerate with `python render.py`.

## Key facts
- **VCC pin = switched 3.3 V** from the regulator, switched by a MOSFET on P0.13 (`ext_power`). The MCU runs from **VDD** (the SWD pad on the back). So keys can work while VCC is dead.
- VCC feeds **36 SK6812 LEDs, the OLED, the TRRS jack, and the R1/R2 pull-ups**. Every one of these can short VCC.
- **OLED jumpers**: 4 per side, inside the controller footprint (hidden under the controller).
  - Bridge the side the OLED/controller sit on; leave the other side open. Your bottom-side photo shows them open, which is correct.
  - If neither side is bridged, the OLED gets no power.
  - If both sides are bridged, SDA is tied to GND and SCL to VCC.

## Order of work
0. **Meter setup** (`00`). Your meter is a DT830-style. Leave the leads where they are: black in COM, red in VΩmA. Never use the 10A DC jack.
   - **V⎓ 20**: all voltage tests. A `-` in front of the reading means the probes are swapped.
   - **Ω 200 •)))**: beep/short tests. Touch the tips together first: it should beep and show about 0.3. That 0.3 is the leads' own resistance, so subtract it.
   - **Ω 2000k**: T1 (VCC↔GND). A lone `1` on the left means open circuit, which is GOOD.
   - **Ω 20k**: T6 (SDA/SCL pull-ups).
   - **Never** set A 2000µ / 20m / 200m / 10A with the probes on the board. On those settings the meter acts as a short, because the red lead shares the VΩmA jack.
   - **Never** set the square-wave position (next to beep), because it outputs a signal.
   - Turn the dial to **OFF** when done.
1. **Live test, old controller** (`02`): USB in, battery out. Black probe on GND.
   - Read **VDD pad**, **VCC pin** and **B+**.
   - VCC = 0 V: first try `&ext_power EP_ON`. ZMK remembers ext-power off, so it can look "dead".
   - VCC between 0.3 and 3 V: something is pulling it down. Unplug.
2. **Unplug everything and remove the old controller.**
3. **Bare PCB tests T1–T9** (`03`):
   - VCC↔GND
   - B+↔GND
   - B+↔VCC
   - data pins
   - neighbour bridges
   - OLED path
   - battery polarity (a negative reading means STOP)
4. **Look at the top-side OLED jumpers** while the controller is off (`04`).
5. **If there's a short** (`06`): inspect visually, then pull the OLED, then compare low-Ω readings at each LED, then reflow or replace the bad part.
6. **Bring up the new controller** (`07`): flash and test it off-board first. Then solder, re-test T1–T3, and power on USB only. Add OLED and RGB at low brightness after that, and the battery last.

## Your firmware (AdielMag/zmk-config-sofle) - checked
- Pins are correct for this PCB: RGB on P0.06 (36 LEDs), OLED on I2C P0.17/P0.20, ext_power on P0.13.
- **Trap:** the lower layer had `&ext_power EP_TOG` on the Shift key position. Holding Lower and pressing Shift turns VCC (the OLED and LEDs) OFF. ZMK saves that state, so it stays off after reboot and the controller looks dead. Recovery: **Lower + the top-left key** (`EP_ON`).
- No brightness cap was set: RGB_BRI on the adjust layer could take the LEDs to 100%.
- Proposed changes are in `../zmk-config-sofle` on branch `safety-power` (uncommitted):
```
CONFIG_ZMK_RGB_UNDERGLOW_BRT_START=20
CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX=40
CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_IDLE=y
```
  The commit also removes the Lower+Shift `EP_TOG`.
- Debug: flash the `sofle_left_debug` artifact and open the USB serial port (115200). Look for `ssd1306` / `i2c` errors and ext_power messages.

## Seen in your photos
- The controller joints are blobby and some leads are long and untrimmed, mainly around `106` (top right) and `010`/`009` (bottom right). Re-check those for bridges (T7) and trim the leads flush.
- J6 "ind bypass" and the Light-Sel jumpers look set. The LEDs worked, so leave them as they are.
- Don't plug a TRRS cable between the halves on a wireless build.

## Pass criteria (bare PCB)
| Test | Expect |
|---|---|
| T1 VCC↔GND | no beep, > 1 kΩ (may climb) |
| T2 B+↔GND (switch ON/OFF) | no beep |
| T3 B+↔VCC | no beep |
| T4 LED data (006)↔VCC/GND | no beep |
| T5 SDA(017)/SCL(020)↔GND | no beep |
| T6 SDA/SCL↔VCC | a few kΩ (pull-ups), not 0 |
| T7 each pad↔neighbour | no beep (except GND↔GND) |
| T8 OLED GND/VCC/SCL/SDA → GND/VCC/020/017 | beep |
| T9 battery at B+ (switch ON) | +3.7…4.2 V |

## 8 · Refitting LEDs one at a time - `renders/08_led_order.png`
Jumpers: J6 BYP+middle, J4 BL+middle, J5 open. Data chain (left half, from the Sofle RGB v2.1 nets):
GUI → Shift → Tab → Esc → ` → 1 → Q → A → Z → Alt → Ctrl → X → S → W → 2 → 3 → E → D → C → Lower → Enter → V → F → R → 4 → 5 → B → G → T.
Per LED: beep pads to J1 VCC to find VDD (notched leg there), solder, USB in → must light with VCC 3.3V. VCC < 3V → unplug, LED reversed.
Re-render: `python render_leds.py`.
