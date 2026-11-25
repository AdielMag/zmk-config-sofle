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
 * Momentum: on touch release, if the last wheel event is <= 150 ms old, the release speed is the
 * raw wheel sum of the last 80 ms on that axis divided by its span. A system-workqueue timer then
 * injects raw wheel events into the split input device (so they pass through this processor again
 * and get the same direction flip + scale): speed(t) = v0 * gain% * curve(t / mom_ms). Any new touch
 * stops it. While coasting (touch up) every wheel event is a momentum event and is not recorded.
 *
 * Threading: the processor runs in the input/split work context, settings changes from the raw
 * HID work queue; one spinlock covers settings + filter state.
 */

#define DT_DRV_COMPAT zmk_input_processor_tptune

#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/settings/settings.h>
#include <zephyr/logging/log.h>

#include <zephyr/input/input.h>
#include <drivers/input_processor.h>
#include <rgbpk/tptune.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define WINDOW_MS 60
#define GAP_MS 100

#define MOM_TICK_MS 10
#define MOM_LIFT_MS 150   /* last wheel event must be this recent at release */
#define MOM_WINDOW_MS 80  /* release speed measured over this window */
#define MOM_MIN_Q16 13107 /* need >= 0.2 raw counts/ms to start */
#define MOM_HIST 16

#if DT_NODE_EXISTS(DT_NODELABEL(tps65_split))
#define MOM_SRC DEVICE_DT_GET(DT_NODELABEL(tps65_split))
#else
#define MOM_SRC NULL
#endif

/* Cursor pacing: the pad reports every ~12.5 ms and the split link delivers those frames at
 * uneven 7.5/15 ms gaps, so the host got motion in uneven lumps (choppy cursor even on USB).
 * Cursor motion is collected here and re-emitted in small steps every PACE_TICK_MS on a
 * separate proxy device (tp_pace, own listener, no processors): each tick sends 1/PACE_DIV of
 * what is pending, a smooth low-pass of ~10 ms. Fractions carry over, nothing is lost. */
#if DT_NODE_EXISTS(DT_NODELABEL(tp_pace))
#define PACE_SRC DEVICE_DT_GET(DT_NODELABEL(tp_pace))
#else
#define PACE_SRC NULL
#endif
#define PACE_TICK_MS 4
#define PACE_DIV 3

static struct {
    int32_t ax, ay; /* pending motion, Q8 */
    int32_t cx, cy; /* emitted-fraction carry, Q8 */
    bool running;
} pace;
static struct k_work_delayable pace_work;

static const uint8_t mom_curve_default[TPTUNE_MOM_POINTS] = TPTUNE_MOM_CURVE_DEFAULT;

static struct k_spinlock lock;
static struct tptune_cfg cfg = {
    .version = TPTUNE_VERSION,
    .cursor_pct = TPTUNE_PCT_DEFAULT,
    .scroll_pct = TPTUNE_SCROLL_DEFAULT,
    .tremble = TPTUNE_TREMBLE_DEFAULT,
    .dir = 0,
    .mom_gain = TPTUNE_MOM_GAIN_DEFAULT,
    .mom_ms = TPTUNE_MOM_MS_DEFAULT,
    .mom_curve = TPTUNE_MOM_CURVE_DEFAULT,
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
    int32_t mx, my;      /* |delta| of the latest X / Y report (precision gain) */
} st;

/* Low-speed precision: slow, tiny motion is scaled down (sub-count remainders kept, so nothing is
 * lost and +/-1 jitter cancels out); from PREC_FULL counts/frame on, the cursor speed applies 1:1. */
#define PREC_LO_PCT 50
#define PREC_FULL 6

static uint16_t precision_pct(int32_t m, uint16_t pct) {
    if (m >= PREC_FULL) {
        return pct;
    }
    int32_t g = PREC_LO_PCT + (100 - PREC_LO_PCT) * MAX(m - 1, 0) / (PREC_FULL - 1);

    return (uint16_t)MAX(1, (int32_t)pct * g / 100);
}

/* momentum state (same lock) */
static struct {
    bool touching;
    bool active;
    uint16_t code;        /* INPUT_REL_WHEEL / INPUT_REL_HWHEEL */
    int32_t v0_q16;       /* raw counts per ms, Q16, signed */
    int64_t t0, last_tick;
    int64_t acc_q16;
    /* recent real wheel events (raw values) */
    int64_t ht[MOM_HIST];
    int16_t hv[MOM_HIST];
    uint16_t hc[MOM_HIST];
    uint8_t hhead, hn;
} mom;

static struct k_work_delayable mom_work;

static struct k_work save_work;

