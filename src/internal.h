/* SPDX-License-Identifier: MIT */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <zephyr/drivers/led_strip.h>

#include <rgbpk/rgbpk.h>
#include <rgbpk/layout_sofle.h>

struct rgbpk_params {
    uint8_t effect;
    uint8_t speed;
    uint16_t hue;
    uint8_t sat;
    uint8_t val;
    struct rgbpk_effect_cfg fx;
};

/* effects.c */
struct led_rgb rgbpk_hsv_to_rgb(uint16_t h, uint8_t s, uint8_t v);
void rgbpk_effects_reset(void);
uint32_t rgbpk_effects_anim_get(void); /* animation phase, synced central -> peripheral */
void rgbpk_effects_anim_set(uint32_t v);
/* Fills px[0..RGBPK_NUM_LEDS-1] with the (uncapped) base effect and advances the animation. */
void rgbpk_effects_render(const struct rgbpk_params *p, uint32_t dt_ms, struct led_rgb *px);

/* reactive.c */
void rgbpk_reactive_clear(void);
void rgbpk_reactive_press(uint8_t mode, uint8_t led, uint32_t now);
/* Key released: a HELD key starts fading. Returns true if an animation was affected. */
bool rgbpk_reactive_release(uint8_t led, uint32_t now);
/* True while any fade/ripple is still animating (renderer then runs at ~60 fps). */
bool rgbpk_reactive_busy(void);
/* Blends the keypress overlay towards `hi` in px (uncapped). COLOR presses use their own hue at
 * value `color_val`. LEDs set in `exclude_mask` are left untouched. */
void rgbpk_reactive_apply(uint32_t now, struct led_rgb hi, uint8_t color_val,
                          uint32_t exclude_mask, struct led_rgb *px);

/* config.c */
extern struct rgbpk_cfg rgbpk_cfg; /* live config, defaults until settings are loaded */
void rgbpk_cfg_init(void);         /* idempotent; call before using rgbpk_cfg */
void rgbpk_cfg_save_later(void);   /* debounced persist */
uint16_t rgbpk_cfg_crc(const struct rgbpk_cfg *c); /* CRC-16/CCITT-FALSE over bytes 4..end */
int rgbpk_cfg_check(const struct rgbpk_cfg *c);    /* 0, -ENOTSUP version, -EBADMSG crc, -EINVAL */
int rgbpk_cfg_apply(const struct rgbpk_cfg *c);    /* check + install live + redraw; no persist */
void rgbpk_cfg_snapshot(struct rgbpk_cfg *out);    /* consistent copy of live cfg, CRC filled */

/* engine.c: redraw soon after a config change / load */
void rgbpk_engine_refresh(void);
/* live state for the web app */
uint32_t rgbpk_engine_layer_mask(void);
uint8_t rgbpk_engine_top_layer(void);
#define RGBPK_STATE_ON BIT(0)
#define RGBPK_STATE_IDLE BIT(1)
#define RGBPK_STATE_WALKING BIT(2)
uint8_t rgbpk_engine_flags(void);

/* config.c: CRC-16/CCITT-FALSE over an arbitrary buffer (same as rgbpk_cfg_crc) */
uint16_t rgbpk_crc16(const uint8_t *d, size_t n);

/* engine.c: layer mask pushed by the central (peripheral builds have no keymap of their own) */
void rgbpk_engine_set_layer_mask(uint32_t mask);
/* Peripheral: the central reports whether the keyboard is in use (typing on the left half only
 * must keep the right half lit). Expires on its own if the central stops reporting. */
void rgbpk_engine_set_remote_active(bool active);
/* Central: local ZMK activity state is ACTIVE */
bool rgbpk_engine_local_active(void);

/* split_sync.c (Phase 4): central -> peripheral sync, see docs/PROTOCOL.md "Split sync".
 * The notify calls are no-ops on non-central builds. */
#if IS_ENABLED(CONFIG_RGBPK_SPLIT_SYNC) && IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
void rgbpk_split_sync_fx(void);      /* effect colours/angle changed */
void rgbpk_split_sync_state(void);   /* global settings + layer mask changed */
void rgbpk_split_sync_config(void);  /* key table / layer config / everything changed */
void rgbpk_split_notify_saved(void); /* config was persisted: peripheral persists too */
#else
static inline void rgbpk_split_sync_fx(void) {}
static inline void rgbpk_split_sync_state(void) {}
static inline void rgbpk_split_sync_config(void) {}
static inline void rgbpk_split_notify_saved(void) {}
#endif

/* Sync messages travel as &rgbpk bindings: param1 bits 31..24 = RGBPK_SYNC_MARK | cmd. All real
 * &rgbpk params are < 64, so the two ranges never collide. */
#define RGBPK_SYNC_MARK 0xC0
#define RGBPK_SYNC_IS(p1) (((p1) >> 24) >= RGBPK_SYNC_MARK)
#if IS_ENABLED(CONFIG_RGBPK_SPLIT_SYNC)
/* Peripheral side: handle one sync message (param1, param2, event position byte). */
int rgbpk_split_rx(uint32_t param1, uint32_t param2, uint8_t pos);
#endif
