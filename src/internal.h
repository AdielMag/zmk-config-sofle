/* SPDX-License-Identifier: MIT */
#pragma once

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
};

/* effects.c */
struct led_rgb rgbpk_hsv_to_rgb(uint16_t h, uint8_t s, uint8_t v);
void rgbpk_effects_reset(void);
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

/* engine.c: redraw soon after a config change / load */
void rgbpk_engine_refresh(void);