static void state_reset(void) {
    st.ax = st.ay = st.sumabs = 0;
    st.window_start = 0;
    st.rem_x = st.rem_y = st.rem_w = st.rem_h = 0;
    st.frame_valid = st.frame_release = st.x_sent = false;
    st.mx = st.my = 0;
}

static bool pct_ok(uint16_t p) { return p >= TPTUNE_PCT_MIN && p <= TPTUNE_PCT_MAX; }
static bool scroll_ok(uint16_t p) { return p >= TPTUNE_SCROLL_MIN && p <= TPTUNE_PCT_MAX; }

void tptune_defaults(struct tptune_cfg *out) {
    out->version = TPTUNE_VERSION;
    out->cursor_pct = TPTUNE_PCT_DEFAULT;
    out->scroll_pct = TPTUNE_SCROLL_DEFAULT;
    out->tremble = TPTUNE_TREMBLE_DEFAULT;
    out->dir = 0;
    out->mom_gain = TPTUNE_MOM_GAIN_DEFAULT;
    out->mom_ms = TPTUNE_MOM_MS_DEFAULT;
    memcpy(out->mom_curve, mom_curve_default, sizeof(out->mom_curve));
}

static bool mom_ok(const struct tptune_cfg *v) {
    return v->mom_gain <= TPTUNE_MOM_GAIN_MAX && v->mom_ms >= TPTUNE_MOM_MS_MIN &&
           v->mom_ms <= TPTUNE_MOM_MS_MAX;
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
        ((mask & TPTUNE_M_DIR) && (v->dir & ~TPTUNE_D_ALL)) ||
        ((mask & TPTUNE_M_MOM) && !mom_ok(v))) {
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
    if (mask & TPTUNE_M_MOM) {
        cfg.mom_gain = v->mom_gain;
        cfg.mom_ms = v->mom_ms;
        memcpy(cfg.mom_curve, v->mom_curve, sizeof(cfg.mom_curve));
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
    struct tptune_cfg tmp;
    /* older blobs are prefixes of the current struct */
    const size_t v1 = offsetof(struct tptune_cfg, dir);
    const size_t v2 = offsetof(struct tptune_cfg, mom_gain);
    uint8_t want_ver = len == v1 ? 1 : len == v2 ? 2 : len == sizeof(tmp) ? TPTUNE_VERSION : 0;

    tptune_defaults(&tmp);
    if (!want_ver || read_cb(cb_arg, &tmp, len) != (ssize_t)len || tmp.version != want_ver ||
        !pct_ok(tmp.cursor_pct) || !scroll_ok(tmp.scroll_pct) ||
        tmp.tremble > TPTUNE_TREMBLE_MAX || (tmp.dir & ~TPTUNE_D_ALL) || !mom_ok(&tmp)) {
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

/* Called with the lock held on touch release; true = start the momentum timer. */
static bool mom_try_start(int64_t now) {
    if (cfg.mom_gain == 0 || mom.hn == 0 || MOM_SRC == NULL) {
        return false;
    }
    uint8_t last = (mom.hhead + MOM_HIST - 1) % MOM_HIST;
    int64_t tl = mom.ht[last];

    if (now - tl > MOM_LIFT_MS) {
        return false;
    }
    uint16_t code = mom.hc[last];
    int32_t sum = 0;
    int64_t oldest = tl;

    for (uint8_t i = 0; i < mom.hn; i++) {
        uint8_t j = (mom.hhead + MOM_HIST - 1 - i) % MOM_HIST;

        if (tl - mom.ht[j] > MOM_WINDOW_MS) {
            break;
        }
        if (mom.hc[j] == code) {
            sum += mom.hv[j];
            oldest = mom.ht[j];
        }
    }
    int32_t span = MAX((int32_t)(tl - oldest) + MOM_TICK_MS, 20);
    int32_t v0 = (int32_t)(((int64_t)sum << 16) / span);

    if (abs(v0) < MOM_MIN_Q16) {
        return false;
    }
    mom.active = true;
    mom.code = code;
    mom.v0_q16 = v0;
    mom.t0 = mom.last_tick = now;
    mom.acc_q16 = 0;
    return true;
}

static void mom_work_fn(struct k_work *w) {
    int64_t now = k_uptime_get();
    int32_t out = 0;
    uint16_t code;
    bool again = false;
    k_spinlock_key_t k = k_spin_lock(&lock);

    if (mom.active && !mom.touching) {
        int64_t e = now - mom.t0;

        if (e >= cfg.mom_ms) {
            mom.active = false;
        } else {
            /* curve: 8 points over mom_ms, linear in between (Q8 position) */
            int32_t pos = (int32_t)((e * (TPTUNE_MOM_POINTS - 1) * 256) / cfg.mom_ms);
            int32_t idx = MIN(pos >> 8, TPTUNE_MOM_POINTS - 2);
            int32_t f = pos - (idx << 8);
            int32_t c = (cfg.mom_curve[idx] * (256 - f) + cfg.mom_curve[idx + 1] * f) >> 8;
            int64_t speed = (int64_t)mom.v0_q16 * cfg.mom_gain * c / (100 * 255);

            mom.acc_q16 += speed * (now - mom.last_tick);
            mom.last_tick = now;
            out = (int32_t)(mom.acc_q16 / 65536);
            mom.acc_q16 -= (int64_t)out * 65536;
            again = true;
        }
    } else {
        mom.active = false;
    }
    code = mom.code;
    k_spin_unlock(&lock, k);

    if (out != 0) {
        input_report_rel(MOM_SRC, code, CLAMP(out, INT16_MIN, INT16_MAX), true, K_NO_WAIT);
    }
    if (again) {
        k_work_schedule(&mom_work, K_MSEC(MOM_TICK_MS));
    }
}

static int32_t pace_take(int32_t *acc, int32_t *carry) {
    int32_t d = *acc / PACE_DIV;

    if (abs(*acc) <= 256 || d == 0) {
        d = *acc; /* last count: send it all */
    }
    *acc -= d;
    *carry += d;
    int32_t out = *carry / 256;

    *carry -= out * 256;
    return out;
}

static void pace_work_fn(struct k_work *w) {
    k_spinlock_key_t k = k_spin_lock(&lock);
    int32_t x = pace_take(&pace.ax, &pace.cx);
    int32_t y = pace_take(&pace.ay, &pace.cy);
    bool again = pace.ax != 0 || pace.ay != 0;

    pace.running = again;
    k_spin_unlock(&lock, k);

    if (x != 0 || y != 0) {
        input_report_rel(PACE_SRC, INPUT_REL_X, CLAMP(x, INT16_MIN, INT16_MAX), false, K_NO_WAIT);
        input_report_rel(PACE_SRC, INPUT_REL_Y, CLAMP(y, INT16_MIN, INT16_MAX), true, K_NO_WAIT);
    }
    if (again) {
        k_work_schedule(&pace_work, K_MSEC(PACE_TICK_MS));
    }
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

    bool mom_start = false;
    bool pace_start = false;

    if (ev->type == INPUT_EV_KEY) {
        if (ev->code == INPUT_BTN_TOUCH) {
            mom.touching = ev->value != 0;
            if (mom.touching) {
                mom.active = false; /* a new touch stops coasting */
            } else {
                mom_start = mom_try_start(now);
            }
            mom.hn = 0;
        }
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
            if (is_x) {
                st.mx = abs(ev->value);
            } else {
                st.my = abs(ev->value);
            }
            v = scale(v, precision_pct(MAX(st.mx, st.my), cfg.cursor_pct),
                      is_x ? &st.rem_x : &st.rem_y);
            if (PACE_SRC != NULL) {
                if (is_x) {
                    pace.ax += v * 256;
                } else {
                    pace.ay += v * 256;
                }
                if (v != 0 && !pace.running) {
                    pace.running = true;
                    pace_start = true;
                }
                ret = ZMK_INPUT_PROC_STOP; /* sent by pace_work_fn on tp_pace */
                break;
            }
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

            if (!(mom.active && !mom.touching)) {
                /* real scroll: remember the raw value for the release speed */
                mom.ht[mom.hhead] = now;
                mom.hv[mom.hhead] = (int16_t)CLAMP(ev->value, INT16_MIN, INT16_MAX);
                mom.hc[mom.hhead] = ev->code;
                mom.hhead = (mom.hhead + 1) % MOM_HIST;
                mom.hn = MIN(mom.hn + 1, MOM_HIST);
            }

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
    if (mom_start) {
        k_work_schedule(&mom_work, K_MSEC(MOM_TICK_MS));
    }
    if (pace_start) {
        k_work_schedule(&pace_work, K_NO_WAIT); /* first step now: no added start delay */
    }
    return ret;
}

static const struct zmk_input_processor_driver_api tptune_api = {
    .handle_event = tptune_handle_event,
};

static int tptune_init(const struct device *dev) {
    k_work_init(&save_work, save_work_fn);
    k_work_init_delayable(&mom_work, mom_work_fn);
    k_work_init_delayable(&pace_work, pace_work_fn);
    return 0;
}

#define TPTUNE_INST(n)                                                                             \
    DEVICE_DT_INST_DEFINE(n, tptune_init, NULL, NULL, NULL, POST_KERNEL,                           \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &tptune_api);

DT_INST_FOREACH_STATUS_OKAY(TPTUNE_INST)
