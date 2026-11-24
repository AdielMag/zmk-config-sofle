/*
 * Battery reporting fixes (both halves, nRF52840):
 *
 * 1. Fresh level after unplugging USB. While USB is in, the charger holds the cell at ~4.2 V, so
 *    ZMK's last sample reads ~100 %. ZMK only resamples every CONFIG_ZMK_BATTERY_REPORT_INTERVAL
 *    and stops sampling entirely while idle, so that 100 % stuck until the next keypress. On a
 *    VBUS falling edge this resamples a few times while the voltage settles and raises
 *    zmk_battery_state_changed. zmk_battery_state_of_charge() is wrapped (-Wl,--wrap) to return
 *    this module's level so every reader (OLED, BAS) sees the corrected value.
 *
 * 2. Right half (peripheral) "charging" flag. ZMK v0.3 only sends the peripheral's battery level
 *    (BAS 0..100) to the central. While VBUS is present the peripheral reports the reserved level
 *    SOFLE_BATT_CHARGING_LEVEL (1); a real 1 % is sent as 2. The left OLED shows "CHG" for 1.
 *    bt_bas_set_battery_level() is wrapped so ZMK's own updates go through the same rule.
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/bluetooth/services/bas.h>
#include <zephyr/logging/log.h>
#include <nrf.h>

#include <zmk/battery.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/workqueue.h>

LOG_MODULE_REGISTER(sofle_batt_fix, CONFIG_ZMK_LOG_LEVEL);

#define POLL_MS 1000

static const struct device *const battery = DEVICE_DT_GET(DT_CHOSEN(zmk_battery));

static uint8_t level; // 0 = not known yet

static bool vbus_present(void) {
    return (NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk) != 0;
}

uint8_t __real_zmk_battery_state_of_charge(void);
uint8_t __wrap_zmk_battery_state_of_charge(void) {
    return level ? level : __real_zmk_battery_state_of_charge();
}

/* --- BAS value (what the host / the left half sees) --- */

#if IS_ENABLED(CONFIG_SOFLE_PERIPHERAL_CHARGING_FLAG)
#define SOFLE_BATT_CHARGING_LEVEL 1

int __real_bt_bas_set_battery_level(uint8_t lvl);

static uint8_t bas_encode(uint8_t lvl) {
    if (vbus_present()) {
        return SOFLE_BATT_CHARGING_LEVEL;
    }
    return lvl == SOFLE_BATT_CHARGING_LEVEL ? SOFLE_BATT_CHARGING_LEVEL + 1 : lvl;
}

int __wrap_bt_bas_set_battery_level(uint8_t lvl) {
    return __real_bt_bas_set_battery_level(bas_encode(lvl));
}
#define BAS_SET(l) __real_bt_bas_set_battery_level(l)
#else
#define bas_encode(l) (l)
#define BAS_SET(l) bt_bas_set_battery_level(l)
#endif

static void sync_bas(void) {
#if IS_ENABLED(CONFIG_BT_BAS)
    // Enforced every tick, not only on changes: ZMK only sets BAS when its own level changes and
    // BAS starts at 100, so e.g. a half booting on USB at 100 % would never send the flag.
    uint8_t enc = bas_encode(__wrap_zmk_battery_state_of_charge());
    if (enc != 0 && bt_bas_get_battery_level() != enc) {
        BAS_SET(enc);
    }
#endif
}

/* --- level tracking + resampling after unplug --- */

static int batt_fix_listener(const zmk_event_t *eh) {
    const struct zmk_battery_state_changed *ev = as_zmk_battery_state_changed(eh);
    if (ev != NULL) {
        level = ev->state_of_charge;
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(sofle_batt_fix, batt_fix_listener);
ZMK_SUBSCRIPTION(sofle_batt_fix, zmk_battery_state_changed);

static void resample(void) {
    if (!device_is_ready(battery)) {
        return;
    }
    struct sensor_value soc;
    int rc = sensor_sample_fetch_chan(battery, SENSOR_CHAN_GAUGE_STATE_OF_CHARGE);
    if (rc == 0) {
        rc = sensor_channel_get(battery, SENSOR_CHAN_GAUGE_STATE_OF_CHARGE, &soc);
    }
    if (rc != 0) {
        LOG_WRN("battery resample failed: %d", rc);
        return;
    }
    LOG_DBG("resample %d -> %d", level, soc.val1);
    if (soc.val1 != level) {
        raise_zmk_battery_state_changed(
            (struct zmk_battery_state_changed){.state_of_charge = soc.val1});
    }
}

// seconds after unplug at which to resample (voltage relaxes from ~4.2 V over minutes)
static const uint16_t resample_at_s[] = {3, 20, 60, 120, 300};

static bool last_vbus;
static uint32_t unplug_ticks; // poll ticks since unplug
static uint8_t next_resample = ARRAY_SIZE(resample_at_s);

static void poll_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(poll_work, poll_cb);

static void poll_cb(struct k_work *work) {
    bool vbus = vbus_present();
    if (vbus != last_vbus) {
        last_vbus = vbus;
        LOG_DBG("VBUS %s", vbus ? "present" : "gone");
        unplug_ticks = 0;
        next_resample = vbus ? ARRAY_SIZE(resample_at_s) : 0;
    }
    if (next_resample < ARRAY_SIZE(resample_at_s)) {
        unplug_ticks++;
        if (unplug_ticks * POLL_MS >= resample_at_s[next_resample] * 1000U) {
            next_resample++;
            resample();
        }
    }
    sync_bas();
    k_work_reschedule_for_queue(zmk_workqueue_lowprio_work_q(), &poll_work, K_MSEC(POLL_MS));
}

static int batt_fix_init(void) {
    last_vbus = vbus_present();
    k_work_reschedule_for_queue(zmk_workqueue_lowprio_work_q(), &poll_work, K_MSEC(POLL_MS));
    return 0;
}

SYS_INIT(batt_fix_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
