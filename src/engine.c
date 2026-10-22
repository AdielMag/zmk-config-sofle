/* SPDX-License-Identifier: MIT
 *
 * Per-key LED engine: base effect -> keypress overlay -> strip (brightness value is clamped to BRT_CAP).
 * Never touches ext_power (the OLED shares it): "off" and "idle" just write black pixels
 * and stop the render loop.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/logging/log.h>
#include <zephyr/drivers/led_strip.h>

#include <zmk/activity.h>
#include <zmk/event_manager.h>
#include <zmk/events/activity_state_changed.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/workqueue.h>

#include "internal.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if !DT_HAS_CHOSEN(zmk_underglow)
#error "A zmk,underglow chosen node must be declared"
#endif

#define STRIP_CHOSEN DT_CHOSEN(zmk_underglow)
#define STRIP_NUM_PIXELS DT_PROP(STRIP_CHOSEN, chain_length)

BUILD_ASSERT(STRIP_NUM_PIXELS >= RGBPK_NUM_LEDS,
             "led_strip chain-length must be >= 29 (see sofle.keymap)");

#define BRT_CAP CONFIG_RGBPK_BRT_MAX
#define FRAME_MS (1000 / CONFIG_RGBPK_FPS)
#define FAST_FRAME_MS 16 /* while a keypress effect is running */
#define HUE_STEP 10
#define SAT_STEP 10
#define BRT_STEP 10
#define WALK_STEP_MS 700
#define SAVE_DELAY_S 5
#define SETTINGS_VERSION 1

struct rgbpk_state {
    bool on;
    uint8_t effect;
    uint8_t speed;
    uint8_t react;
    uint16_t hue;
    uint8_t sat;
    uint8_t val;
};

/* stored under "rgbpk/state" */
struct rgbpk_saved {
    uint8_t version;
    uint8_t on;
    uint8_t effect;
    uint8_t speed;
    uint16_t hue;
    uint8_t sat;
    uint8_t val;
};

static const struct device *strip;
static struct led_rgb pixels[STRIP_NUM_PIXELS];
static struct rgbpk_state state;

static bool idle_blank; /* set by activity IDLE/SLEEP */
static bool lit;        /* last frame written was not black */
static bool walking;
static uint32_t walk_t0;
static uint32_t last_frame;

static struct k_work_delayable render_work;
static struct k_work_delayable save_work;

static void kick(void) {
    if (strip) {
        /* reschedule, not schedule: a pending 33 ms frame timer must not delay a keypress */
        k_work_reschedule_for_queue(zmk_workqueue_lowprio_work_q(), &render_work, K_NO_WAIT);
    }
}

static bool is_active(void) { return !idle_blank && (state.on || walking); }

static void write_black(void) {
    memset(pixels, 0, sizeof(pixels));
    int err = led_strip_update_rgb(strip, pixels, STRIP_NUM_PIXELS);
    if (err < 0) {
        LOG_ERR("rgbpk: strip update failed (%d)", err);
    }
}

static void render(struct k_work *work) {
    if (!is_active()) {
        if (lit) {
            write_black();
            lit = false;
        }
        return; /* loop stops; kick() restarts it */
    }

    uint32_t now = k_uptime_get_32();
    uint32_t dt = now - last_frame;
    last_frame = now;
    if (dt > 100) {
        dt = FRAME_MS;
    }

    if (walking) {
        uint32_t idx = (now - walk_t0) / WALK_STEP_MS;
        if (idx >= RGBPK_NUM_LEDS) {
            walking = false;
            rgbpk_effects_reset();
            kick();
            return;
        }
        memset(pixels, 0, sizeof(pixels));
        pixels[idx] = rgbpk_hsv_to_rgb(0, 0, BRT_CAP);
    } else {
        const struct rgbpk_params p = {
            .effect = state.effect,
            .speed = state.speed,
            .hue = state.hue,
            .sat = state.sat,
            .val = state.val,
        };
        rgbpk_effects_render(&p, dt, pixels);

        if (state.react != RGBPK_REACT_OFF) {
            /* highlight: near-white tinted with the complement of the base hue, full value */
            struct led_rgb hi = rgbpk_hsv_to_rgb((state.hue + 180) % RGBPK_HUE_MAX, 30, BRT_CAP);
            rgbpk_reactive_apply(now, hi, pixels);
        }
    }

    int err = led_strip_update_rgb(strip, pixels, STRIP_NUM_PIXELS);
    if (err < 0) {
        LOG_ERR("rgbpk: strip update failed (%d)", err);
    }
    lit = true;

    k_work_reschedule_for_queue(zmk_workqueue_lowprio_work_q(), &render_work,
                                 K_MSEC(rgbpk_reactive_busy() ? FAST_FRAME_MS : FRAME_MS));
}

