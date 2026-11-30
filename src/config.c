/* SPDX-License-Identifier: MIT
 *
 * rgbpk configuration: defaults, validation, persistence (single settings key "rgbpk/cfg"),
 * and the get/set API used by the Phase 3 web app. Format: include/rgbpk/config.h.
 *
 * Storage: the entry is 1004 bytes. nice!nano v2 storage_partition is 32 KB (8 x 4 KB NVS sectors);
 * a Zephyr NVS item only has to fit in one sector, so this is fine. Each save appends ~1 KB, the
 * NVS garbage collector reclaims old copies; the debounce below keeps writes rare.
 */

#include <errno.h>
#include <stddef.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/logging/log.h>

#include "internal.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define BRT_CAP CONFIG_RGBPK_BRT_MAX
#define SAVE_DELAY_S 5

/* position of (row, col) for the left half; right half adds 6 (rows 0-2), 8 (row 3), 5 (row 4) */
#define P_ROW(r) ((r) * 12)
#define P_FIRST_R3 36
#define P_FIRST_R4 50

struct rgbpk_cfg rgbpk_cfg;

static bool inited;
/* Guards whole-struct copies of rgbpk_cfg (HID apply, snapshots, save snapshot, defaults). Single
 * field writes from behaviors stay unlocked (one byte/halfword stores are atomic on Cortex-M). */
static struct k_spinlock cfg_lock;
static struct k_work_delayable save_work;
static struct rgbpk_cfg scratch; /* load buffer (boot, main thread) */
static struct rgbpk_cfg snap;    /* save snapshot (system work queue) */

/* ---- CRC-16/CCITT-FALSE, bitwise (1 KB at most a few times per boot) ---- */

static uint16_t crc16(const uint8_t *d, size_t n) {
    uint16_t c = 0xFFFF;

    while (n--) {
        c ^= (uint16_t)(*d++) << 8;
        for (int i = 0; i < 8; i++) {
            c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
        }
    }
    return c;
}

uint16_t rgbpk_crc16(const uint8_t *d, size_t n) { return crc16(d, n); }

uint16_t rgbpk_cfg_crc(const struct rgbpk_cfg *c) {
    return crc16((const uint8_t *)c + offsetof(struct rgbpk_cfg, g),
                 sizeof(*c) - offsetof(struct rgbpk_cfg, g));
}

/* ---- defaults ---- */

static void key_set(struct rgbpk_cfg *c, int layer, int first, int last, uint8_t mode,
                    uint16_t hue, uint8_t sat) {
    struct rgbpk_key_entry e = {.mode = mode, .hue = hue, .sat = sat, .val = 100};

    for (int p = first; p <= last; p++) {
        rgbpk_key_pack(c->keys[layer][p], &e);
    }
}

static void solid(struct rgbpk_cfg *c, int layer, int first, int last, uint16_t hue) {
    key_set(c, layer, first, last, RGBPK_KEY_SOLID, hue, 100);
}

