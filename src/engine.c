/* SPDX-License-Identifier: MIT
 *
 * Per-key LED engine: base effect -> per-layer key colours -> keypress overlay -> strip
 * (brightness value is clamped to BRT_CAP).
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
#include <zmk/events/layer_state_changed.h>

/* The keymap (and its layer events) only exists on the central half / non-split builds. */
#if !IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
#define RGBPK_HAS_KEYMAP 1
#else
#define RGBPK_HAS_KEYMAP 0
#endif

#include <zmk/events/position_state_changed.h>
#include <zmk/keymap.h>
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

#define G (rgbpk_cfg.g)

static const struct device *strip;
static struct led_rgb pixels[STRIP_NUM_PIXELS];
static uint8_t led2pos[RGBPK_NUM_LEDS]; /* inverse of rgbpk_pos2led */
static volatile uint32_t layer_mask = 1; /* active layers, bit = layer id; BASE always on */

static bool idle_blank; /* set by activity IDLE/SLEEP */
static bool lit;        /* last frame written was not black */
static bool walking;
static uint32_t walk_t0;
static uint32_t last_frame;

static struct k_work_delayable render_work;

static void kick(void) {
    if (strip) {
        /* reschedule, not schedule: a pending 33 ms frame timer must not delay a keypress */
        k_work_reschedule_for_queue(zmk_workqueue_lowprio_work_q(), &render_work, K_NO_WAIT);
    }
}

void rgbpk_engine_refresh(void) { kick(); }

uint32_t rgbpk_engine_layer_mask(void) { return layer_mask; }

/* Peripheral half: the central pushes the active layer mask (split_sync.c). */
void rgbpk_engine_set_layer_mask(uint32_t mask) {
    layer_mask = (mask & BIT_MASK(RGBPK_NUM_LAYERS)) | 1;
    kick();
}

uint8_t rgbpk_engine_flags(void) {
    return (G.on ? RGBPK_STATE_ON : 0) | (idle_blank ? RGBPK_STATE_IDLE : 0) |
           (walking ? RGBPK_STATE_WALKING : 0);
}

/* Idle is read from ZMK's live activity state, not only from the cached event flag: if an
 * ACTIVE event is ever missed or arrives out of order, the next keypress still relights. */
/* Central sends its activity with every state message and every PHASE_MS (1.5 s). */
#define REMOTE_ACTIVE_MS 4000
static int64_t remote_active_until;

bool rgbpk_engine_local_active(void) { return zmk_activity_get_state() == ZMK_ACTIVITY_ACTIVE; }

static bool remote_active(void) {
#if IS_ENABLED(CONFIG_ZMK_SPLIT) && !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    return remote_active_until != 0 && k_uptime_get() < remote_active_until;
#else
    return false;
#endif
}

static bool is_idle(void) {
#if IS_ENABLED(CONFIG_RGBPK_IDLE_OFF)
    return !rgbpk_engine_local_active() && !remote_active();
#else
    return false;
#endif
}

static void kick(void);

void rgbpk_engine_set_remote_active(bool active) {
    bool was = remote_active();

    remote_active_until = active ? k_uptime_get() + REMOTE_ACTIVE_MS : 0;
    if (active != was) {
        kick();
    }
}

static bool is_active(void) { return !is_idle() && (G.on || walking); }

static uint8_t top_layer(void) {
    uint32_t m = layer_mask;

    for (int l = RGBPK_NUM_LAYERS - 1; l > 0; l--) {
        if (m & BIT(l)) {
            return l;
        }
    }
    return 0;
}

uint8_t rgbpk_engine_top_layer(void) { return top_layer(); }

/* Effective keypress effect: always global across all layers. */
static uint8_t eff_react(void) {
    return G.react;
}

/* Per-layer key colours over the base effect. Returns the mask of LEDs excluded from keypress
 * effects (NO_REACT). Each LED shows the entry of its own position from the highest active layer
 * whose entry is not TRANS. */
