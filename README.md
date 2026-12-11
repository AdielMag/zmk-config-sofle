# Sofle Touch firmware + Sofle Studio

ZMK firmware for a wireless split Sofle RGB with an Azoteq TPS65 trackpad on the right half, plus a browser app (Sofle Studio) to edit the keymap, per-key lighting and trackpad settings.

## Hardware

Case, wiring and build notes for the keyboard itself: https://github.com/AdielMag/sofle-keyboard-build

This repo is only the firmware and the web app. The target is a Sofle RGB PCB (wireless variant) with a nice!nano-compatible nRF52840 controller on each half (built as `nice_nano_v2`), SK6812 LEDs, an OLED on the left half and an Azoteq TPS65 trackpad on the right half.

## Features

What the code in this repo does:

- **Split Bluetooth LE.** The left half is the central and talks to the host; the right half is the peripheral. TX power is set to +8 dBm and the BLE TX buffers are raised to 16 (`config/sofle.conf`) because trackpad motion crosses the split link.
- **Controller board.** `nice_nano_v2` for both halves (nRF52840, UF2 bootloader). Clones such as the SuperMini nRF52840 work the same way.
- **Trackpad.** Azoteq TPS65 (IQS550, I2C address 0x74) on the right half, driven by a fork of the `zmk_driver_azoteq` module. It is wired to the right half's OLED header (I2C) plus the empty right-encoder footprint (RDY and NRST), so the right half builds with the OLED and encoder disabled (`boards/shields/sofle_trackpad/`). Motion is forwarded to the left half with `zmk,input-split` and sent to the host from there. One-finger move, tap = left click, two-finger tap = right click, press-and-hold = drag, two-finger scroll.
- **Live trackpad tuning.** `src/tptune.c` is an input processor on the left half. Cursor speed, scroll speed, tremble gate, axis direction and momentum (inertia) scrolling are changed live from the web app and saved to flash.
- **OLED (left half).** `zmk-nice-oled` status screen: layer name, USB/Bluetooth output, battery of both halves (the right half shows CHG while charging), Caps Lock icon and, with the host program running, the Windows keyboard language (EN/HE). An idle picture is shown after inactivity.
- **Encoder.** Left encoder: rotate = volume down/up, push = mute. The right encoder is disabled in the trackpad build.
- **Per-key RGB (`rgbpk`).** Custom module in this repo (`src/`, `include/rgbpk/`, `Kconfig`) that replaces ZMK's underglow. It drives 29 LEDs per half (WS2812/SK6812 over SPI on P0.06) with:
  - 8 effects (solid, breathe, spectrum, swirl, wave, radial, gradient, starlight) and 5 keypress effects (off, fade, ripple, held, color);
  - a per-layer, per-key colour table (4 layers x 60 key positions) where "transparent" falls through to the layer below;
  - a hard brightness cap of 40 % (`CONFIG_RGBPK_BRT_MAX`), LEDs blank after 30 s idle and come back on a key press (the OLED stays on);
  - per-half colour calibration (red/green/blue offsets for the left and right half, applied to every final pixel);
  - central-to-peripheral sync so the right half follows layer, settings and key table;
  - settings stored in flash and a raw HID control protocol (`docs/PROTOCOL.md`);
  - `&rgbpk` keymap behavior with the same parameters as `&rgb_ug` plus `RGBPK_WALK` (LED order test) and `RGBPK_REACT` (cycle keypress effect).
- **ZMK Studio over USB serial.** The left half is built with `studio-rpc-usb-uart` and `CONFIG_ZMK_STUDIO=y`. Studio locking is off, so no unlock key is needed to edit.
- **Battery fix.** `src/batt_fix.c` resamples the battery after USB is unplugged and reports the right half's charging state to the left half.
- **Power.** Deep sleep after 15 minutes idle, any key wakes.
- **Raw HID.** Uses the `zmk-nice-oled` raw HID interface (usage page 0xFF60, usage 0x61). Reports starting with `0x52` are for this firmware; the language/time/volume reports from `zmk-hid-host` are left alone, so both can run at once.

