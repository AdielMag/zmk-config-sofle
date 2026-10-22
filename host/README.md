# Keyboard language on the OLED (EN / HE)

The OLED shows the current Windows keyboard language. The PC sends it over Raw HID with **qmk-hid-host** (`zmk-hid-host.exe`), from https://github.com/zzeneg/qmk-hid-host/releases.

1. Put `zmk-hid-host.exe` (or `zmk-hid-host.silent.exe`, which has no console window) in a folder together with `qmk-hid-host.json` from this directory.
   The program reads `qmk-hid-host.json` from its own folder.
2. Run it while the keyboard is plugged in over USB. The log should say `Sofle: connected`.
3. Switch languages with Alt+Shift or Win+Space. The OLED shows `EN` or `HE`.

The order of `layouts` in the JSON must match `CONFIG_NICE_OLED_WIDGET_RAW_HID_LAYOUT_LIST` in `config/sofle.conf` (`"EN,HE"`).

**Autostart (optional):** press Win+R, type `shell:startup`, and put a shortcut to `zmk-hid-host.silent.exe` in that folder.
