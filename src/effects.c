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
static uint16_t star_hue[RGBPK_NUM_LEDS];
static uint8_t star_sat[RGBPK_NUM_LEDS];
static uint32_t rng = 0x2545F491;

static const uint16_t sin_lut[91] = {
    0, 4, 9, 13, 18, 22, 27, 31, 36, 40, 44, 49, 53, 58, 62, 66,
    71, 75, 79, 83, 88, 92, 96, 100, 104, 108, 112, 116, 120, 124, 128, 132,
    136, 139, 143, 147, 150, 154, 158, 161, 165, 168, 171, 175, 178, 181, 184, 187,
    190, 193, 196, 199, 202, 204, 207, 210, 212, 215, 217, 219, 222, 224, 226, 228,
    230, 232, 234, 236, 237, 239, 241, 242, 243, 245, 246, 247, 248, 249, 250, 251,
    252, 253, 254, 254, 255, 255, 255, 256, 256, 256, 256
};

static int32_t sin256(uint16_t deg) {
    deg %= 360;
    if (deg <= 90) return sin_lut[deg];
    if (deg <= 180) return sin_lut[180 - deg];
    if (deg <= 270) return -sin_lut[deg - 180];
    return -sin_lut[360 - deg];
}

static int32_t cos256(uint16_t deg) {
    return sin256((deg + 90) % 360);
}

/* Keyboard-wide x for gradient/wave: each half has its own 0..255 x (outer column .. inner column on
 * the left, inner .. outer on the right), so squeeze them into one continuous 0..255 across both. */
static inline uint8_t board_x(uint8_t x) {
#if defined(CONFIG_ZMK_SPLIT) && !defined(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    return (uint8_t)(128 + x / 2);
#else
    return (uint8_t)(x / 2);
#endif
}

/* Projects LED (x, y) along `angle_deg` to a normalized [0, 255] coordinate. */
static uint8_t project_coord(uint8_t x, uint8_t y, uint16_t angle_deg) {
    int32_t c = cos256(angle_deg);
    int32_t s = sin256(angle_deg);
    int32_t dx = (int32_t)x - CENTER_X;
    int32_t dy = (int32_t)y - CENTER_Y;
    int32_t proj = (dx * c + dy * s) / 256;
    int32_t t = proj + 128;
    if (t < 0) return 0;
    if (t > 255) return 255;
    return (uint8_t)t;
}

/* Shortest-arc hue interpolation: t in 0..255 */
static uint16_t lerp_hue(uint16_t h1, uint16_t h2, uint8_t t) {
    int32_t diff = ((int32_t)h2 - (int32_t)h1) % 360;
    if (diff > 180) diff -= 360;
    else if (diff < -180) diff += 360;
    int32_t h = (int32_t)h1 + diff * (int32_t)t / 255;
    if (h < 0) h += 360;
    return (uint16_t)(h % 360);
}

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

uint32_t rgbpk_effects_anim_get(void) { return anim; }
void rgbpk_effects_anim_set(uint32_t v) { anim = v; }