/* ---- settings ---- */

static void save_state_work(struct k_work *work) {
#if IS_ENABLED(CONFIG_SETTINGS)
    struct rgbpk_saved s = {
        .version = SETTINGS_VERSION,
        .on = state.on,
        .effect = state.effect,
        .speed = state.speed,
        .hue = state.hue,
        .sat = state.sat,
        .val = state.val,
    };
    settings_save_one("rgbpk/state", &s, sizeof(s));
#endif
}

static int save_state(void) {
#if IS_ENABLED(CONFIG_SETTINGS)
    int ret = k_work_reschedule(&save_work, K_SECONDS(SAVE_DELAY_S));
    return ret < 0 ? ret : 0;
#else
    return 0;
#endif
}

#if IS_ENABLED(CONFIG_SETTINGS)
static int rgbpk_settings_set(const char *name, size_t len, settings_read_cb read_cb,
                              void *cb_arg) {
    const char *next;

    if (settings_name_steq(name, "state", &next) && !next) {
        struct rgbpk_saved s;

        if (len != sizeof(s)) {
            return -EINVAL;
        }
        int rc = read_cb(cb_arg, &s, sizeof(s));
        if (rc < 0) {
            return rc;
        }
        if (s.version != SETTINGS_VERSION || s.effect >= RGBPK_EFFECT_NUMBER ||
            s.speed < 1 || s.speed > 5 || s.hue >= RGBPK_HUE_MAX || s.sat > RGBPK_SAT_MAX ||
            s.val > RGBPK_VAL_MAX) {
            return -EINVAL;
        }
        state.on = s.on;
        state.effect = s.effect;
        state.speed = s.speed;
        state.hue = s.hue;
        state.sat = s.sat;
        state.val = MIN(s.val, BRT_CAP);
        rgbpk_effects_reset();
        kick();
        return 0;
    }
    return -ENOENT;
}

SETTINGS_STATIC_HANDLER_DEFINE(rgbpk, "rgbpk", NULL, rgbpk_settings_set, NULL, NULL);
#endif

/* ---- public API ---- */

int rgbpk_get_on(bool *on) {
    if (!strip) {
        return -ENODEV;
    }
    *on = state.on;
    return 0;
}

int rgbpk_on(void) {
    if (!strip) {
        return -ENODEV;
    }
    state.on = true;
    rgbpk_effects_reset();
    kick();
    return save_state();
}

int rgbpk_off(void) {
    if (!strip) {
        return -ENODEV;
    }
    state.on = false;
    kick(); /* render() writes one black frame and stops */
    return save_state();
}

int rgbpk_toggle(void) { return state.on ? rgbpk_off() : rgbpk_on(); }

int rgbpk_change_hue(int direction) {
    if (!strip) {
        return -ENODEV;
    }
    state.hue = (state.hue + RGBPK_HUE_MAX + direction * HUE_STEP) % RGBPK_HUE_MAX;
    return save_state();
}

int rgbpk_change_sat(int direction) {
    if (!strip) {
        return -ENODEV;
    }
    int s = (int)state.sat + direction * SAT_STEP;
    state.sat = (uint8_t)CLAMP(s, 0, RGBPK_SAT_MAX);
    return save_state();
}

int rgbpk_change_brt(int direction) {
    if (!strip) {
        return -ENODEV;
    }
    int v = (int)state.val + direction * BRT_STEP;
    state.val = (uint8_t)CLAMP(v, 0, BRT_CAP);
    return save_state();
}