static void cfg_set_defaults(struct rgbpk_cfg *c) {
    memset(c, 0, sizeof(*c)); /* all keys: mode 0 = TRANS */
    c->version = RGBPK_CFG_VERSION;

    c->g.on = IS_ENABLED(CONFIG_RGBPK_ON_START);
    c->g.effect = CONFIG_RGBPK_EFF_START;
    c->g.speed = CONFIG_RGBPK_SPD_START;
    c->g.react = CONFIG_RGBPK_REACT_START;
    c->g.hue = CONFIG_RGBPK_HUE_START;
    c->g.sat = CONFIG_RGBPK_SAT_START;
    c->g.val = MIN(CONFIG_RGBPK_BRT_START, BRT_CAP);

    c->layer[0].react = RGBPK_LAYER_REACT_INHERIT;
    c->layer[0].decay = 60;

    c->fx.hue2 = 180;
    c->fx.sat2 = 100;
    c->fx.angle = 0;
    c->fx.star_density = 5;
    c->fx.star_mode = 0;

    /* BASE (0): all TRANS, the base effect shows through. */

    /* LOWER (1): F/number rows cyan, symbols orange, RGB keys green, thumbs magenta */
    solid(c, 1, P_ROW(0), P_ROW(0) + 11, 190); /* EP_ON, F1..F11 */
    solid(c, 1, P_ROW(1), P_ROW(1) + 11, 190); /* ` 1..0 F12 */
    solid(c, 1, P_ROW(2) + 1, P_ROW(2) + 11, 30); /* ! @ # $ % ^ & * ( ) | */
    solid(c, 1, P_FIRST_R3 + 1, P_FIRST_R3 + 5, 30);   /* = - + { } */
    solid(c, 1, P_FIRST_R3 + 8, P_FIRST_R3 + 13, 30);  /* [ ] ; : \ */
    solid(c, 1, P_ROW(2), P_ROW(2), 120);              /* RGB_TOG */
    solid(c, 1, P_FIRST_R3, P_FIRST_R3, 120);          /* RGB_EFF */
    solid(c, 1, P_FIRST_R4, P_FIRST_R4 + 9, 300);      /* thumb cluster */

    /* RAISE (2): BT blue, edit cyan, nav green, modifiers yellow, delete red */
    solid(c, 2, P_ROW(0), P_ROW(0) + 5, 240);          /* BT_CLR, BT1..5 */
    solid(c, 2, P_ROW(1) + 1, P_ROW(1) + 3, 280);      /* INS PSCR MENU */
    solid(c, 2, P_ROW(1) + 6, P_ROW(1) + 6, 120);      /* PGUP */
    solid(c, 2, P_ROW(1) + 8, P_ROW(1) + 8, 120);      /* UP */
    solid(c, 2, P_ROW(1) + 10, P_ROW(1) + 10, 120);    /* 0 */
    solid(c, 2, P_ROW(2) + 1, P_ROW(2) + 3, 50);       /* ALT CTRL SHIFT */
    solid(c, 2, P_ROW(2) + 5, P_ROW(2) + 5, 0);        /* CAPS */
    solid(c, 2, P_ROW(2) + 6, P_ROW(2) + 9, 120);      /* PGDN LEFT DOWN RIGHT */
    solid(c, 2, P_ROW(2) + 10, P_ROW(2) + 11, 0);      /* DEL BSPC */
    solid(c, 2, P_FIRST_R3 + 1, P_FIRST_R3 + 4, 190);  /* UNDO CUT COPY PASTE */

    /* ADJUST (3): everything dark except BT (blue), CLR (red) and the RGB controls (yellow) */
    key_set(c, 3, 0, RGBPK_NUM_POS - 1, RGBPK_KEY_OFF, 0, 0);
    solid(c, 3, P_ROW(0), P_ROW(0), 0);                /* BT_CLR */
    solid(c, 3, P_ROW(0) + 1, P_ROW(0) + 5, 240);      /* BT1..5 */
    solid(c, 3, P_ROW(0) + 11, P_ROW(0) + 11, 300);    /* studio unlock */
    solid(c, 3, P_ROW(1) + 1, P_ROW(1) + 5, 60);       /* HUD HUI SAD SAI EFF */
    solid(c, 3, P_ROW(2) + 1, P_ROW(2) + 2, 60);       /* BRD BRI */
    solid(c, 3, P_ROW(1) + 6, P_ROW(1) + 7, 120);      /* WALK REACT */
    solid(c, 3, P_FIRST_R3 + 6, P_FIRST_R3 + 6, 60);   /* RGB_TOG (encoder-click position) */
}

/* ---- validation ---- */

static bool key_valid(const uint8_t b[4]) {
    struct rgbpk_key_entry e;

    rgbpk_key_unpack(b, &e);
    return e.mode < RGBPK_KEY_MODE_NUMBER && e.hue < RGBPK_HUE_MAX && e.sat <= RGBPK_SAT_MAX &&
           e.val <= RGBPK_VAL_MAX;
}

static bool global_valid(const struct rgbpk_global *g) {
    return g->effect < RGBPK_EFFECT_NUMBER && g->speed >= 1 && g->speed <= 5 &&
           g->react < RGBPK_REACT_NUMBER && g->hue < RGBPK_HUE_MAX && g->sat <= RGBPK_SAT_MAX &&
           g->val <= RGBPK_VAL_MAX;
}

static bool layer_valid(const struct rgbpk_layer_cfg *l) {
    return (l->react < RGBPK_REACT_NUMBER || l->react == RGBPK_LAYER_REACT_INHERIT) &&
           l->hue < RGBPK_HUE_MAX && l->sat <= RGBPK_SAT_MAX && l->val <= RGBPK_VAL_MAX;
}

/* fx.reserved[0..7]: per-half R,G,B gain offsets, signed -100..+100 ([0..5]), blue->red mix 0..100 ([6],[7]) (see engine.c apply_trim) */
static bool trim_valid(const struct rgbpk_effect_cfg *fx) {
    for (int i = 0; i < 8; i++) {
        int v = (int8_t)fx->reserved[i];

        if (v < (i < 6 ? -100 : 0) || v > 100) {
            return false;
        }
    }
    return true;
}

