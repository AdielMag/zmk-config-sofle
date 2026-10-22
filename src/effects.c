/* SPDX-License-Identifier: MIT */

#include <string.h>

#include "internal.h"

/* Animation phase in 1/256 units of the effect's own unit (degrees, or breathe ticks). */
static uint32_t anim;

/* Rates match the old rgb_underglow at its 20 Hz tick, in units per second per speed step. */
#define SWIRL_RATE 40     /* deg/s */
#define SPECTRUM_RATE 20  /* deg/s */
#define BREATHE_RATE 200  /* ticks/s */
#define BREATHE_PERIOD 2400
#define WAVE_RATE 40      /* x units/s (0..255 = one sweep) */
#define RADIAL_RATE 40    /* deg/s */
#define CENTER_X 128
#define CENTER_Y 90
#define STAR_MAX 510      /* twinkle phase 1..STAR_MAX, 0 = idle */
#define STAR_RATE 142     /* phase units per ms per speed step / 1000 */

static uint16_t star[RGBPK_NUM_LEDS];
static uint32_t rng = 0x2545F491;

static uint32_t rand8(void) {
    /* xorshift32 */
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng >> 24;
}

static uint32_t isqrt32(uint32_t v) {
    uint32_t r = 0;
    uint32_t b = 1UL << 30;

    while (b > v) {
        b >>= 2;
    }
    while (b) {
        if (v >= r + b) {
            v -= r + b;
            r = (r >> 1) + b;
        } else {
            r >>= 1;
        }
        b >>= 2;
    }
    return r;
}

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

void rgbpk_effects_reset(void) {
    anim = 0;
    memset(star, 0, sizeof(star));
}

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
    case RGBPK_EFFECT_WAVE:
        rate = WAVE_RATE;
        period = 256;
        break;
    case RGBPK_EFFECT_RADIAL:
        rate = RADIAL_RATE;
        period = RGBPK_HUE_MAX;
        break;
    default: /* solid, gradient, starlight: no phase animation */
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
        case RGBPK_EFFECT_WAVE: {
            /* band travelling towards +x: triangle of the phase, 0..254 */
            uint32_t ph = (step + 256 - rgbpk_led_x[i]) & 0xFF;
            uint32_t tri = (ph < 128 ? ph : 255 - ph) * 2;
            uint32_t v = p->val * (25 + 75 * tri / 255) / 100;
            uint16_t h = (uint16_t)((p->hue + 40 * tri / 255) % RGBPK_HUE_MAX);
            px[i] = rgbpk_hsv_to_rgb(h, p->sat, (uint8_t)v);
            break;
        }
        case RGBPK_EFFECT_RADIAL: {
            int dx = (int)rgbpk_led_x[i] - CENTER_X;
            int dy = (int)rgbpk_led_y[i] - CENTER_Y;
            uint32_t d = isqrt32((uint32_t)(dx * dx + dy * dy));
            /* rings move outward as step grows */
            px[i] = rgbpk_hsv_to_rgb((uint16_t)((d * 2 + RGBPK_HUE_MAX - step) % RGBPK_HUE_MAX),
                                     p->sat, p->val);
            break;
        }
        case RGBPK_EFFECT_GRADIENT:
            px[i] = rgbpk_hsv_to_rgb(
                (uint16_t)((p->hue + 120 * (uint32_t)rgbpk_led_x[i] / 255) % RGBPK_HUE_MAX), p->sat,
                p->val);
            break;
        case RGBPK_EFFECT_STARLIGHT: {
            uint32_t ph = star[i];
            uint32_t tri = ph == 0 ? 0 : (ph <= STAR_MAX / 2 ? ph : STAR_MAX + 1 - ph) * 100 /
                                             (STAR_MAX / 2);
            px[i] = rgbpk_hsv_to_rgb(p->hue, p->sat, (uint8_t)(tri * p->val / 100));
            break;
        }
        default:
            px[i] = rgbpk_hsv_to_rgb(p->hue, p->sat, p->val);
            break;
        }
    }

    if (p->effect == RGBPK_EFFECT_STARLIGHT) {
        uint32_t inc = dt_ms * p->speed * STAR_RATE / 1000;
        uint32_t thr = (p->speed * dt_ms * 256 + 4000) / 8000; /* spawn chance per idle LED per frame, /256 */

        inc = inc ? inc : 1;
        for (int i = 0; i < RGBPK_NUM_LEDS; i++) {
            if (star[i]) {
                star[i] = (star[i] + inc > STAR_MAX) ? 0 : (uint16_t)(star[i] + inc);
            } else if (rand8() < thr) {
                star[i] = 1;
            }
        }
    }

    if (rate) {
        /* max 200 * 5 * 256 * 100 ms = 25.6M, fits uint32 */
        anim += (rate * p->speed * 256 * dt_ms) / 1000;
        anim %= period * 256;
    }
}
