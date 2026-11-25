/* SPDX-License-Identifier: MIT
 *
 * zmk,input-processor-tptune: scales trackpad cursor/scroll and gates tremble.
 *
 * Event shape from the TPS43 driver: per frame REL_X (sync=false) then REL_Y (sync=true); scroll
 * frames are a single REL_WHEEL or REL_HWHEEL with sync=true. The input listener only sends a
 * HID report on a sync event, so Y/wheel events are never STOPped while an X value of the same
 * frame was passed on.
 *
 * Tremble gate (X/Y): deltas accumulate; the accumulated move is released when
 * max(|ax|,|ay|) >= tremble, or when the 60 ms window since the first nonzero delta expires and
 * the move is mostly one-directional (sum|d| <= 2*|net|) with net >= max(2, tremble/2). Otherwise
 * the window is discarded. A still finger (+-1 jitter) therefore emits nothing, while slow
 * deliberate motion (>= ~35 counts/s) passes. State resets on touch release or an event gap > 100 ms.
 *
 * Threading: the processor runs in the input/split work context, settings changes from the raw
 * HID work queue; one spinlock covers settings + filter state.
 */

#define DT_DRV_COMPAT zmk_input_processor_tptune

#include <errno.h>
#include <stdlib.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/settings/settings.h>
#include <zephyr/logging/log.h>

#include <drivers/input_processor.h>
#include <rgbpk/tptune.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define WINDOW_MS 60
#define GAP_MS 100

static struct k_spinlock lock;
static struct tptune_cfg cfg = {
    .version = TPTUNE_VERSION,
    .cursor_pct = TPTUNE_PCT_DEFAULT,
    .scroll_pct = TPTUNE_SCROLL_DEFAULT,
    .tremble = TPTUNE_TREMBLE_DEFAULT,
    .dir = 0,
};

static struct {
    int32_t ax, ay;      /* tremble accumulators */
    int32_t sumabs;      /* sum of |delta| in the window */
    int64_t window_start; /* 0 = no window */
    int64_t last_event;
    int32_t rem_x, rem_y, rem_w, rem_h; /* percent-scaling remainders */
    bool frame_release;  /* decision taken at X; Y re-decides if X held */
    bool frame_valid;
    bool x_sent;         /* X of this frame passed a nonzero value */
} st;

static struct k_work save_work;

static void state_reset(void) {
    st.ax = st.ay = st.sumabs = 0;
    st.window_start = 0;
    st.rem_x = st.rem_y = st.rem_w = st.rem_h = 0;
    st.frame_valid = st.frame_release = st.x_sent = false;
}

static bool pct_ok(uint16_t p) { return p >= TPTUNE_PCT_MIN && p <= TPTUNE_PCT_MAX; }
static bool scroll_ok(uint16_t p) { return p >= TPTUNE_SCROLL_MIN && p <= TPTUNE_PCT_MAX; }

void tptune_defaults(struct tptune_cfg *out) {
    out->version = TPTUNE_VERSION;
    out->cursor_pct = TPTUNE_PCT_DEFAULT;
    out->scroll_pct = TPTUNE_SCROLL_DEFAULT;
    out->tremble = TPTUNE_TREMBLE_DEFAULT;
    out->dir = 0;
}

void tptune_get(struct tptune_cfg *out) {
    k_spinlock_key_t k = k_spin_lock(&lock);
    *out = cfg;
    k_spin_unlock(&lock, k);
}

int tptune_set(uint8_t mask, const struct tptune_cfg *v) {
    if (((mask & TPTUNE_M_CURSOR) && !pct_ok(v->cursor_pct)) ||
        ((mask & TPTUNE_M_SCROLL) && !scroll_ok(v->scroll_pct)) ||
        ((mask & TPTUNE_M_TREMBLE) && v->tremble > TPTUNE_TREMBLE_MAX) ||
        ((mask & TPTUNE_M_DIR) && (v->dir & ~TPTUNE_D_ALL))) {
        return -EINVAL;
    }
    k_spinlock_key_t k = k_spin_lock(&lock);
    if (mask & TPTUNE_M_CURSOR) {
        cfg.cursor_pct = v->cursor_pct;
    }
    if (mask & TPTUNE_M_SCROLL) {
        cfg.scroll_pct = v->scroll_pct;
    }
    if (mask & TPTUNE_M_TREMBLE) {
        cfg.tremble = v->tremble;
    }
    if (mask & TPTUNE_M_DIR) {
        cfg.dir = v->dir;
    }
    state_reset();
    k_spin_unlock(&lock, k);
    return 0;
}

int tptune_reset(void) {
    k_spinlock_key_t k = k_spin_lock(&lock);
    tptune_defaults(&cfg);
    state_reset();
    k_spin_unlock(&lock, k);
    return 0;
}

static void save_work_fn(struct k_work *w) {
#if IS_ENABLED(CONFIG_SETTINGS)
    struct tptune_cfg snap;

    tptune_get(&snap);
    int err = settings_save_one("tp/cfg", &snap, sizeof(snap));
    if (err) {
        LOG_ERR("tptune: save failed (%d)", err);
    }
#endif
}

int tptune_save(void) {
#if IS_ENABLED(CONFIG_SETTINGS)
    return k_work_submit(&save_work) < 0 ? -EIO : 0;
#else
    return 0;
#endif
}