static uint32_t apply_layers(struct led_rgb *px) {
    uint32_t excl = 0;
    uint32_t m = layer_mask | 1;

    for (int i = 0; i < RGBPK_NUM_LEDS; i++) {
        uint8_t pos = led2pos[i];

        if (pos >= RGBPK_NUM_POS) {
            continue;
        }
        for (int l = RGBPK_NUM_LAYERS - 1; l >= 0; l--) {
            struct rgbpk_key_entry e;

            if (!(m & BIT(l))) {
                continue;
            }
            rgbpk_key_unpack(rgbpk_cfg.keys[l][pos], &e);
            if (e.mode == RGBPK_KEY_TRANS) {
                continue;
            }
            switch (e.mode) {
            case RGBPK_KEY_OFF:
                px[i] = (struct led_rgb){0};
                break;
            case RGBPK_KEY_SOLID:
                px[i] = rgbpk_hsv_to_rgb(e.hue, e.sat, MIN(e.val, BRT_CAP));
                break;
            case RGBPK_KEY_NO_REACT:
                if (e.val > 0) {
                    px[i] = rgbpk_hsv_to_rgb(e.hue, e.sat, MIN(e.val, BRT_CAP));
                }
                excl |= BIT(i);
                break;
            default: /* RGBPK_KEY_EFFECT: keep the base pixel */
                break;
            }
            break;
        }
    }
    return excl;
}

/* Per-half colour calibration (Studio "Color calibration"). The LEDs of the two halves come from
 * different batches, so the same colour looks different. fx.reserved[0..2] = left R,G,B,
 * [3..5] = right R,G,B, [6] / [7] = left / right "blue into red" mix 0..100 %, each a signed offset from 100 % (0 = unchanged, -100..+100 = 0..200 %).
 * The central is the left half, the peripheral is the right half. Applied to the final pixels, so
 * effects, layers and keypress colours all shift together; the saved colours are untouched. */
static void apply_trim(void) {
#if defined(CONFIG_ZMK_SPLIT) && !defined(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    const int8_t *t = (const int8_t *)&rgbpk_cfg.fx.reserved[3];
    int mix = (int8_t)rgbpk_cfg.fx.reserved[7];
#else
    const int8_t *t = (const int8_t *)&rgbpk_cfg.fx.reserved[0];
    int mix = (int8_t)rgbpk_cfg.fx.reserved[6];
#endif
    if (t[0] == 0 && t[1] == 0 && t[2] == 0 && mix == 0) {
        return;
    }
    int gr = 100 + t[0], gg = 100 + t[1], gb = 100 + t[2];

    for (int i = 0; i < STRIP_NUM_PIXELS; i++) {
        /* some blue dies look cyan: leak part of the blue into red to pull them toward violet */
        int rr = pixels[i].r + pixels[i].b * mix / 100;

        pixels[i].r = (uint8_t)MIN(255, rr * gr / 100);
        pixels[i].g = (uint8_t)MIN(255, pixels[i].g * gg / 100);
        pixels[i].b = (uint8_t)MIN(255, pixels[i].b * gb / 100);
    }
}

static void write_black(void) {
    memset(pixels, 0, sizeof(pixels));
    int err = led_strip_update_rgb(strip, pixels, STRIP_NUM_PIXELS);
    if (err < 0) {
        LOG_ERR("rgbpk: strip update failed (%d)", err);
    }
}

