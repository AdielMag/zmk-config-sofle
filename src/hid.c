/* SPDX-License-Identifier: MIT
 *
 * rgbpk web-configurator protocol (include/rgbpk/proto.h, docs/PROTOCOL.md) on top of the
 * zmk-nice-oled raw HID driver.
 *
 * Hook: nice-oled raises `raw_hid_received_event` (synchronously, from the USB/BLE callback) for
 * every 32-byte output report and sends a reply when `raw_hid_sent_event` is raised (USB interrupt
 * IN, or a GATT notify on the active BLE profile). Its own handler switches on data[0] with no
 * default case, so our 0x52 reports are ignored there (only side effect: they also count as
 * "PC connected" for the OLED's HID-connected state).
 *
 * Threading: the receive listener runs in USB/BT context, so it only copies the report into a
 * message queue and submits a work item on the ZMK low-priority work queue, the same queue that
 * runs the renderer. All config mutation from the web app therefore runs serialised with
 * rendering; whole-struct copies of the live config also take rgbpk's config spinlock (config.c)
 * so the save work (system work queue) and behaviors never see a torn image.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/logging/log.h>

#include <zmk/event_manager.h>
#include <zmk/workqueue.h>

#include <raw_hid/events.h> /* from zmk-nice-oled */

#include <rgbpk/proto.h>
#if IS_ENABLED(CONFIG_SOFLE_TPTUNE)
#include <rgbpk/tptune.h>
#endif

#include "internal.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

BUILD_ASSERT(CONFIG_NICE_OLED_WIDGET_RAW_HID_REPORT_SIZE == RGBPK_REPORT_SIZE,
             "rgbpk protocol assumes 32-byte raw HID reports");

#define CFG_SIZE ((uint16_t)sizeof(struct rgbpk_cfg))

K_MSGQ_DEFINE(rx_q, RGBPK_REPORT_SIZE, 4, 1);
static struct k_work rx_work;

static struct rgbpk_cfg stage; /* image being uploaded by SET_CHUNK */
static bool stage_dirty;       /* stage holds edits not yet applied */
static struct rgbpk_cfg rd;    /* image being downloaded by GET_CHUNK */
static bool rd_valid;

static uint8_t tx[RGBPK_REPORT_SIZE];

static int status_from_err(int err) {
    switch (err) {
    case 0:
        return RGBPK_ST_OK;
    case -EBADMSG:
        return RGBPK_ST_BAD_CRC;
    case -ENOTSUP:
        return RGBPK_ST_BAD_VERSION;
    case -EINVAL:
        return RGBPK_ST_INVALID;
    default:
        return RGBPK_ST_FAILED;
    }
}

static void put_global(uint8_t *p, const struct rgbpk_global *g) {
    p[0] = g->on;
    p[1] = g->effect;
    p[2] = g->speed;
    p[3] = g->react;
    sys_put_le16(g->hue, &p[4]);
    p[6] = g->sat;
    p[7] = g->val;
}

