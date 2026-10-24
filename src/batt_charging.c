/*
 * Right-half "charging" flag over split BLE.
 *
 * ZMK v0.3 only sends the peripheral's battery level (BAS, 0..100) to the central, nothing about
 * USB/charging. While USB power (VBUS) is present the voltage-based level is meaningless anyway
 * (the charger holds the cell at ~4.2 V), so this half reports the reserved level
 * SOFLE_BATT_CHARGING_LEVEL (1) instead. A real 1 % is reported as 2 so 1 is unambiguous.
 * The central's OLED shows "CHG" when it receives 1.
 *
 * bt_bas_set_battery_level() is wrapped at link time (-Wl,--wrap) so ZMK's own battery sampling
 * goes through the same rule and can't overwrite the flag.
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/bluetooth/services/bas.h>
#include <zephyr/logging/log.h>
#include <nrf.h>

#include <zmk/battery.h>

LOG_MODULE_REGISTER(sofle_batt_chg, CONFIG_ZMK_LOG_LEVEL);

#define SOFLE_BATT_CHARGING_LEVEL 1
#define POLL_MS 1000

int __real_bt_bas_set_battery_level(uint8_t level);

static bool vbus_present(void) {
    return (NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk) != 0;
}

static uint8_t encode(uint8_t level) {
    if (vbus_present()) {
        return SOFLE_BATT_CHARGING_LEVEL;
    }
    return level == SOFLE_BATT_CHARGING_LEVEL ? SOFLE_BATT_CHARGING_LEVEL + 1 : level;
}

int __wrap_bt_bas_set_battery_level(uint8_t level) { return __real_bt_bas_set_battery_level(encode(level)); }

static void poll_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(poll_work, poll_cb);

// Enforce the encoded value every tick, not only on VBUS edges: ZMK only calls the (wrapped)
// setter when the level changes, and BAS starts at 100, so a half booting on USB at 100 %
// would otherwise never send the flag. On unplug the level is the last (high, charger-held)
// sample until ZMK's next battery sample corrects it.
static void poll_cb(struct k_work *work) {
    uint8_t enc = encode(zmk_battery_state_of_charge());
    if (bt_bas_get_battery_level() != enc) {
        LOG_DBG("BAS %d -> %d (VBUS %d)", bt_bas_get_battery_level(), enc, vbus_present());
        __real_bt_bas_set_battery_level(enc);
    }
    k_work_reschedule(&poll_work, K_MSEC(POLL_MS));
}

static int batt_chg_init(void) {
    k_work_reschedule(&poll_work, K_MSEC(POLL_MS));
    return 0;
}

SYS_INIT(batt_chg_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