#if IS_ENABLED(CONFIG_SETTINGS)
/* Always returns 0 so other subsystems still load. Bad/short/foreign blob -> defaults kept. */
static int tp_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    const char *next;

    if (!(settings_name_steq(name, "cfg", &next) && !next)) {
        return 0;
    }
    struct tptune_cfg tmp = {0};
    /* v1 blob = v2 without the trailing dir byte */
    size_t want = len == sizeof(tmp) - 1 ? sizeof(tmp) - 1 : sizeof(tmp);

    if (len != want || read_cb(cb_arg, &tmp, want) != (ssize_t)want ||
        tmp.version != (want == sizeof(tmp) ? TPTUNE_VERSION : 1) || !pct_ok(tmp.cursor_pct) ||
        !scroll_ok(tmp.scroll_pct) || tmp.tremble > TPTUNE_TREMBLE_MAX || (tmp.dir & ~TPTUNE_D_ALL)) {
        LOG_WRN("tptune: stored config unusable, using defaults");
        return 0;
    }
    tmp.version = TPTUNE_VERSION;
    k_spinlock_key_t k = k_spin_lock(&lock);
    cfg = tmp;
    k_spin_unlock(&lock, k);
    return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(tp, "tp", NULL, tp_settings_set, NULL, NULL);
#endif

/* v * pct/100 with remainder carried in *rem (no precision loss at slow speeds) */
static int32_t scale(int32_t v, uint16_t pct, int32_t *rem) {
    int32_t total = v * (int32_t)pct + *rem;
    int32_t out = total / 100;

    *rem = total - out * 100;
    return out;
}

/* Tremble release decision; may discard an expired window. Caller holds the lock. */
static bool gate_decide(int64_t now, uint8_t t) {
    int32_t m = MAX(abs(st.ax), abs(st.ay));

    if (m >= t) {
        return m > 0;
    }
    if (st.window_start && now - st.window_start >= WINDOW_MS) {
        if (m >= MAX(2, t / 2) && st.sumabs <= 2 * m) {
            return true;
        }
        st.ax = st.ay = st.sumabs = 0;
        st.window_start = 0;
    }
    return false;
}

static int tptune_handle_event(const struct device *dev, struct input_event *ev, uint32_t p1,
                               uint32_t p2, struct zmk_input_processor_state *s) {
    int ret = ZMK_INPUT_PROC_CONTINUE;
    int64_t now = k_uptime_get();
    k_spinlock_key_t k = k_spin_lock(&lock);

    if (st.last_event && now - st.last_event > GAP_MS) {
        state_reset();
    }
    st.last_event = now;

    if (ev->type == INPUT_EV_KEY) {
        if (ev->code == INPUT_BTN_TOUCH && ev->value == 0) {
            state_reset();
            st.last_event = 0;
        }
    } else if (ev->type == INPUT_EV_REL) {
        switch (ev->code) {
        case INPUT_REL_X:
        case INPUT_REL_Y: {
            bool is_x = ev->code == INPUT_REL_X;
            int32_t v = ev->value;

            if (cfg.dir & (is_x ? TPTUNE_D_CURSOR_X : TPTUNE_D_CURSOR_Y)) {
                v = -v;
            }
            bool release;
            if (cfg.tremble > 0) {
                if (is_x) {
                    st.ax += v;
                } else {
                    st.ay += v;
                }
                if (v) {
                    st.sumabs += abs(v);
                    if (!st.window_start) {
                        st.window_start = now;
                    }
                }
                bool x_released = false;

                if (is_x) {
                    st.frame_release = gate_decide(now, cfg.tremble);
                    st.frame_valid = true;
                    release = st.frame_release;
                } else {
                    /* re-decide with this frame's Y included (X ran before Y was known) */
                    x_released = st.frame_valid && st.frame_release;
                    release = x_released || gate_decide(now, cfg.tremble);
                    st.frame_valid = false;
                }
                if (release) {
                    if (is_x) {
                        v = st.ax;
                        st.ax = 0;
                    } else {
                        v = st.ay;
                        st.ay = 0;
                        if (x_released || st.ax == 0) {
                            st.ax = 0; /* X already emitted (or empty) this frame */
                            st.window_start = 0;
                            st.sumabs = 0;
                        } else {
                            st.sumabs = abs(st.ax); /* X held for a later frame */
                        }
                    }
                } else {
                    v = 0;
                }
            }
            v = scale(v, cfg.cursor_pct, is_x ? &st.rem_x : &st.rem_y);
            ev->value = v;
            if (is_x) {
                st.x_sent = v != 0;
                if (v == 0) {
                    ret = ZMK_INPUT_PROC_STOP; /* sync=false: nothing lost */
                }
            } else {
                if (v == 0 && !st.x_sent) {
                    ret = ZMK_INPUT_PROC_STOP;
                }
                st.x_sent = false;
            }
            break;
        }
        case INPUT_REL_WHEEL:
        case INPUT_REL_HWHEEL: {
            bool h = ev->code == INPUT_REL_HWHEEL;

            if (cfg.dir & (h ? TPTUNE_D_SCROLL_H : TPTUNE_D_SCROLL_V)) {
                ev->value = -ev->value;
            }
            ev->value = scale(ev->value, cfg.scroll_pct, h ? &st.rem_h : &st.rem_w);
            if (ev->value == 0) {
                ret = ZMK_INPUT_PROC_STOP;
            }
            break;
        }
        }
    }

    k_spin_unlock(&lock, k);
    return ret;
}

static const struct zmk_input_processor_driver_api tptune_api = {
    .handle_event = tptune_handle_event,
};

static int tptune_init(const struct device *dev) {
    k_work_init(&save_work, save_work_fn);
    return 0;
}

#define TPTUNE_INST(n)                                                                             \
    DEVICE_DT_INST_DEFINE(n, tptune_init, NULL, NULL, NULL, POST_KERNEL,                           \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &tptune_api);

DT_INST_FOREACH_STATUS_OKAY(TPTUNE_INST)
