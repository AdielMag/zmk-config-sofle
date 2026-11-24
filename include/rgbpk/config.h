/* SPDX-License-Identifier: MIT
 *
 * rgbpk persistent configuration (one settings entry "rgbpk/cfg", 1004 bytes).
 *
 * Layout (all packed, little endian):
 *   off  size
 *     0     1  version        RGBPK_CFG_VERSION
 *     1     1  reserved       0
 *     2     2  crc            CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF) over bytes 4..end
 *     4     8  global         struct rgbpk_global
 *    12    32  layer[4]       struct rgbpk_layer_cfg (8 B each)
 *    44   960  keys[4][60][4] packed key entries, see below
 *
 * Packed key entry (4 bytes). Hue needs 9 bits (0..359), so it is split:
 *   b[0] bits 0..2 : mode (enum rgbpk_key_mode)
 *   b[0] bits 3..6 : reserved, 0
 *   b[0] bit  7    : hue bit 8
 *   b[1]           : hue bits 0..7
 *   b[2]           : saturation 0..100
 *   b[3]           : value 0..100 (clamped to RGBPK_BRT_MAX when rendered)
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <rgbpk/layout_sofle.h> /* RGBPK_NUM_POS */

#define RGBPK_CFG_VERSION 2
#define RGBPK_NUM_LAYERS 4 /* BASE, LOWER, RAISE, ADJUST */

/* layer.react value meaning "use the global keypress effect" */
#define RGBPK_LAYER_REACT_INHERIT 0xFF

enum rgbpk_key_mode {
    RGBPK_KEY_TRANS,    /* fall through to the next lower active layer */
    RGBPK_KEY_OFF,      /* black */
    RGBPK_KEY_SOLID,    /* the entry's HSV */
    RGBPK_KEY_EFFECT,   /* keep the base effect pixel */
    RGBPK_KEY_NO_REACT, /* HSV if value > 0, else base effect; no keypress effects on this key */
    RGBPK_KEY_MODE_NUMBER,
};

/* Unpacked key entry, for the API. */
struct rgbpk_key_entry {
    uint8_t mode; /* enum rgbpk_key_mode */
    uint16_t hue; /* 0..359 */
    uint8_t sat;  /* 0..100 */
    uint8_t val;  /* 0..100 */
};

struct __attribute__((packed)) rgbpk_global {
    uint8_t on;
    uint8_t effect; /* enum rgbpk_effect */
    uint8_t speed;  /* 1..5 */
    uint8_t react;  /* enum rgbpk_react */
    uint16_t hue;   /* 0..359 */
    uint8_t sat;    /* 0..100 */
    uint8_t val;    /* 0..100, clamped to RGBPK_BRT_MAX */
};

struct __attribute__((packed)) rgbpk_layer_cfg {
    uint8_t react;        /* enum rgbpk_react, or RGBPK_LAYER_REACT_INHERIT */
    uint8_t decay;        /* reserved for Phase 3 (fade length), currently unused */
    uint8_t ripple_speed; /* reserved for Phase 3, currently unused */
    uint8_t flags;        /* reserved */
    uint16_t hue;         /* keypress highlight colour; used only if val > 0 */
    uint8_t sat;
    uint8_t val;
};

struct __attribute__((packed)) rgbpk_effect_cfg {
    uint16_t hue2;        /* 0..359, secondary/end hue for gradient & wave */
    uint8_t sat2;         /* 0..100, secondary/end sat */
    uint16_t angle;       /* 0..359, angle in degrees (0=L->R, 90=T->B) */
    uint8_t star_density; /* 1..10, starlight spawn density */
    uint8_t star_mode;    /* 0=single, 1=rainbow/multi, 2=gradient */
    uint8_t reserved[17]; /* pads to 24 bytes */
};

struct __attribute__((packed)) rgbpk_cfg {
    uint8_t version;
    uint8_t reserved;
    uint16_t crc;
    struct rgbpk_global g;
    union {
        struct rgbpk_layer_cfg layer[RGBPK_NUM_LAYERS];
        struct {
            struct rgbpk_layer_cfg hl;
            struct rgbpk_effect_cfg fx;
        };
    };
    uint8_t keys[RGBPK_NUM_LAYERS][RGBPK_NUM_POS][4];
};

_Static_assert(sizeof(struct rgbpk_cfg) == 4 + 8 + 32 + RGBPK_NUM_LAYERS * RGBPK_NUM_POS * 4,
               "rgbpk_cfg layout");

static inline void rgbpk_key_pack(uint8_t b[4], const struct rgbpk_key_entry *e) {
    b[0] = (uint8_t)((e->mode & 0x07) | ((e->hue >> 1) & 0x80));
    b[1] = (uint8_t)(e->hue & 0xFF);
    b[2] = e->sat;
    b[3] = e->val;
}

static inline void rgbpk_key_unpack(const uint8_t b[4], struct rgbpk_key_entry *e) {
    e->mode = b[0] & 0x07;
    e->hue = (uint16_t)(((b[0] & 0x80) << 1) | b[1]);
    e->sat = b[2];
    e->val = b[3];
}