static bool fx_valid(const struct rgbpk_effect_cfg *fx) {
    return fx->hue2 < RGBPK_HUE_MAX && fx->sat2 <= RGBPK_SAT_MAX && fx->angle < 360 &&
           fx->star_density <= 10 && fx->star_mode <= 2 && trim_valid(fx);
}

/* 0 if valid, else -ENOTSUP (version), -EBADMSG (CRC) or -EINVAL (a value out of range). */
int rgbpk_cfg_check(const struct rgbpk_cfg *c) {
    if (c->version != RGBPK_CFG_VERSION) {
        return -ENOTSUP;
    }
    if (c->crc != rgbpk_cfg_crc(c)) {
        return -EBADMSG;
    }
    if (!global_valid(&c->g)) {
        return -EINVAL;
    }
    if (!layer_valid(&c->hl)) {
        return -EINVAL;
    }
    if (!fx_valid(&c->fx)) {
        return -EINVAL;
    }
    for (int l = 0; l < RGBPK_NUM_LAYERS; l++) {
        for (int p = 0; p < RGBPK_NUM_POS; p++) {
            if (!key_valid(c->keys[l][p])) {
                return -EINVAL;
            }
        }
    }
    return 0;
}

static bool cfg_valid(const struct rgbpk_cfg *c) { return rgbpk_cfg_check(c) == 0; }

/* Validates `c` (incl. CRC), clamps g.val to BRT_MAX, replaces the live config and redraws.
 * Does not persist. Returns the rgbpk_cfg_check() error and leaves the live config untouched. */
int rgbpk_cfg_apply(const struct rgbpk_cfg *c) {
    int err = rgbpk_cfg_check(c);

    if (err) {
        return err;
    }
    rgbpk_cfg_init();
    k_spinlock_key_t key = k_spin_lock(&cfg_lock);
    memcpy(&rgbpk_cfg, c, sizeof(rgbpk_cfg));
    rgbpk_cfg.g.on = rgbpk_cfg.g.on ? 1 : 0;
    rgbpk_cfg.g.val = MIN(rgbpk_cfg.g.val, BRT_CAP);
    k_spin_unlock(&cfg_lock, key);
    rgbpk_effects_reset();
    rgbpk_reactive_clear();
    rgbpk_engine_refresh();
    rgbpk_split_sync_config();
    return 0;
}

/* Consistent copy of the live config with a fresh CRC. */
void rgbpk_cfg_snapshot(struct rgbpk_cfg *out) {
    rgbpk_cfg_init();
    k_spinlock_key_t key = k_spin_lock(&cfg_lock);
    memcpy(out, &rgbpk_cfg, sizeof(*out));
    k_spin_unlock(&cfg_lock, key);
    out->version = RGBPK_CFG_VERSION;
    out->reserved = 0;
    out->crc = rgbpk_cfg_crc(out);
}

/* ---- persistence ---- */

static void save_work_fn(struct k_work *work) {
#if IS_ENABLED(CONFIG_SETTINGS)
    /* copy first so a concurrent edit can't make the CRC disagree with the stored bytes */
    rgbpk_cfg_snapshot(&snap);
    int err = settings_save_one("rgbpk/cfg", &snap, sizeof(snap));
    if (err) {
        LOG_ERR("rgbpk: saving config failed (%d)", err);
    }
#endif
    rgbpk_split_notify_saved();
}

void rgbpk_cfg_init(void) {
    if (inited) {
        return;
    }
    inited = true;
    k_work_init_delayable(&save_work, save_work_fn);
    cfg_set_defaults(&rgbpk_cfg);
}

void rgbpk_cfg_save_later(void) {
#if IS_ENABLED(CONFIG_SETTINGS)
    k_work_reschedule(&save_work, K_SECONDS(SAVE_DELAY_S));
#endif
}

#if IS_ENABLED(CONFIG_SETTINGS)
/* Always returns 0: a non-zero return could abort loading of other subsystems' settings. */
static int cfg_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    const char *next;

    if (settings_name_steq(name, "state", &next) && !next) {
        return 0; /* phase 1 entry, superseded by "cfg"; ignored */
    }
    if (settings_name_steq(name, "cfg", &next) && !next) {
        rgbpk_cfg_init();
        if (len != sizeof(scratch)) {
            LOG_WRN("rgbpk: stored config has size %u, using defaults", (unsigned)len);
            return 0;
        }
        if (read_cb(cb_arg, &scratch, sizeof(scratch)) != (ssize_t)sizeof(scratch)) {
            LOG_WRN("rgbpk: config read failed, using defaults");
            return 0;
        }
        if (!cfg_valid(&scratch)) {
            LOG_WRN("rgbpk: stored config invalid (version/CRC), using defaults");
            return 0;
        }
        k_spinlock_key_t key = k_spin_lock(&cfg_lock);
        memcpy(&rgbpk_cfg, &scratch, sizeof(rgbpk_cfg));
        k_spin_unlock(&cfg_lock, key);
        rgbpk_cfg.g.val = MIN(rgbpk_cfg.g.val, BRT_CAP);
        rgbpk_effects_reset();
        rgbpk_engine_refresh();
        return 0;
    }
    return -ENOENT;
}

