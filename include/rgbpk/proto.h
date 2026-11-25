/* SPDX-License-Identifier: MIT
 *
 * rgbpk web-configurator protocol over the raw HID interface (usage page 0xFF60, usage 0x61,
 * 32-byte input/output reports, no report id). Full spec with examples: docs/PROTOCOL.md.
 *
 *   [0]=0x52 (RGBPK_MAGIC)  [1]=cmd  [2]=seq  [3]=status (replies) / 0 (requests)  [4..31]=payload
 *
 * The reply repeats cmd and seq. All multi-byte fields are little endian. Reports whose first byte
 * is not 0x52 belong to zmk-nice-oled / zmk-hid-host (0xAA..0xAF) and are ignored here.
 */
#pragma once

#include <stdint.h>

#define RGBPK_MAGIC 0x52
#define RGBPK_PROTO_VERSION 1
#define RGBPK_REPORT_SIZE 32
#define RGBPK_HDR_SIZE 4
#define RGBPK_CHUNK_MAX 24 /* data bytes per GET_CHUNK / SET_CHUNK */

enum rgbpk_cmd {
    RGBPK_CMD_INFO = 0x01,
    RGBPK_CMD_GET_CHUNK = 0x02,
    RGBPK_CMD_SET_CHUNK = 0x03,
    RGBPK_CMD_PREVIEW = 0x04,
    RGBPK_CMD_SAVE = 0x05,
    RGBPK_CMD_SET_GLOBAL = 0x06,
    RGBPK_CMD_DEFAULTS = 0x07,
    RGBPK_CMD_GET_STATE = 0x08,
    RGBPK_CMD_SET_KEY = 0x09,
    RGBPK_CMD_WALK = 0x0A,
    RGBPK_CMD_TP_GET = 0x0B, /* trackpad tuning (left/central only) */
    RGBPK_CMD_TP_SET = 0x0C,
};

enum rgbpk_status {
    RGBPK_ST_OK = 0,
    RGBPK_ST_BAD_CMD = 1,     /* unknown command */
    RGBPK_ST_BAD_ARG = 2,     /* offset/length/index out of range */
    RGBPK_ST_BAD_CRC = 3,     /* staged image CRC mismatch */
    RGBPK_ST_BAD_VERSION = 4, /* staged image version != cfg version */
    RGBPK_ST_INVALID = 5,     /* a value is out of range (hue>359, bad enum, ...) */
    RGBPK_ST_NO_STAGE = 6,    /* PREVIEW with nothing staged */
    RGBPK_ST_FAILED = 7,      /* internal error (strip not ready, flash, ...) */
};

/* PREVIEW / SAVE request payload[0] flags */
#define RGBPK_F_FIX_CRC 0x01 /* recompute version+CRC of the staged image before validating */

/* SET_GLOBAL: mask bits of payload[0] */
#define RGBPK_G_ON 0x01
#define RGBPK_G_EFFECT 0x02
#define RGBPK_G_SPEED 0x04
#define RGBPK_G_REACT 0x08
#define RGBPK_G_HUE 0x10
#define RGBPK_G_SAT 0x20
#define RGBPK_G_VAL 0x40
#define RGBPK_G_FX 0x80
/* SET_GLOBAL: payload[9] flags (request) */
#define RGBPK_GF_SAVE_LATER 0x01 /* also schedule the debounced (5 s) save */

/* TP_SET: payload[0] mask bits */
#define RGBPK_TP_M_CURSOR 0x01
#define RGBPK_TP_M_SCROLL 0x02
#define RGBPK_TP_M_TREMBLE 0x04
#define RGBPK_TP_M_DIR 0x08 /* payload[7]: TPTUNE_D_* flips (reply payload[6]) */
#define RGBPK_TP_M_MOM 0x10 /* payload[8] gain, [9..10] ms, [11..18] curve (reply [7], [8..9], [10..17]) */
/* TP_SET: payload[6] flags */
#define RGBPK_TP_F_SAVE 0x01     /* persist now (settings key tp/cfg) */
#define RGBPK_TP_F_DEFAULTS 0x02 /* reset all to defaults first, then apply mask, then save */
