/* SPDX-License-Identifier: MIT
 *
 * Live trackpad tuning (input processor zmk,input-processor-tptune, left/central half only).
 * Settings are persisted under the Zephyr settings key "tp/cfg", separate from "rgbpk/cfg".
 */
#pragma once

#include <stdint.h>

#define TPTUNE_VERSION 1
#define TPTUNE_PCT_MIN 25
#define TPTUNE_PCT_MAX 400
#define TPTUNE_PCT_DEFAULT 100
#define TPTUNE_SCROLL_DEFAULT 50 /* overlay scroll-sensitivity is 100 (no driver truncation) */
#define TPTUNE_TREMBLE_MAX 8
#define TPTUNE_TREMBLE_DEFAULT 2

/* tptune_set() mask bits */
#define TPTUNE_M_CURSOR 0x01
#define TPTUNE_M_SCROLL 0x02
#define TPTUNE_M_TREMBLE 0x04

struct tptune_cfg {
    uint8_t version;
    uint16_t cursor_pct; /* 25..400, 100 = unchanged */
    uint16_t scroll_pct; /* 25..400, 100 = unchanged */
    uint8_t tremble;     /* 0..8 counts, 0 = gate off */
} __packed;

void tptune_defaults(struct tptune_cfg *out);   /* factory values (does not touch live state) */
void tptune_get(struct tptune_cfg *out);        /* live values */
int tptune_set(uint8_t mask, const struct tptune_cfg *v); /* -EINVAL (nothing changed) if a masked value is out of range */
int tptune_reset(void);                         /* live values = defaults, clears filter state */
int tptune_save(void);                          /* persist live values (async) */