/* Handles one request `rq`, fills the reply payload in `tx`, returns the status byte. */
static uint8_t handle(const uint8_t *rq) {
    uint8_t *out = &tx[RGBPK_HDR_SIZE];
    const uint8_t *in = &rq[RGBPK_HDR_SIZE];
    int err;

    switch (rq[1]) {
    case RGBPK_CMD_INFO:
        out[0] = RGBPK_PROTO_VERSION;
        out[1] = RGBPK_CFG_VERSION;
        out[2] = RGBPK_NUM_LAYERS;
        out[3] = RGBPK_NUM_POS;
        out[4] = RGBPK_NUM_LEDS;
        out[5] = RGBPK_EFFECT_NUMBER;
        out[6] = RGBPK_REACT_NUMBER;
        sys_put_le16(CFG_SIZE, &out[7]);
        out[9] = CONFIG_RGBPK_BRT_MAX;
        out[10] = RGBPK_KEY_MODE_NUMBER;
        out[11] = RGBPK_CHUNK_MAX;
        out[12] = rgbpk_engine_flags();
        return RGBPK_ST_OK;

    case RGBPK_CMD_GET_CHUNK: {
        uint16_t off = sys_get_le16(&in[0]);
        uint8_t want = in[2] ? MIN(in[2], RGBPK_CHUNK_MAX) : RGBPK_CHUNK_MAX;

        if (off >= CFG_SIZE) {
            return RGBPK_ST_BAD_ARG;
        }
        if (off == 0) {
            rgbpk_cfg_snapshot(&rd); /* one consistent image per download */
            rd_valid = true;
        }
        uint8_t n = MIN((uint16_t)want, (uint16_t)(CFG_SIZE - off));

        sys_put_le16(off, &out[0]);
        out[2] = n;
        memcpy(&out[3], (const uint8_t *)&rd + off, n);
        return RGBPK_ST_OK;
    }

    case RGBPK_CMD_SET_CHUNK: {
        uint16_t off = sys_get_le16(&in[0]);
        uint8_t n = in[2];

        if (n == 0 || n > RGBPK_CHUNK_MAX || (uint32_t)off + n > CFG_SIZE) {
            return RGBPK_ST_BAD_ARG;
        }
        if (!stage_dirty) {
            rgbpk_cfg_snapshot(&stage); /* partial uploads patch the live image */
            stage_dirty = true;
        }
        memcpy((uint8_t *)&stage + off, &in[3], n);
        sys_put_le16(off, &out[0]);
        out[2] = n;
        return RGBPK_ST_OK;
    }

    case RGBPK_CMD_PREVIEW:
    case RGBPK_CMD_SAVE: {
        bool save = rq[1] == RGBPK_CMD_SAVE;

        if (stage_dirty) {
            if (in[0] & RGBPK_F_FIX_CRC) {
                stage.version = RGBPK_CFG_VERSION;
                stage.crc = rgbpk_cfg_crc(&stage);
            }
            err = rgbpk_cfg_apply(&stage);
            if (err) {
                return status_from_err(err); /* stage kept so the host can re-send a chunk */
            }
            stage_dirty = false;
        } else if (!save) {
            return RGBPK_ST_NO_STAGE;
        }
        rd_valid = false;
        if (save && rgbpk_save()) {
            return RGBPK_ST_FAILED;
        }
        return RGBPK_ST_OK;
    }

    case RGBPK_CMD_SET_GLOBAL: {
        uint8_t mask = in[0];
        struct rgbpk_global g;

        if (rgbpk_get_global(&g)) {
            return RGBPK_ST_FAILED;
        }
        if (mask & RGBPK_G_ON) {
            g.on = in[1] ? 1 : 0;
        }
        if (mask & RGBPK_G_EFFECT) {
            g.effect = in[2];
        }
        if (mask & RGBPK_G_SPEED) {
            g.speed = in[3];
        }
        if (mask & RGBPK_G_REACT) {
            g.react = in[4];
        }
        if (mask & RGBPK_G_HUE) {
            g.hue = sys_get_le16(&in[5]);
        }
        if (mask & RGBPK_G_SAT) {
            g.sat = in[7];
        }
        if (mask & RGBPK_G_VAL) {
            g.val = in[8]; /* clamped to RGBPK_BRT_MAX by rgbpk_set_global */
        }
        err = rgbpk_set_global(&g);
        if (err) {
            return status_from_err(err);
        }
        if (mask & RGBPK_G_FX) {
            struct rgbpk_effect_cfg fx;
            if (rgbpk_get_fx(&fx) == 0) {
                fx.hue2 = sys_get_le16(&in[10]);
                fx.sat2 = in[12];
                fx.angle = sys_get_le16(&in[13]);
                fx.star_density = in[15];
                fx.star_mode = in[16];

                for (int i = 0; i < 8; i++) { /* per-half colour calibration, signed */
                    int v = CLAMP((int8_t)in[17 + i], i < 6 ? -100 : 0, 100);

                    fx.reserved[i] = (uint8_t)(int8_t)v;
                }
                rgbpk_set_fx(&fx);
            }
        }
        if (mask & RGBPK_G_REACT) {
            rgbpk_reactive_clear();
        }
        if (in[9] & RGBPK_GF_SAVE_LATER) {
            rgbpk_cfg_save_later();
        }
        rd_valid = false;
        rgbpk_get_global(&g); /* report what was really applied (clamping) */
        out[0] = mask;
        put_global(&out[1], &g);
        return RGBPK_ST_OK;
    }

    case RGBPK_CMD_DEFAULTS:
        stage_dirty = false;
        rd_valid = false;
        rgbpk_reactive_clear();
        return rgbpk_restore_defaults() ? RGBPK_ST_FAILED : RGBPK_ST_OK;

    case RGBPK_CMD_GET_STATE:
        sys_put_le32(rgbpk_engine_layer_mask(), &out[0]);
        out[4] = rgbpk_engine_top_layer();
        out[5] = rgbpk_engine_flags();
        out[6] = stage_dirty ? 1 : 0;
        return RGBPK_ST_OK;

    case RGBPK_CMD_SET_KEY: {
        struct rgbpk_key_entry e;
        uint8_t layer = in[0];
        uint8_t pos = in[1];

        if (layer >= RGBPK_NUM_LAYERS || pos >= RGBPK_NUM_POS) {
            return RGBPK_ST_BAD_ARG;
        }
        rgbpk_key_unpack(&in[2], &e);
        err = rgbpk_set_key(layer, pos, &e);
        if (err) {
            return status_from_err(err);
        }
        rd_valid = false;
        out[0] = layer;
        out[1] = pos;
        return RGBPK_ST_OK;
    }

    case RGBPK_CMD_WALK:
        return rgbpk_walk() ? RGBPK_ST_FAILED : RGBPK_ST_OK;

#if IS_ENABLED(CONFIG_SOFLE_TPTUNE)
    case RGBPK_CMD_TP_GET:
    case RGBPK_CMD_TP_SET: {
        struct tptune_cfg c;

        if (rq[1] == RGBPK_CMD_TP_SET) {
            uint8_t mask = in[0];
            uint8_t flags = in[6];

            c.version = TPTUNE_VERSION;
            c.cursor_pct = sys_get_le16(&in[1]);
            c.scroll_pct = sys_get_le16(&in[3]);
            c.tremble = in[5];
            c.dir = in[7];
            c.mom_gain = in[8];
            c.mom_ms = sys_get_le16(&in[9]);
            memcpy(c.mom_curve, &in[11], TPTUNE_MOM_POINTS);
            if (flags & RGBPK_TP_F_DEFAULTS) {
                /* validate the masked values first: invalid => nothing changes */
                if (tptune_set(mask & TPTUNE_M_ALL, &c) == -EINVAL) {
                    return RGBPK_ST_INVALID;
                }
                tptune_reset();
                tptune_set(mask & TPTUNE_M_ALL, &c);
                if (tptune_save()) {
                    return RGBPK_ST_FAILED;
                }
            } else {
                if (tptune_set(mask & TPTUNE_M_ALL, &c)) {
                    return RGBPK_ST_INVALID;
                }
                if ((flags & RGBPK_TP_F_SAVE) && tptune_save()) {
                    return RGBPK_ST_FAILED;
                }
            }
        }
        tptune_get(&c);
        out[0] = c.version;
        sys_put_le16(c.cursor_pct, &out[1]);
        sys_put_le16(c.scroll_pct, &out[3]);
        out[5] = c.tremble;
        out[6] = c.dir;
        out[7] = c.mom_gain;
        sys_put_le16(c.mom_ms, &out[8]);
        memcpy(&out[10], c.mom_curve, TPTUNE_MOM_POINTS);
        return RGBPK_ST_OK;
    }
#endif

    default:
        return RGBPK_ST_BAD_CMD;
    }
}