int rgbpk_change_spd(int direction) {
    if (!strip) {
        return -ENODEV;
    }
    int s = (int)state.speed + direction;
    state.speed = (uint8_t)CLAMP(s, 1, 5);
    return save_state();
}

int rgbpk_select_effect(int effect) {
    if (!strip) {
        return -ENODEV;
    }
    if (effect < 0 || effect >= RGBPK_EFFECT_NUMBER) {
        return -EINVAL;
    }
    state.effect = effect;
    rgbpk_effects_reset();
    return save_state();
}

int rgbpk_cycle_effect(int direction) {
    return rgbpk_select_effect(
        (state.effect + RGBPK_EFFECT_NUMBER + direction) % RGBPK_EFFECT_NUMBER);
}

int rgbpk_set_hsb(uint16_t h, uint8_t s, uint8_t v) {
    if (!strip) {
        return -ENODEV;
    }
    if (h > RGBPK_HUE_MAX || s > RGBPK_SAT_MAX || v > RGBPK_VAL_MAX) {
        return -ENOTSUP;
    }
    state.hue = h % RGBPK_HUE_MAX;
    state.sat = s;
    state.val = MIN(v, BRT_CAP);
    return save_state();
}

int rgbpk_walk(void) {
    if (!strip) {
        return -ENODEV;
    }
    walk_t0 = k_uptime_get_32();
    walking = true;
    kick();
    return 0;
}

int rgbpk_cycle_react(void) {
    if (!strip) {
        return -ENODEV;
    }
    state.react = (state.react + 1) % RGBPK_REACT_NUMBER;
    rgbpk_reactive_clear();
    return 0; /* not persisted in phase 1 */
}

/* ---- events ---- */

static void on_key(uint32_t position, bool pressed) {
    if (!pressed || state.react == RGBPK_REACT_OFF || !is_active() || walking ||
        position >= RGBPK_NUM_POS) {
        return;
    }
    uint8_t led = rgbpk_pos2led[position];
    if (led == RGBPK_NO_LED) {
        return;
    }
    rgbpk_reactive_press(state.react, led, k_uptime_get_32());
    kick();
}

static int rgbpk_event_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *pe = as_zmk_position_state_changed(eh);
    if (pe) {
        on_key(pe->position, pe->state);
        return ZMK_EV_EVENT_BUBBLE;
    }

#if IS_ENABLED(CONFIG_RGBPK_IDLE_OFF)
    const struct zmk_activity_state_changed *ae = as_zmk_activity_state_changed(eh);
    if (ae) {
        idle_blank = (ae->state != ZMK_ACTIVITY_ACTIVE);
        if (idle_blank) {
            rgbpk_reactive_clear();
        } else {
            rgbpk_effects_reset();
        }
        kick();
        return ZMK_EV_EVENT_BUBBLE;
    }
#endif

    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(rgbpk, rgbpk_event_listener);
ZMK_SUBSCRIPTION(rgbpk, zmk_position_state_changed);
#if IS_ENABLED(CONFIG_RGBPK_IDLE_OFF)
ZMK_SUBSCRIPTION(rgbpk, zmk_activity_state_changed);
#endif

/* ---- init ---- */

static int rgbpk_init(void) {
    const struct device *dev = DEVICE_DT_GET(STRIP_CHOSEN);

    k_work_init_delayable(&render_work, render);
    k_work_init_delayable(&save_work, save_state_work);

    if (!device_is_ready(dev)) {
        LOG_ERR("rgbpk: LED strip device is not ready");
        return -ENODEV;
    }

    state = (struct rgbpk_state){
        .on = IS_ENABLED(CONFIG_RGBPK_ON_START),
        .effect = CONFIG_RGBPK_EFF_START,
        .speed = CONFIG_RGBPK_SPD_START,
        .react = CONFIG_RGBPK_REACT_START,
        .hue = CONFIG_RGBPK_HUE_START,
        .sat = CONFIG_RGBPK_SAT_START,
        .val = CONFIG_RGBPK_BRT_START,
    };

    strip = dev;
    kick();
    return 0;
}

SYS_INIT(rgbpk_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
