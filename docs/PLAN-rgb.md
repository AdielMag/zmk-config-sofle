# Custom per-key RGB for the Sofle (ZMK) + web configurator

Replace ZMK's built-in underglow with our own per-key LED engine (a module inside `zmk-config-sofle`). Add a browser app (WebHID) for effects, per-layer per-key colors and keypress effects, saved on the keyboard. Builds on the current setup and revises parts of it (Phase 0): the `AdielMag/zmk` fork is replaced by upstream ZMK v0.3; the `AdielMag/zmk-nice-oled` fork (Luna idle art, raw HID for EN/HE via `zmk-hid-host`) stays. Left half only for now; the right half gets its own phase.

## Approach
- Engine at ~30 Hz: base effect -> per-layer key colors (transparent falls through) -> keypress effects -> brightness cap 40 -> strip. 29 LEDs per half, strip length 36 -> 29.
- Same behaviour as today out of the box: on at start, brightness 20, column-mapped swirl (ported from the fork's `swirl_sofle_hue`), off after 30 s idle, any key wakes it.
- RGB off only blanks the LEDs, never cuts `ext_power` (the OLED shares it and must stay on for the idle art).
- Web app link: the raw HID channel already running for `zmk-hid-host` (0xFF60/0x61, 32-byte reports). Our reports start with magic byte `0x52`, so they don't clash with its 0xAA-0xAF commands. USB only.
- One settings set for all BT profiles. Right half: assumed mirrored LED order, confirmed by walk test when soldered.
- Engine lives as a module in `zmk-config-sofle`; in Phase 0 `west.yml` goes back to upstream `zmkfirmware/zmk` v0.3 (the fork's only patch, the swirl map, moves into the engine).
- Revisions to earlier work: fix the cap comment (29 LEDs, not 36), drop the `EP_TOG` key on ADJUST (it kills the OLED too), add deep sleep (currently off, so the board never sleeps).

- Idle power (decided): idle at 30 s = LEDs off, OLED shows the Luna dog; deep sleep at 15 min = everything off (OLED, LEDs, BLE) until a key press wakes it.

> [!WARNING]
> If the keymap was ever edited in ZMK Studio, flash `settings_reset` once after Phase 1, or the stored keymap may still point at `&rgb_ug`.

<!-- MORE -->

## Current setup this plan builds on (from the other session)

| Area | State now |
|---|---|
| ZMK | Phase 0 done (`a17f373`): upstream `zmkfirmware/zmk` v0.3. The old `AdielMag/zmk` fork (clone `MySofle/zmk`) is no longer used. |
| OLED | `AdielMag/zmk-nice-oled` @ `main` (clone `MySofle/zmk-nice-oled`): layer name + profile number on 128x32, Luna idle art, `BLANK_ON_IDLE=n`, 16px language code above the profile dots, Caps Lock icon (also while Shift is held). Conf: `RAW_HID_LAYOUT_CUSTOM_Y=118`, `HID_INDICATORS=n`, `CONFIG_ZMK_HID_INDICATORS=y` (commits `2a05888`, `f21352f`, both built OK) |
| Raw HID | `CONFIG_NICE_OLED_WIDGET_RAW_HID=y`, layout list `EN,HE`; `MySofle/zmk-hid-host` (VID 0x1D50 / PID 0x615E) sends language |
| RGB conf | underglow on at start, BRT_START 20, BRT_MAX 40, AUTO_OFF_IDLE on, EFF_START 3 (swirl), `UNDERGLOW_EXT_POWER=n` |
| Keymap RGB keys | LOWER: `EP_ON`, `RGB_TOG`, `RGB_EFF` (left column), `studio_unlock` on GUI thumb. ADJUST: `EP_TOG`, `RGB_HUD/HUI/SAD/SAI/EFF/BRD/BRI/TOG` |
| Builds | GitHub Actions: `sofle_left nice_oled` + Studio, `sofle_right` (display off), `settings_reset`, `sofle_left_debug` (USB logging) |
| Sleep | Phase 0 done: `CONFIG_ZMK_SLEEP=y`, 15 min. On-board test pending. |
| History to respect | Idle auto-off was once disabled because LEDs never woke (later traced to LED joints, re-enabled). Wake from idle must be tested explicitly. |

## Phases

| # | Scope | Done when |
|---|---|---|
| 0 | Clean-up of earlier work (own commit, before the engine): `west.yml` back to upstream `zmkfirmware/zmk` v0.3 with stock underglow (plain swirl for now); `CONFIG_ZMK_SLEEP=y` (15 min); fix cap comment; ADJUST `EP_TOG` -> `&none` | Build passes; keyboard, OLED idle art, EN/HE still work; deep sleep + wake on keypress works and BLE reconnects |
| 1 | Engine on the left half, hardcoded settings: solid/breathe/spectrum/swirl (column-mapped), keypress fade + ripple, LED walk test, idle-off + wake, `&rgbpk` replaces `&rgb_ug` at the same keymap spots | Build passes; walk test lights each key under its legend; pressed key fades; cap holds; `RGB_TOG` blanks LEDs while OLED stays on; LEDs come back after idle |
| 2 | Per-layer key table with transparent fallthrough, new effects (wave, radial, gradient, starlight), more keypress effects (dim while held, color per keystroke), saved settings | Holding LOWER changes key colors; settings survive power cycle |
| 3 | Web app (WebHID, static page on GitHub Pages): layout view, key/layer color picking, effect selection, live preview, save | Browser finds the keyboard, reads/writes/previews/saves; `zmk-hid-host` EN/HE on the OLED still works at the same time |
| 4 | Right half (when soldered): build + walk test to confirm mirrored LED order; left sends layer state + settings via split commands; decide cross-half ripples | Right half follows layers and saved settings; resyncs within 2 s after reconnect |
| T (independent, Windows only) | Tray app `MySofleHost`: icon in the Windows hidden-icons tray, runs `zmk-hid-host.exe` hidden and restarts it if it dies, menu (status, open configurator, restart, start with Windows, quit). No console window. macOS menu bar later | Starts at login with only a tray icon; EN/HE on the OLED still follows the PC; Quit stops the host |

## Changes

| File | Change |
|---|---|
| `zephyr/module.yml` | `[MODIFY]` add `cmake: .` and `kconfig: Kconfig` (keep `board_root`) |
| `CMakeLists.txt`, `Kconfig` | `[NEW]` module build; `RGBPK`, `RGBPK_BRT_MAX=40`, `RGBPK_BRT_START=20`, `RGBPK_FPS=30`, `RGBPK_IDLE_OFF`, `RGBPK_HID` |
| `dts/bindings/zmk,behavior-rgbpk.yaml`, `dts/behaviors/rgbpk.dtsi` | `[NEW]` `&rgbpk` behavior (global locality, reuses `RGB_*` constants) |
| `include/rgbpk/{config.h,layout_sofle.h,proto.h}` | `[NEW]` data model, LED map + column hues, protocol |
| `src/engine.c` | `[NEW]` timer, layering, strip write, idle/wake, USB state; never touches ext_power |
| `src/effects.c` | `[NEW]` base effects (swirl uses column hues) |
| `src/reactive.c` | `[NEW]` keypress effects (per-LED press time/state) |
| `src/config.c` | `[NEW]` defaults, settings `rgbpk/cfg`, delayed save |
| `src/behavior_rgbpk.c` | `[NEW]` `RGB_TOG/EFF/HUI/...` handling |
| `src/hid.c` | `[NEW]` Phase 3; listens to the nice-oled raw HID events, only handles reports with `[0]=0x52` |
| `src/split_sync.c` | `[NEW]` Phase 4; central -> peripheral via `zmk_split_central_invoke_behavior` |
| `config/sofle.overlay` | `[NEW]` `&led_strip { chain-length = <29>; };` |
| `config/sofle.conf` | `[MODIFY]` Phase 0: drop `SWIRL_SOFLE_MAP`, cap comment 36 -> 29, add `CONFIG_ZMK_SLEEP=y` + `CONFIG_ZMK_IDLE_SLEEP_TIMEOUT=900000`. Phase 1: `CONFIG_ZMK_RGB_UNDERGLOW=n`, drop `UNDERGLOW_*`, keep `WS2812_STRIP=y`, add `RGBPK_*`; OLED/raw HID lines unchanged |
| `config/sofle.keymap` | `[MODIFY]` Phase 0: ADJUST `&ext_power EP_TOG` -> `&none` (LOWER `EP_ON` stays as recovery). Phase 1: `&rgb_ug` -> `&rgbpk` (LOWER l.63-64, ADJUST l.100-102) |
| `config/west.yml` | `[MODIFY]` Phase 0: `zmk` project back to `zmkfirmware` remote @ `v0.3`; drop `adielmag` remote only if nice-oled moves too (it doesn't; keep it) |
| `tools/gen_layout.py` | `[NEW]` builds `layout_sofle.h` from switch XY in `multimeter-guide/render_leds.py` |
| `web/` | `[NEW]` Phase 3; `index.html`, `app.ts`, `proto.ts` |
| `host/MySofleHost/` | `[NEW]` Phase T; .NET 7 WinForms `NotifyIcon` app (SDK 7.0.202 already installed), single-file publish. Bundles `zmk-hid-host.exe` + `qmk-hid-host.json` (now `name: Sofle`, `productId 0x615E`, layouts en/he) |

## Data model (~1.1 KB, one settings entry)
- Header: version, CRC.
- Global: on, effect, hue, sat, val, speed.
- Per layer (4 x 8 B): keypress effect type, color, decay, ripple speed.
- Key table (4 layers x 60 positions x 4 B): mode (TRANS / OFF / SOLID / EFFECT / NO_REACT) + HSV.
- Brightness cap applied last: `v_out = v * BRT_MAX / 100`.

## LED map (left half)
LED index 0..28 by switch ref: 30, 24, 18, 12, 6, 5, 11, 17, 23, 29, 28, 22, 16, 10, 4, 3, 9, 15, 21, 27, 26, 20, 14, 8, 2, 1, 19, 13, 7. Switch -> ZMK position from `sofle.dtsi`; SW25 (encoder) has no LED. `gen_layout.py` outputs `pos2led[60]`, `led_xy[29]` and the column hues (first 29 entries of the fork's `swirl_sofle_hue`).

## Protocol (32-byte reports, shared with zmk-hid-host)
`[0]=0x52 [1]=cmd [2]=seq [3]=status/len [4..31]=payload`. Commands: `INFO`, `GET_CHUNK`, `SET_CHUNK`, `SET_GLOBAL`, `PREVIEW` (no save), `SAVE`, `DEFAULTS`. Replies repeat cmd + seq for retry. Reports without `0x52` are left to nice-oled (0xAA-0xAF from zmk-hid-host).

## Risks
- Tray app (Phase T) wraps the existing prebuilt `zmk-hid-host.exe` (no Rust toolchain here, no source). Later it can send layout/RGB data itself and host the configurator, so one app does it all.
- Raw HID channel is in use by `zmk-hid-host`; both apps opening the device at once must be tested on Windows (Phase 3). Check whether nice-oled's handler ignores unknown first bytes; if not, patch the `AdielMag/zmk-nice-oled` fork.
- `hid.c` depends on the nice-oled raw HID header; wrapped in `#if` so the engine builds without it.
- Deep sleep: the SuperMini's ext_power must come back on wake (OLED + LEDs); test in Phase 0. If it misbehaves, raise the timeout or revert `CONFIG_ZMK_SLEEP`.
- Phase 0 temporarily loses the column-mapped swirl (plain swirl) until Phase 1 lands.
- Idle wake: previously suspected broken; Phase 1 must verify idle-off and wake on the real board.
- ~1.1 KB settings entry: confirm it fits the NVS sector on the device.
- Behavior name must be <= 15 chars and identical on both halves.
- Right half LED order assumed mirrored until its walk test.

## Verify
- Each phase: GitHub Actions build of `sofle_left nice_oled` (+ `sofle_left_debug` for logs; `sofle_right` from Phase 4).
- Manual on the keyboard per the "Done when" column; OLED idle art and EN/HE indicator must keep working throughout.