static void rx_work_fn(struct k_work *work) {
    uint8_t rq[RGBPK_REPORT_SIZE];

    while (k_msgq_get(&rx_q, rq, K_NO_WAIT) == 0) {
        memset(tx, 0, sizeof(tx));
        tx[0] = RGBPK_MAGIC;
        tx[1] = rq[1];
        tx[2] = rq[2];
        tx[3] = handle(rq);

        int err = raise_raw_hid_sent_event(
            (struct raw_hid_sent_event){.data = tx, .length = RGBPK_REPORT_SIZE});
        if (err < 0) {
            LOG_WRN("rgbpk: reply failed (%d)", err);
        }
    }
}

static int rgbpk_hid_listener(const zmk_event_t *eh) {
    const struct raw_hid_received_event *ev = as_raw_hid_received_event(eh);

    if (!ev || !ev->data || ev->length < RGBPK_HDR_SIZE || ev->data[0] != RGBPK_MAGIC) {
        return ZMK_EV_EVENT_BUBBLE; /* not ours (0xAA..0xAF: zmk-hid-host) */
    }

    uint8_t rq[RGBPK_REPORT_SIZE] = {0};

    memcpy(rq, ev->data, MIN((size_t)ev->length, sizeof(rq)));
    if (k_msgq_put(&rx_q, rq, K_NO_WAIT) == 0) {
        k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &rx_work);
    } else {
        LOG_WRN("rgbpk: HID request dropped (queue full)");
    }
    return ZMK_EV_EVENT_BUBBLE; /* nice-oled ignores unknown first bytes */
}

ZMK_LISTENER(rgbpk_hid, rgbpk_hid_listener);
ZMK_SUBSCRIPTION(rgbpk_hid, raw_hid_received_event);

static int rgbpk_hid_init(void) {
    k_work_init(&rx_work, rx_work_fn);
    return 0;
}

SYS_INIT(rgbpk_hid_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