## Sofle Studio (web app)

Static web app in `web/`, no build step, no dependencies. Three tabs:

- **Lighting:** global effect, colour, speed and brightness, keypress effects, per-layer per-key colours, per-half colour calibration, LED walk test. Talks to the keyboard through raw HID (WebHID). Settings are saved on the keyboard.
- **Trackpad:** cursor/scroll speed, tremble gate, direction, momentum scrolling. Also raw HID.
- **Keymap:** edits the keymap through the ZMK Studio RPC over Web Serial (the keyboard's USB serial port); add, remove, reorder and rename layers. Edits are live until you press Save. See [docs/STUDIO.md](docs/STUDIO.md).

Needs a Chromium-based browser (Chrome, Edge) for WebHID and Web Serial, and the keyboard connected by USB. Only one program can own the serial port at a time, so close other ZMK Studio tabs.

Run it:

- Windows: double-click `web/Launch-Sofle.bat`. It serves `web/` on `127.0.0.1:8765` with Python's `http.server` and opens Chrome or Edge in app mode. Python must be on PATH.
- Any OS: `cd web && python -m http.server 8765`, then open http://127.0.0.1:8765/ in Chrome or Edge.
- Demo mode without a keyboard: http://127.0.0.1:8765/?demo (keymap demo: `?demo&view=keymap`).
- Tests: `node web/test.mjs`

## Host program (keyboard language on the OLED)

`host/` holds the config for `qmk-hid-host` (`zmk-hid-host.exe`), which sends the Windows keyboard language (EN/HE) to the OLED over raw HID. Setup is in [host/README.md](host/README.md). [docs/TRAY_APP.md](docs/TRAY_APP.md) describes a Windows tray companion (`MySofleHost`) that does the same and also opens the web app; its source is in [AdielMag/sofle-studio](https://github.com/AdielMag/sofle-studio) (`host/MySofleHost/`).

## Building

The firmware is built by GitHub Actions; no local toolchain is needed.

1. Fork or copy this repo to your GitHub account and push to it (or run the "Build ZMK firmware" workflow by hand from the Actions tab).
2. Open the finished run and download the firmware artifact (a zip of `.uf2` files).

`.github/workflows/build.yml` uses ZMK's `build-user-config.yml` at `v0.3`. The targets in `build.yaml`:

| Board | Shield | Notes |
|---|---|---|
| `nice_nano_v2` | `sofle_left nice_oled` | Left half, central, Studio enabled |
| `nice_nano_v2` | `sofle_right sofle_trackpad` | Right half with TPS65 trackpad, display off (`sofle_right_trackpad`) |
| `nice_nano_v2` | `settings_reset` | Clears stored bonds and settings |
| `nice_nano_v2` | `sofle_left nice_oled` | Left half with USB logging (`sofle_left_debug`) |
| `nice_nano_v2` | `sofle_right sofle_trackpad` | Right half with USB logging (`sofle_right_debug`) |

External sources are pinned in `config/west.yml`: ZMK v0.3, `zmk-nice-oled` (fork), `zmk_driver_azoteq` (fork, pinned commit). If you have no trackpad, you will need to change the right-half entries in `build.yaml` and drop the trackpad-specific settings.

## Flashing

1. Connect one half by USB and double-tap its reset button. A drive named like `NICENANO` appears.
2. Copy the matching `.uf2` onto it (left firmware to the left half, right firmware to the right half). The drive disappears when it is done.
3. After a first flash, or after changing the keymap structure or Bluetooth settings, flash `settings_reset` to both halves first, then the real firmware to both, then pair again.

If the reset button is not reachable: the first thumb-row key on the Lower layer is `&bootloader` (hold the Lower key, press it) and puts that half into the UF2 bootloader. The Adjust layer has two more `&bootloader` keys.

## Keymap overview

Layers are defined in `config/sofle.keymap` (6 columns per half, 5 thumb keys per half).

| # | Layer | Reached by | Contents |
|---|---|---|---|
| 0 | base | default | QWERTY, ESC and TAB on the left, Backspace on the right, Shift on both bottom rows; thumbs: GUI Alt Ctrl Lower Space / Enter Raise Ctrl Alt GUI; encoder push = mute |
| 1 | lower | hold left Lower thumb | F1-F12, digits, shifted symbols, brackets; RGB toggle, RGB effect, brightness up/down, keypress effect, LED walk test, `&ext_power EP_ON`, `&bootloader` |
| 2 | raise | hold right Raise thumb | Arrows, PgUp/PgDn, modifiers on the home row (Alt Ctrl Shift), Caps Lock, Insert, PrtSc, Menu, Del, Backspace, undo/cut/copy/paste |
| 3 | adjust | hold Lower, then press the Raise thumb (or Raise, then Lower) | Bluetooth clear and select profile 1-5, `&bootloader` x2, RGB hue/saturation/effect/brightness/toggle, `&studio_unlock` |

The `sensor-bindings` map the left encoder to volume and the right encoder to PgUp/PgDn, but the right encoder is disabled in the trackpad build.

## Repo layout

| Path | What it is |
|---|---|
| `build.yaml` | GitHub Actions build matrix |
| `.github/workflows/build.yml` | Build workflow (ZMK v0.3 reusable workflow) |
| `config/` | `sofle.keymap`, `sofle.conf` (both halves), `sofle_left.conf`, `sofle_left.overlay` (central side of the trackpad), `west.yml` |
| `boards/shields/sofle_trackpad/` | Add-on shield for the TPS65 on the right half |
| `src/`, `include/` | rgbpk engine and effects, raw HID handler, split sync, trackpad tuning, battery fix |
| `dts/` | `&rgbpk` behavior and the tptune input processor (devicetree bindings) |
| `Kconfig`, `CMakeLists.txt`, `zephyr/module.yml` | Makes this repo a Zephyr module |
| `web/` | Sofle Studio web app (`web/studio/` is the ZMK Studio RPC client) |
| `host/` | Config and notes for the `qmk-hid-host` language sender |
| `tools/gen_layout.py` | Generates `include/rgbpk/layout_sofle.h` (key to LED map) |
| `docs/` | Protocol, Studio, tray app, design notes and a multimeter bring-up guide |

## Docs

- [docs/PROTOCOL.md](docs/PROTOCOL.md): raw HID protocol, config image layout, trackpad commands
- [docs/STUDIO.md](docs/STUDIO.md): keymap editor and ZMK Studio RPC
- [docs/TRAY_APP.md](docs/TRAY_APP.md): Windows tray companion
- [docs/PLAN-rgb.md](docs/PLAN-rgb.md): design notes for the rgbpk engine (written during development, parts are historical)
- [docs/multimeter-guide/README.md](docs/multimeter-guide/README.md): multimeter checks before fitting a new controller

## Credits

- [ZMK](https://github.com/zmkfirmware/zmk) (v0.3) and the [ZMK Studio protocol](https://github.com/zmkfirmware/zmk-studio-messages).
- [zmk-nice-oled](https://github.com/mctechnology17/zmk-nice-oled) by mctechnology17 (used through a fork with idle-art fixes), which also provides the raw HID interface.
- [zmk_driver_azoteq](https://github.com/beekeeb/zmk_driver_azoteq) by beekeeb, used through a fork with trackpad gesture fixes.
- [qmk-hid-host](https://github.com/zzeneg/qmk-hid-host) by zzeneg for the language sender.
- Sofle keyboard design by Josef Adamcik ([SofleKeyboard](https://github.com/josefadamcik/SofleKeyboard)); the LED map was derived from its RGB PCB file. The PCB used here is a PandaKB Sofle RGB.

## License

MIT for the code in this repo (see [LICENSE](LICENSE)). ZMK and the modules listed above keep their own licenses, which apply to their code.