static void render(struct k_work *work) {
    idle_blank = is_idle();
    if (!is_active()) {
        if (lit) {
            write_black();
            lit = false;
            LOG_INF("rgbpk: render stop (on=%d idle=%d)", G.on, idle_blank);
        }
        return; /* loop stops; kick() restarts it */
    }
    if (!lit) {
        LOG_INF("rgbpk: render start");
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
            .effect = G.effect,
            .speed = G.speed,
            .hue = G.hue,
            .sat = G.sat,
            .val = G.val,
            .fx = rgbpk_cfg.fx,
        };
        rgbpk_effects_render(&p, dt, pixels);
        uint32_t excl = apply_layers(pixels);

        if (eff_react() == RGBPK_REACT_OFF) {
            rgbpk_reactive_clear(); /* lets busy() drop back to the slow frame rate */
        } else {
            /* highlight: global highlight colour if set, else near-white tinted with the complement
             * of the base hue; full value */
            const struct rgbpk_layer_cfg *lc = &rgbpk_cfg.layer[0];
            struct led_rgb hi;

            if (lc->val > 0) {
                hi = rgbpk_hsv_to_rgb(lc->hue, lc->sat, MIN(lc->val, BRT_CAP));
            } else {
                hi = rgbpk_hsv_to_rgb((G.hue + 180) % RGBPK_HUE_MAX, 30, BRT_CAP);
            }
            rgbpk_reactive_apply(now, hi, BRT_CAP, excl, pixels);
        }
    }

    apply_trim();
    int err = led_strip_update_rgb(strip, pixels, STRIP_NUM_PIXELS);
    if (err < 0) {
        LOG_ERR("rgbpk: strip update failed (%d)", err);
    }
    lit = true;

    k_work_reschedule_for_queue(zmk_workqueue_lowprio_work_q(), &render_work,
                                 K_MSEC(rgbpk_reactive_busy() ? FAST_FRAME_MS : FRAME_MS));
}

/* ---- public API ---- */

int rgbpk_get_on(bool *on) {
    if (!strip) {
        return -ENODEV;
    }
    *on = G.on;
    return 0;
}

int rgbpk_on(void) {
    if (!strip) {
        return -ENODEV;
    }
    G.on = true;
    rgbpk_effects_reset();
    kick();
    return (rgbpk_cfg_save_later(), 0);
}

int rgbpk_off(void) {
    if (!strip) {
        return -ENODEV;
    }
    G.on = false;
    kick(); /* render() writes one black frame and stops */
    return (rgbpk_cfg_save_later(), 0);
}

int rgbpk_toggle(void) { return G.on ? rgbpk_off() : rgbpk_on(); }

int rgbpk_change_hue(int direction) {
    if (!strip) {
        return -ENODEV;
    }
    G.hue = (G.hue + RGBPK_HUE_MAX + direction * HUE_STEP) % RGBPK_HUE_MAX;
    return (rgbpk_cfg_save_later(), 0);
}

int rgbpk_change_sat(int direction) {
    if (!strip) {
        return -ENODEV;
    }
    int s = (int)G.sat + direction * SAT_STEP;
    G.sat = (uint8_t)CLAMP(s, 0, RGBPK_SAT_MAX);
    return (rgbpk_cfg_save_later(), 0);
}

int rgbpk_change_brt(int direction) {
    if (!strip) {
        return -ENODEV;
    }
    int v = (int)G.val + direction * BRT_STEP;
    G.val = (uint8_t)CLAMP(v, 0, BRT_CAP);
    return (rgbpk_cfg_save_later(), 0);
}

int rgbpk_change_spd(int direction) {
    if (!strip) {
        return -ENODEV;
    }
    int s = (int)G.speed + direction;
    G.speed = (uint8_t)CLAMP(s, 1, 5);
    return (rgbpk_cfg_save_later(), 0);
}

int rgbpk_select_effect(int effect) {
    if (!strip) {
        return -ENODEV;
    }
    if (effect < 0 || effect >= RGBPK_EFFECT_NUMBER) {
        return -EINVAL;
    }
    G.effect = effect;
    rgbpk_effects_reset();
    return (rgbpk_cfg_save_later(), 0);
}

int rgbpk_cycle_effect(int direction) {
    return rgbpk_select_effect(
        (G.effect + RGBPK_EFFECT_NUMBER + direction) % RGBPK_EFFECT_NUMBER);
}

