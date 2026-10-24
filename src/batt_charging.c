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

static bool last_vbus;

static void poll_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(poll_work, poll_cb);

static void poll_cb(struct k_work *work) {
    bool vbus = vbus_present();
    if (vbus != last_vbus) {
        last_vbus = vbus;
        LOG_DBG("VBUS %s", vbus ? "present" : "gone");
        // on unplug this is the last sample (taken while charging, reads high); ZMK's next
        // battery sample (CONFIG_ZMK_BATTERY_REPORT_INTERVAL) corrects it
        __real_bt_bas_set_battery_level(encode(zmk_battery_state_of_charge()));
    }
    k_work_reschedule(&poll_work, K_MSEC(POLL_MS));
}

static int batt_chg_init(void) {
    last_vbus = vbus_present();
    k_work_reschedule(&poll_work, K_MSEC(POLL_MS));
    return 0;
}

SYS_INIT(batt_chg_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
