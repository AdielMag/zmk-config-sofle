/* SPDX-License-Identifier: MIT
 *
 * Phase 4: central -> peripheral (right half) sync. Spec: docs/PROTOCOL.md "Split sync".
 *
 * Transport: zmk_split_central_invoke_behavior() to the &rgbpk behavior (same name on both halves).
 * One invoke carries 8 data bytes: param1 low 24 bits, param2 (4 B) and the position byte (the BLE
 * payload keeps 8 bits of the position). param1 bits 31..24 = RGBPK_SYNC_MARK | cmd.
 * The link is write-without-response with no acks and a short queue (5), so everything is paced
 * (one message per GAP_MS), repeated where cheap (state/layer) and the bulk image is sent twice;
 * the peripheral keeps a per-chunk bitmap, so a chunk lost in pass 1 is healed by pass 2.
 *
 * Image ("stream") = crc16 (2 B) | global (8 B) | layer cfg (32 B) | key entries of the right-half
 * positions, layer-major (4 layers x 29 x 4 B). 506 B = 85 chunks of 6 B. Left-half keys are not
 * sent (the right half never shows them).
 */

#define DT_DRV_COMPAT zmk_behavior_rgbpk

#include <errno.h>
#include <stddef.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk/workqueue.h>

#include "internal.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define CMD_STATE 0x00 /* global settings + layer mask */
#define CMD_LAYER 0x01 /* layer mask only */
#define CMD_BEGIN 0x02 /* a new image with this generation starts */
#define CMD_CHUNK 0x03 /* image chunk */
#define CMD_SAVE 0x04  /* persist the (already applied) config */
#define CMD_FX 0x06    /* effect cfg: hue2, sat2, angle, star density/mode */
#define CMD_TRIM 0x07  /* right-half colour calibration: R,G,B gain offsets (int8) */
#define CMD_PHASE 0x05 /* animation phase (u32 LE), keeps breathing/spectrum/wave in step */

#define NRPOS 29 /* right-half positions that have an LED */
#define STREAM_G_OFF 2
#define STREAM_G_LEN (sizeof(struct rgbpk_global) + RGBPK_NUM_LAYERS * sizeof(struct rgbpk_layer_cfg))
#define STREAM_KEY_OFF (STREAM_G_OFF + STREAM_G_LEN)
#define STREAM_LEN (STREAM_KEY_OFF + RGBPK_NUM_LAYERS * NRPOS * 4)
#define CHUNK_BYTES 6
#define NCHUNK ((STREAM_LEN + CHUNK_BYTES - 1) / CHUNK_BYTES)

BUILD_ASSERT(NCHUNK <= 255, "chunk index must fit one byte");
BUILD_ASSERT(sizeof(struct rgbpk_global) == 8, "global layout");

/* ---- shared helpers ---- */

static uint8_t rpos[NRPOS]; /* right-half positions with an LED, ascending; identical on both halves */
static bool rpos_ok;

static bool rpos_build(void) {
    if (rpos_ok) {
        return true;
    }
    int n = 0;

    for (int p = 0; p < RGBPK_NUM_POS; p++) {
        if (rgbpk_pos2led_right[p] != RGBPK_NO_LED) {
            if (n >= NRPOS) {
                return false;
            }
            rpos[n++] = p;
        }
    }
    rpos_ok = (n == NRPOS);
    return rpos_ok;
}

/* ================================ central ================================ */
#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>

#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/split/central.h>

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define BEHAVIOR_NAME DEVICE_DT_NAME(DT_INST(0, zmk_behavior_rgbpk))
/* the BLE run-behavior payload holds 9 bytes including the NUL */
BUILD_ASSERT(sizeof(BEHAVIOR_NAME) <= 9, "behavior device name too long for the split payload");

#define GAP_MS 15           /* between two messages (BLE queue is short, writes are unacked) */
#define REPEAT_MS 250       /* state/layer messages are sent twice, this far apart */
#define FULL_DEBOUNCE_MS 300 /* coalesce bursts of key edits from the web app */
#define PASS_GAP_MS 800
#define PASSES 2
#define CONNECT_STATE_MS 800 /* peripheral GATT discovery must be done before the first write */
#define CONNECT_FULL_MS 1000
#define PHASE_MS 1500 /* animation phase resync period */
#define CONNECT_AGAIN_MS 5000 /* second run of the connect sequence */