int rgbpk_set_hsb(uint16_t h, uint8_t s, uint8_t v) {
    if (!strip) {
        return -ENODEV;
    }
    if (h > RGBPK_HUE_MAX || s > RGBPK_SAT_MAX || v > RGBPK_VAL_MAX) {
        return -ENOTSUP;
    }
    G.hue = h % RGBPK_HUE_MAX;
    G.sat = s;
    G.val = MIN(v, BRT_CAP);
    return (rgbpk_cfg_save_later(), 0);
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
    G.react = (G.react + 1) % RGBPK_REACT_NUMBER;
    rgbpk_reactive_clear();
    rgbpk_cfg_save_later();
    return 0;
}

/* ---- events ---- */

static void on_key(uint32_t position, bool pressed) {
    if (pressed && strip && is_active()) {
        /* safety net: LEDs should be on but the render loop is stopped or stuck -> restart it */
        if (!lit && !k_work_delayable_busy_get(&render_work)) {
            LOG_WRN("rgbpk: dark while active, restarting render");
            rgbpk_effects_reset();
            kick();
        } else if (k_uptime_get_32() - last_frame > 1000) {
            LOG_ERR("rgbpk: render stalled %u ms (lowprio queue blocked?)",
                    k_uptime_get_32() - last_frame);
            kick();
        }
    }
    if (position >= RGBPK_NUM_POS) {
        return;
    }
    uint8_t led = rgbpk_pos2led[position];
    if (led == RGBPK_NO_LED) {
        return;
    }
    if (!pressed) {
        /* releases always matter (HELD keys fade out), whatever the current mode */
        if (rgbpk_reactive_release(led, k_uptime_get_32())) {
            kick();
        }
        return;
    }
    uint8_t mode = eff_react();

    if (mode == RGBPK_REACT_OFF || !is_active() || walking) {
        return;
    }
    rgbpk_reactive_press(mode, led, k_uptime_get_32());
    kick();
}

static int rgbpk_event_listener(const zmk_event_t *eh) {
#if RGBPK_HAS_KEYMAP
    const struct zmk_layer_state_changed *le = as_zmk_layer_state_changed(eh);
    if (le) {
        layer_mask = zmk_keymap_layer_state() | 1;
        kick();
        return ZMK_EV_EVENT_BUBBLE;
    }
#endif

    const struct zmk_position_state_changed *pe = as_zmk_position_state_changed(eh);
    if (pe) {
        on_key(pe->position, pe->state);
        return ZMK_EV_EVENT_BUBBLE;
    }

#if IS_ENABLED(CONFIG_RGBPK_IDLE_OFF)
    const struct zmk_activity_state_changed *ae = as_zmk_activity_state_changed(eh);
    if (ae) {
        idle_blank = is_idle();
        LOG_INF("rgbpk: activity %d (live %d)", ae->state, zmk_activity_get_state());
        rgbpk_split_sync_state(); /* central: tell the peripheral right away */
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
#if RGBPK_HAS_KEYMAP
ZMK_SUBSCRIPTION(rgbpk, zmk_layer_state_changed);
#endif
#if IS_ENABLED(CONFIG_RGBPK_IDLE_OFF)
ZMK_SUBSCRIPTION(rgbpk, zmk_activity_state_changed);
#endif

/* ---- init ---- */

static int rgbpk_init(void) {
    const struct device *dev = DEVICE_DT_GET(STRIP_CHOSEN);

    rgbpk_cfg_init();
    k_work_init_delayable(&render_work, render);

    memset(led2pos, RGBPK_NO_LED, sizeof(led2pos));
    for (int p = 0; p < RGBPK_NUM_POS; p++) {
        if (rgbpk_pos2led[p] < RGBPK_NUM_LEDS) {
            led2pos[rgbpk_pos2led[p]] = p;
        }
    }

    if (!device_is_ready(dev)) {
        LOG_ERR("rgbpk: LED strip device is not ready");
        return -ENODEV;
    }

    strip = dev;
    kick();
    return 0;
}

SYS_INIT(rgbpk_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