void rgbpk_effects_reset(void) {
    anim = 0;
    memset(star, 0, sizeof(star));
    memset(star_hue, 0, sizeof(star_hue));
    memset(star_sat, 0, sizeof(star_sat));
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
            uint8_t coord = project_coord(board_x(rgbpk_led_x[i]), rgbpk_led_y[i], p->fx.angle);
            /* band travelling along the angle: triangle of the phase, 0..254 */
            uint32_t ph = (step + 256 - coord) & 0xFF;
            uint32_t tri = (ph < 128 ? ph : 255 - ph) * 2;
            uint16_t hue2 = p->fx.hue2;
            uint8_t sat2 = p->fx.sat2;
            if (hue2 == 0 && sat2 == 0) {
                hue2 = (p->hue + 180) % RGBPK_HUE_MAX;
                sat2 = p->sat ? p->sat : 100;
            }
            uint16_t h = lerp_hue(p->hue, hue2, (uint8_t)tri);
            uint8_t s = (uint8_t)(p->sat + ((int32_t)sat2 - (int32_t)p->sat) * (int32_t)tri / 255);
            uint32_t v = p->val * (50 + 50 * tri / 255) / 100;
            px[i] = rgbpk_hsv_to_rgb(h, s, (uint8_t)v);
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
        case RGBPK_EFFECT_GRADIENT: {
            uint8_t t = project_coord(board_x(rgbpk_led_x[i]), rgbpk_led_y[i], p->fx.angle);
            uint16_t hue2 = p->fx.hue2;
            uint8_t sat2 = p->fx.sat2;
            if (hue2 == 0 && sat2 == 0) {
                hue2 = (p->hue + 180) % RGBPK_HUE_MAX;
                sat2 = p->sat ? p->sat : 100;
            }
            uint16_t h = lerp_hue(p->hue, hue2, t);
            uint8_t s = (uint8_t)(p->sat + ((int32_t)sat2 - (int32_t)p->sat) * (int32_t)t / 255);
            px[i] = rgbpk_hsv_to_rgb(h, s, p->val);
            break;
        }
        case RGBPK_EFFECT_STARLIGHT: {
            uint32_t ph = star[i];
            uint32_t tri = ph == 0 ? 0 : (ph <= STAR_MAX / 2 ? ph : STAR_MAX + 1 - ph) * 100 /
                                             (STAR_MAX / 2);
            px[i] = rgbpk_hsv_to_rgb(star_hue[i], star_sat[i], (uint8_t)(tri * p->val / 100));
            break;
        }
        case RGBPK_EFFECT_NONE:
            px[i] = (struct led_rgb){0, 0, 0};
            break;
        default:
            px[i] = rgbpk_hsv_to_rgb(p->hue, p->sat, p->val);
            break;
        }
    }

    if (p->effect == RGBPK_EFFECT_STARLIGHT) {
        uint32_t inc = dt_ms * p->speed * STAR_RATE / 1000;
        uint8_t density = p->fx.star_density ? p->fx.star_density : 5;
        if (density > 10) density = 10;
        uint32_t thr = (density * p->speed * dt_ms * 256 + 1000) / 4000;
        uint16_t hue2 = p->fx.hue2;
        uint8_t sat2 = p->fx.sat2;
        if (hue2 == 0 && sat2 == 0) {
            hue2 = (p->hue + 180) % RGBPK_HUE_MAX;
            sat2 = p->sat ? p->sat : 100;
        }

        inc = inc ? inc : 1;
        for (int i = 0; i < RGBPK_NUM_LEDS; i++) {
            if (star[i]) {
                star[i] = (star[i] + inc > STAR_MAX) ? 0 : (uint16_t)(star[i] + inc);
            } else if (rand8() < thr) {
                star[i] = 1;
                if (p->fx.star_mode == 1) {
                    star_hue[i] = (uint16_t)((rand8() * 360) / 256);
                    star_sat[i] = p->sat ? p->sat : 100;
                } else if (p->fx.star_mode == 2) {
                    /* colour follows the keyboard-wide gradient position, so both halves agree */
                    uint8_t r = project_coord(board_x(rgbpk_led_x[i]), rgbpk_led_y[i], p->fx.angle);
                    star_hue[i] = lerp_hue(p->hue, hue2, r);
                    star_sat[i] = (uint8_t)(p->sat + ((int32_t)sat2 - (int32_t)p->sat) * (int32_t)r / 255);
                } else {
                    star_hue[i] = p->hue;
                    star_sat[i] = p->sat;
                }
            }
        }
    }

    if (rate) {
        /* max 200 * 5 * 256 * 100 ms = 25.6M, fits uint32 */
        anim += (rate * p->speed * 256 * dt_ms) / 1000;
        anim %= period * 256;
    }
}
