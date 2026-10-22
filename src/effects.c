/* SPDX-License-Identifier: MIT */

#include "internal.h"

/* Animation phase in 1/256 units of the effect's own unit (degrees, or breathe ticks). */
static uint32_t anim;

/* Rates match the old rgb_underglow at its 20 Hz tick, in units per second per speed step. */
#define SWIRL_RATE 40     /* deg/s */
#define SPECTRUM_RATE 20  /* deg/s */
#define BREATHE_RATE 200  /* ticks/s */
#define BREATHE_PERIOD 2400

struct led_rgb rgbpk_hsv_to_rgb(uint16_t h, uint8_t s, uint8_t v) {
    uint32_t V = (uint32_t)(v > 100 ? 100 : v) * 255 / 100;
    uint32_t S = (uint32_t)(s > 100 ? 100 : s) * 255 / 100;
    h %= 360;
    uint32_t region = h / 60;
    uint32_t rem = (uint32_t)(h % 60) * 255 / 60;

    uint32_t p = V * (255 - S) / 255;
    uint32_t q = V * (255 - (S * rem) / 255) / 255;
    uint32_t t = V * (255 - (S * (255 - rem)) / 255) / 255;
    uint32_t r, g, b;

    switch (region) {
    case 0:
        r = V, g = t, b = p;
        break;
    case 1:
        r = q, g = V, b = p;
        break;
    case 2:
        r = p, g = V, b = t;
        break;
    case 3:
        r = p, g = q, b = V;
        break;
    case 4:
        r = t, g = p, b = V;
        break;
    default:
        r = V, g = p, b = q;
        break;
    }

    struct led_rgb out = {.r = (uint8_t)r, .g = (uint8_t)g, .b = (uint8_t)b};
    return out;
}

void rgbpk_effects_reset(void) { anim = 0; }

void rgbpk_effects_render(const struct rgbpk_params *p, uint32_t dt_ms, struct led_rgb *px) {
    uint32_t rate;
    uint32_t period;

    switch (p->effect) {
    case RGBPK_EFFECT_BREATHE:
        rate = BREATHE_RATE;
        period = BREATHE_PERIOD;
        break;
    case RGBPK_EFFECT_SPECTRUM:
        rate = SPECTRUM_RATE;
        period = RGBPK_HUE_MAX;
        break;
    case RGBPK_EFFECT_SWIRL:
        rate = SWIRL_RATE;
        period = RGBPK_HUE_MAX;
        break;
    default:
        rate = 0;
        period = RGBPK_HUE_MAX;
        break;
    }

    uint32_t step = anim >> 8; /* whole units, 0..period-1 */

    for (int i = 0; i < RGBPK_NUM_LEDS; i++) {
        switch (p->effect) {
        case RGBPK_EFFECT_BREATHE: {
            /* triangle 0..100..0 over the period, scaled by the user's value */
            uint32_t d = step > BREATHE_PERIOD / 2 ? step - BREATHE_PERIOD / 2
                                                    : BREATHE_PERIOD / 2 - step;
            uint32_t tri = d / (BREATHE_PERIOD / 200);
            px[i] = rgbpk_hsv_to_rgb(p->hue, p->sat, (uint8_t)(tri * p->val / 100));
            break;
        }
        case RGBPK_EFFECT_SPECTRUM:
            px[i] = rgbpk_hsv_to_rgb((uint16_t)step, p->sat, p->val);
            break;
        case RGBPK_EFFECT_SWIRL:
            px[i] = rgbpk_hsv_to_rgb((uint16_t)((rgbpk_led_hue[i] + step) % RGBPK_HUE_MAX),
                                     p->sat, p->val);
            break;
        default:
            px[i] = rgbpk_hsv_to_rgb(p->hue, p->sat, p->val);
            break;
        }
    }

    if (rate) {
        /* max 200 * 5 * 256 * 100 ms = 25.6M, fits uint32 */
        anim += (rate * p->speed * 256 * dt_ms) / 1000;
        anim %= period * 256;
    }
}
