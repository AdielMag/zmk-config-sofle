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
/* True while any fade/ripple is still animating (renderer then runs at ~60 fps). */
bool rgbpk_reactive_busy(void);
/* Blends the keypress overlay towards `hi` in px (uncapped). */
void rgbpk_reactive_apply(uint32_t now, struct led_rgb hi, struct led_rgb *px);