SETTINGS_STATIC_HANDLER_DEFINE(rgbpk, "rgbpk", NULL, cfg_settings_set, NULL, NULL);
#endif

/* ---- API ---- */

int rgbpk_save(void) {
#if IS_ENABLED(CONFIG_SETTINGS)
    rgbpk_cfg_init();
    int ret = k_work_reschedule(&save_work, K_NO_WAIT);
    return ret < 0 ? ret : 0;
#else
    return 0;
#endif
}

int rgbpk_restore_defaults(void) {
    rgbpk_cfg_init();
    k_spinlock_key_t key = k_spin_lock(&cfg_lock);
    cfg_set_defaults(&rgbpk_cfg);
    k_spin_unlock(&cfg_lock, key);
    rgbpk_effects_reset();
    rgbpk_engine_refresh();
    rgbpk_split_sync_config();
    return rgbpk_save();
}

int rgbpk_get_key(uint8_t layer, uint8_t pos, struct rgbpk_key_entry *out) {
    if (layer >= RGBPK_NUM_LAYERS || pos >= RGBPK_NUM_POS || !out) {
        return -EINVAL;
    }
    rgbpk_cfg_init();
    rgbpk_key_unpack(rgbpk_cfg.keys[layer][pos], out);
    return 0;
}

int rgbpk_set_key(uint8_t layer, uint8_t pos, const struct rgbpk_key_entry *e) {
    if (layer >= RGBPK_NUM_LAYERS || pos >= RGBPK_NUM_POS || !e ||
        e->mode >= RGBPK_KEY_MODE_NUMBER || e->hue >= RGBPK_HUE_MAX || e->sat > RGBPK_SAT_MAX ||
        e->val > RGBPK_VAL_MAX) {
        return -EINVAL;
    }
    rgbpk_cfg_init();
    rgbpk_key_pack(rgbpk_cfg.keys[layer][pos], e);
    rgbpk_engine_refresh();
    rgbpk_split_sync_config();
    return 0;
}

int rgbpk_get_layer(uint8_t layer, struct rgbpk_layer_cfg *out) {
    if (layer >= RGBPK_NUM_LAYERS || !out) {
        return -EINVAL;
    }
    rgbpk_cfg_init();
    *out = rgbpk_cfg.layer[layer];
    return 0;
}

int rgbpk_set_layer(uint8_t layer, const struct rgbpk_layer_cfg *l) {
    if (layer >= RGBPK_NUM_LAYERS || !l || !layer_valid(l)) {
        return -EINVAL;
    }
    rgbpk_cfg_init();
    rgbpk_cfg.layer[layer] = *l;
    rgbpk_engine_refresh();
    rgbpk_split_sync_config();
    return 0;
}

int rgbpk_get_global(struct rgbpk_global *out) {
    if (!out) {
        return -EINVAL;
    }
    rgbpk_cfg_init();
    *out = rgbpk_cfg.g;
    return 0;
}

int rgbpk_set_global(const struct rgbpk_global *g) {
    if (!g || !global_valid(g)) {
        return -EINVAL;
    }
    rgbpk_cfg_init();
    bool effect_changed = rgbpk_cfg.g.effect != g->effect;

    rgbpk_cfg.g = *g;
    rgbpk_cfg.g.on = g->on ? 1 : 0;
    rgbpk_cfg.g.val = MIN(g->val, BRT_CAP);
    if (effect_changed) {
        rgbpk_effects_reset();
    }
    rgbpk_engine_refresh();
    rgbpk_split_sync_state();
    return 0;
}

int rgbpk_get_fx(struct rgbpk_effect_cfg *out) {
    if (!out) {
        return -EINVAL;
    }
    rgbpk_cfg_init();
    *out = rgbpk_cfg.fx;
    return 0;
}

int rgbpk_set_fx(const struct rgbpk_effect_cfg *fx) {
    if (!fx || !fx_valid(fx)) {
        return -EINVAL;
    }
    rgbpk_cfg_init();
    rgbpk_cfg.fx = *fx;
    rgbpk_engine_refresh();
    rgbpk_split_sync_fx();
    return 0;
}