static struct k_work_delayable tx_work;
static volatile bool connected;
static volatile uint8_t state_left, layer_left, fx_left;
static uint32_t fx_due;
static volatile bool full_pending, in_pass, save_pending, again_pending, rebegin;
static uint32_t phase_due;
static uint32_t state_due, layer_due, full_due, pass_due, again_due;
static bool gen_seeded;
static uint8_t gen, pass, idx;
static uint8_t stream[NCHUNK * CHUNK_BYTES];
static struct rgbpk_cfg snap;

/* wire <-> (param1, param2, position) as 8 bytes w[0..7] */
static void wire_pack(uint8_t cmd, const uint8_t w[8], uint32_t *p1, uint32_t *p2, uint8_t *pos) {
    *p1 = ((uint32_t)(RGBPK_SYNC_MARK | cmd) << 24) | w[0] | ((uint32_t)w[1] << 8) |
          ((uint32_t)w[2] << 16);
    *p2 = w[3] | ((uint32_t)w[4] << 8) | ((uint32_t)w[5] << 16) | ((uint32_t)w[6] << 24);
    *pos = w[7];
}

static bool due(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

/* Schedule the tx pass, but never later than an already-pending one is due. k_work_schedule()
 * alone ignores a new, sooner request while a long (phase/idle) timer is pending, which made a
 * layer change reach the other half up to PHASE_MS late. */
static void kick(uint32_t ms) {
    if (k_work_delayable_is_pending(&tx_work) &&
        k_ticks_to_ms_ceil32(k_work_delayable_remaining_get(&tx_work)) <= ms) {
        return;
    }
    k_work_reschedule(&tx_work, K_MSEC(ms));
}

static int send(uint8_t cmd, const uint8_t w[8]) {
    uint32_t p1, p2;
    uint8_t pos;

    wire_pack(cmd, w, &p1, &p2, &pos);
    struct zmk_behavior_binding b = {.behavior_dev = BEHAVIOR_NAME, .param1 = p1, .param2 = p2};
    struct zmk_behavior_binding_event ev = {.position = pos, .timestamp = k_uptime_get()};
    int err = zmk_split_central_invoke_behavior(0, &b, ev, true);

    if (err) {
        LOG_DBG("rgbpk sync: send cmd %d failed (%d)", cmd, err);
    }
    return err;
}

static uint8_t layer_bits(void) { return zmk_keymap_layer_state() & BIT_MASK(RGBPK_NUM_LAYERS); }

static void send_state(void) {
    struct rgbpk_global g;
    uint8_t w[8] = {0};

    rgbpk_get_global(&g);
    w[0] = (g.on ? 1 : 0) | (g.react << 1) | ((layer_bits() | 1) << 4);
    w[1] = g.effect | (g.speed << 4);
    w[2] = g.hue & 0xFF;
    w[3] = g.hue >> 8;
    w[4] = g.sat;
    w[5] = g.val;
    w[6] = 0x80 | (rgbpk_engine_local_active() ? 1 : 0); /* activity (bit 7 = present) */
    send(CMD_STATE, w);
}

static void send_phase(void) {
    uint8_t w[8] = {0};
    uint32_t a = rgbpk_effects_anim_get();

    /* also sent for static effects (anim 0, not applied): it carries the activity heartbeat */
    w[0] = a;
    w[1] = a >> 8;
    w[2] = a >> 16;
    w[3] = a >> 24;
    w[4] = 0x80 | (rgbpk_engine_local_active() ? 1 : 0);
    send(CMD_PHASE, w);
}

static void send_fx(void) {
    struct rgbpk_effect_cfg f;
    uint8_t w[8] = {0};

    rgbpk_get_fx(&f);
    w[0] = f.hue2;
    w[1] = f.hue2 >> 8;
    w[2] = f.sat2;
    w[3] = f.angle;
    w[4] = f.angle >> 8;
    w[5] = f.star_density;
    w[6] = f.star_mode;
    send(CMD_FX, w);
    memset(w, 0, sizeof(w));
    w[0] = f.reserved[3]; /* right half's own R,G,B calibration */
    w[1] = f.reserved[4];
    w[2] = f.reserved[5];
    w[3] = f.reserved[7]; /* right half's blue->red mix */
    send(CMD_TRIM, w);
}

static void send_layer(void) {
    uint8_t w[8] = {0};

    w[0] = layer_bits() | 1;
    send(CMD_LAYER, w);
}

static void begin_full(void) {
    if (!rpos_build()) {
        full_pending = false;
        return;
    }
    full_pending = false; /* before the snapshot: edits made while sending set it again */
    rgbpk_cfg_snapshot(&snap);
    memset(stream, 0, sizeof(stream));
    memcpy(stream + STREAM_G_OFF, &snap.g, sizeof(snap.g));
    memcpy(stream + STREAM_G_OFF + sizeof(snap.g), snap.layer, sizeof(snap.layer));
    uint8_t *k = stream + STREAM_KEY_OFF;

    for (int l = 0; l < RGBPK_NUM_LAYERS; l++) {
        for (int i = 0; i < NRPOS; i++, k += 4) {
            memcpy(k, snap.keys[l][rpos[i]], 4);
        }
    }
    uint16_t crc = rgbpk_crc16(stream + STREAM_G_OFF, STREAM_LEN - STREAM_G_OFF);

    stream[0] = crc & 0xFF;
    stream[1] = crc >> 8;

    uint8_t w[8] = {0};

    if (++gen == 0) {
        gen = 1;
    }
    w[0] = gen;
    send(CMD_BEGIN, w);
    rebegin = false;
    in_pass = true;
    pass = 0;
    idx = 0;
    pass_due = k_uptime_get_32();
}

static void send_chunk(void) {
    uint8_t w[8];

    w[0] = gen;
    w[1] = idx;
    memcpy(&w[2], &stream[idx * CHUNK_BYTES], CHUNK_BYTES);
    send(CMD_CHUNK, w);
    if (++idx >= NCHUNK) {
        idx = 0;
        if (++pass >= PASSES) {
            in_pass = false;
        } else {
            pass_due = k_uptime_get_32() + PASS_GAP_MS;
            rebegin = true; /* repeat BEGIN at the start of the next pass */
        }
    }
}

static void tx_fn(struct k_work *work) {
    if (!connected) {
        state_left = layer_left = fx_left = 0;
        full_pending = in_pass = save_pending = again_pending = rebegin = false;
        return;
    }
    uint32_t now = k_uptime_get_32();

    if (again_pending && due(now, again_due)) {
        again_pending = false;
        state_left = 2;
        state_due = now;
        layer_left = 2;
        layer_due = now + GAP_MS;
        full_pending = true;
        full_due = now + CONNECT_FULL_MS - CONNECT_STATE_MS;
    }
    if (layer_left && due(now, layer_due)) {
        send_layer();
        if (--layer_left) {
            layer_due = now + REPEAT_MS;
        }
    } else if (state_left && due(now, state_due)) {
        send_state();
        if (--state_left) {
            state_due = now + REPEAT_MS;
        }
    } else if (fx_left && due(now, fx_due)) {
        send_fx();
        if (--fx_left) {
            fx_due = now + REPEAT_MS;
        }
    } else if (full_pending) {
        if (due(now, full_due)) {
            begin_full();
        }
    } else if (in_pass) {
        if (due(now, pass_due)) {
            if (rebegin) {
                uint8_t w[8] = {0};

                w[0] = gen;
                rebegin = false;
                send(CMD_BEGIN, w);
            } else {
                send_chunk();
            }
        }
    } else if (save_pending) {
        uint8_t w[8] = {0};

        save_pending = false;
        send(CMD_SAVE, w);
    }

    if (state_left || layer_left || fx_left || full_pending || in_pass || save_pending) {
        kick(GAP_MS);
    } else if (due(now, phase_due)) {
        send_phase();
        phase_due = now + PHASE_MS;
        kick(PHASE_MS);
    } else if (again_pending) {
        int32_t rem = (int32_t)(again_due - now);

        kick(rem > 0 ? rem : 1);
    } else {
        int32_t rem = (int32_t)(phase_due - now);

        kick(rem > 0 ? rem : 1);
    }
}

void rgbpk_split_sync_fx(void) {
    if (!connected) {
        return;
    }
    fx_left = 2;
    fx_due = k_uptime_get_32() + 40;
    kick(40);
}

void rgbpk_split_sync_state(void) {
    if (!connected) {
        return;
    }
    state_left = 2;
    state_due = k_uptime_get_32() + 40;
    kick(40);
}

void rgbpk_split_sync_config(void) {
    if (!connected) {
        return;
    }
    in_pass = false; /* supersede a running pass */
    full_pending = true;
    full_due = k_uptime_get_32() + FULL_DEBOUNCE_MS;
    kick(FULL_DEBOUNCE_MS);
}

void rgbpk_split_notify_saved(void) {
    if (!connected) {
        return;
    }
    save_pending = true;
    rgbpk_split_sync_state();
}

/* The only connection where we are the BLE central is the one to the other half. */
static bool is_peripheral_conn(struct bt_conn *conn) {
    struct bt_conn_info info;

    return bt_conn_get_info(conn, &info) == 0 && info.role == BT_CONN_ROLE_CENTRAL;
}

static void conn_connected(struct bt_conn *conn, uint8_t err) {
    if (err || !is_peripheral_conn(conn)) {
        return;
    }
    uint32_t now = k_uptime_get_32();

    if (!gen_seeded) {
        gen = (uint8_t)(k_uptime_get_32() & 0xFF) | 1; /* differs between boots, nonzero */
        gen_seeded = true;
    }
    connected = true;
    in_pass = false;
    rebegin = false;
    save_pending = false;
    state_left = 2;
    state_due = now + CONNECT_STATE_MS;
    layer_left = 2;
    layer_due = now + CONNECT_STATE_MS + GAP_MS;
    full_pending = true;
    full_due = now + CONNECT_FULL_MS;
    again_pending = true;
    again_due = now + CONNECT_AGAIN_MS;
    phase_due = now + CONNECT_STATE_MS + 2000;
    kick(CONNECT_STATE_MS);
}

static void conn_disconnected(struct bt_conn *conn, uint8_t reason) {
    if (is_peripheral_conn(conn)) {
        connected = false;
    }
}

BT_CONN_CB_DEFINE(rgbpk_split_conn_cb) = {
    .connected = conn_connected,
    .disconnected = conn_disconnected,
};

static int split_listener(const zmk_event_t *eh) {
    if (as_zmk_layer_state_changed(eh) && connected) {
        layer_left = 2;
        layer_due = k_uptime_get_32();
        kick(0);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(rgbpk_split, split_listener);
ZMK_SUBSCRIPTION(rgbpk_split, zmk_layer_state_changed);

static int split_sync_init(void) {
    k_work_init_delayable(&tx_work, tx_fn);
    return 0;
}

SYS_INIT(split_sync_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

#else /* no &rgbpk behavior node: nothing to sync */
void rgbpk_split_sync_fx(void) {}
void rgbpk_split_sync_state(void) {}
void rgbpk_split_sync_config(void) {}
void rgbpk_split_notify_saved(void) {}
#endif /* DT_HAS_COMPAT_STATUS_OKAY */

int rgbpk_split_rx(uint32_t param1, uint32_t param2, uint8_t pos) {
    return -ENOTSUP; /* the central never receives sync messages */
}

/* ============================== peripheral =============================== */
#else

/* wire <-> (param1, param2, position) as 8 bytes w[0..7] */
static void wire_unpack(uint32_t p1, uint32_t p2, uint8_t pos, uint8_t w[8]) {
    w[0] = p1;
    w[1] = p1 >> 8;
    w[2] = p1 >> 16;
    w[3] = p2;
    w[4] = p2 >> 8;
    w[5] = p2 >> 16;
    w[6] = p2 >> 24;
    w[7] = pos;
}

static uint8_t rx_buf[NCHUNK * CHUNK_BYTES];
static uint8_t rx_have[(NCHUNK + 7) / 8];
static uint8_t rx_gen, rx_count;
static bool rx_valid, rx_done;
static struct rgbpk_cfg rx_cfg;
static void rx_reset(uint8_t g) {
    rx_gen = g;
    rx_valid = true;
    rx_done = false;
    rx_count = 0;
    memset(rx_have, 0, sizeof(rx_have));
}

/* lowprio work queue (via rx_drain_fn): verify, merge into a copy of the live config, install */
static void rx_apply(void) {
    bool ok = false;

    if (rpos_build()) {
        uint16_t crc = rgbpk_crc16(rx_buf + STREAM_G_OFF, STREAM_LEN - STREAM_G_OFF);

        if (crc == (uint16_t)(rx_buf[0] | (rx_buf[1] << 8))) {
            rgbpk_cfg_snapshot(&rx_cfg);
            memcpy(&rx_cfg.g, rx_buf + STREAM_G_OFF, sizeof(rx_cfg.g));
            memcpy(rx_cfg.layer, rx_buf + STREAM_G_OFF + sizeof(rx_cfg.g), sizeof(rx_cfg.layer));
            const uint8_t *k = rx_buf + STREAM_KEY_OFF;

            for (int l = 0; l < RGBPK_NUM_LAYERS; l++) {
                for (int i = 0; i < NRPOS; i++, k += 4) {
                    memcpy(rx_cfg.keys[l][rpos[i]], k, 4);
                }
            }
            rx_cfg.crc = rgbpk_cfg_crc(&rx_cfg);
            ok = rgbpk_cfg_apply(&rx_cfg) == 0;
        }
    }
    if (!ok) {
        LOG_WRN("rgbpk sync: image rejected, waiting for the next pass");
        rx_reset(rx_gen); /* keep the generation, refill from the next pass */
    }
}

static void rx_chunk(const uint8_t w[8]) {
    uint8_t g = w[0], i = w[1];

    if (i >= NCHUNK) {
        return;
    }
    if (!rx_valid || g != rx_gen) {
        rx_reset(g);
    }
    if (rx_done || (rx_have[i / 8] & BIT(i % 8))) {
        return;
    }
    memcpy(&rx_buf[i * CHUNK_BYTES], &w[2], CHUNK_BYTES);
    rx_have[i / 8] |= BIT(i % 8);
    if (++rx_count == NCHUNK) {
        rx_done = true;
        rx_apply();
    }
}

static void rx_process(uint8_t cmd, const uint8_t w[8]) {
    switch (cmd) {
    case CMD_STATE: {
        struct rgbpk_global g;

        rgbpk_get_global(&g);
        g.on = w[0] & 1;
        g.react = (w[0] >> 1) & 7;
        g.effect = w[1] & 0x0F;
        g.speed = w[1] >> 4;
        g.hue = w[2] | (w[3] << 8);
        g.sat = w[4];
        g.val = w[5];
        (void)rgbpk_set_global(&g); /* validates; does not persist */
        rgbpk_engine_set_layer_mask(w[0] >> 4);
        if (w[6] & 0x80) {
            rgbpk_engine_set_remote_active(w[6] & 1);
        }
        break;
    }
    case CMD_LAYER:
        rgbpk_engine_set_layer_mask(w[0]);
        break;
    case CMD_BEGIN:
        /* a repeated BEGIN of the image being filled must not drop the chunks already held */
        if (!rx_valid || w[0] != rx_gen || rx_done) {
            rx_reset(w[0]);
        }
        break;
    case CMD_CHUNK:
        rx_chunk(w);
        break;
    case CMD_SAVE:
        (void)rgbpk_save();
        break;
    case CMD_FX: {
        struct rgbpk_effect_cfg f;

        rgbpk_get_fx(&f);
        f.hue2 = w[0] | (w[1] << 8);
        f.sat2 = w[2];
        f.angle = w[3] | (w[4] << 8);
        f.star_density = w[5];
        f.star_mode = w[6];
        (void)rgbpk_set_fx(&f);
        break;
    }
    case CMD_TRIM: {
        struct rgbpk_effect_cfg f;

        rgbpk_get_fx(&f);
        f.reserved[3] = w[0];
        f.reserved[4] = w[1];
        f.reserved[5] = w[2];
        f.reserved[7] = w[3];
        (void)rgbpk_set_fx(&f);
        break;
    }
    case CMD_PHASE: {
        uint32_t a = w[0] | (w[1] << 8) | (w[2] << 16) | ((uint32_t)w[3] << 24);

        if (a != 0) {
            rgbpk_effects_anim_set(a);
        }
        if (w[4] & 0x80) {
            rgbpk_engine_set_remote_active(w[4] & 1);
        }
        break;
    }
    }
}

/* BT RX thread -> lowprio work queue hand-off (all processing runs serialised with render) */
struct rx_msg {
    uint8_t cmd;
    uint8_t w[8];
};

K_MSGQ_DEFINE(rx_q, sizeof(struct rx_msg), 24, 1);
static void rx_drain_fn(struct k_work *work);
static K_WORK_DEFINE(rx_drain_work, rx_drain_fn);

static void rx_drain_fn(struct k_work *work) {
    struct rx_msg m;

    while (k_msgq_get(&rx_q, &m, K_NO_WAIT) == 0) {
        rx_process(m.cmd, m.w);
    }
}

/* Runs in the BT RX thread (GATT write): copy and defer, never block. */
int rgbpk_split_rx(uint32_t param1, uint32_t param2, uint8_t pos) {
    uint8_t cmd = (param1 >> 24) & 0x3F;
    struct rx_msg m;

    if (cmd > CMD_TRIM) {
        return -ENOTSUP;
    }
    m.cmd = cmd;
    wire_unpack(param1, param2, pos, m.w);
    if (k_msgq_put(&rx_q, &m, K_NO_WAIT) != 0) {
        return -ENOMEM; /* full: drop (state/layer/image are repeated by the central) */
    }
    k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &rx_drain_work);
    return 0;
}

#endif /* role */
