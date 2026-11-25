/* SPDX-License-Identifier: MIT
 *
 * Live trackpad tuning (input processor zmk,input-processor-tptune, left/central half only).
 * Settings are persisted under the Zephyr settings key "tp/cfg", separate from "rgbpk/cfg".
 */
#pragma once

#include <stdint.h>

#define TPTUNE_VERSION 3 /* v2 added dir, v3 momentum; older blobs load with defaults for the rest */
#define TPTUNE_PCT_MIN 25
#define TPTUNE_SCROLL_MIN 5
#define TPTUNE_PCT_MAX 400
#define TPTUNE_PCT_DEFAULT 100
#define TPTUNE_SCROLL_DEFAULT 50 /* overlay scroll-sensitivity is 100 (no driver truncation) */
#define TPTUNE_TREMBLE_MAX 8
#define TPTUNE_TREMBLE_DEFAULT 0
#define TPTUNE_MOM_GAIN_MAX 200     /* % of the release speed; 0 = momentum off */
#define TPTUNE_MOM_GAIN_DEFAULT 65
#define TPTUNE_MOM_MS_MIN 100
#define TPTUNE_MOM_MS_MAX 3000
#define TPTUNE_MOM_MS_DEFAULT 1000
#define TPTUNE_MOM_POINTS 8         /* speed curve points, evenly spaced over mom_ms */
#define TPTUNE_MOM_CURVE_DEFAULT {255, 142, 78, 42, 22, 10, 4, 0}

/* tptune_set() mask bits */
#define TPTUNE_M_CURSOR 0x01
#define TPTUNE_M_SCROLL 0x02
#define TPTUNE_M_TREMBLE 0x04
#define TPTUNE_M_DIR 0x08
#define TPTUNE_M_MOM 0x10 /* mom_gain + mom_ms + mom_curve */
#define TPTUNE_M_ALL 0x1F

/* dir bits: flip relative to the driver/overlay orientation */
#define TPTUNE_D_CURSOR_X 0x01
#define TPTUNE_D_CURSOR_Y 0x02
#define TPTUNE_D_SCROLL_V 0x04
#define TPTUNE_D_SCROLL_H 0x08
#define TPTUNE_D_ALL 0x0F

struct tptune_cfg {
    uint8_t version;
    uint16_t cursor_pct; /* 25..400, 100 = unchanged */
    uint16_t scroll_pct; /* 25..400, 100 = unchanged */
    uint8_t tremble;     /* 0..8 counts, 0 = gate off */
    uint8_t dir;         /* TPTUNE_D_* flips */
    /* momentum scroll after lifting mid-scroll */
    uint8_t mom_gain;    /* 0..200 % of the release speed, 0 = off */
    uint16_t mom_ms;     /* 100..3000 ms total coast time */
    uint8_t mom_curve[TPTUNE_MOM_POINTS]; /* speed 0..255 at t = i/7 * mom_ms */
} __packed;

void tptune_defaults(struct tptune_cfg *out);   /* factory values (does not touch live state) */
void tptune_get(struct tptune_cfg *out);        /* live values */
int tptune_set(uint8_t mask, const struct tptune_cfg *v); /* -EINVAL (nothing changed) if a masked value is out of range */
int tptune_reset(void);                         /* live values = defaults, clears filter state */
int tptune_save(void);                          /* persist live values (async) */
