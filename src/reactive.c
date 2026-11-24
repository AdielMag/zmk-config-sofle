/* SPDX-License-Identifier: MIT */

#include <zephyr/kernel.h>
#include <zephyr/spinlock.h>

#include "internal.h"

#define FADE_MS 600
#define RIPPLE_MS_PER_UNIT 2 /* constant wave speed: 0.5 layout units per ms, from any key */
#define RIPPLE_HALF_W 56
#define MAX_RIPPLES 4
#define HELD_MAX_MS 15000 /* safety: a missed release must not leave a key lit forever */
#define COLOR_HUE_STEP 47 /* hue added per keystroke in COLOR mode */

BUILD_ASSERT(RGBPK_NUM_LEDS <= 32, "fade mask is 32 bits");

struct ripple {
    uint32_t t0;
    uint16_t dur; /* ms until the wave has passed the farthest LED from the origin */
    uint8_t led;
    bool used;
};

static struct k_spinlock lock;
static uint32_t fade_t0[RGBPK_NUM_LEDS];
static uint32_t fade_mask;
static uint32_t held_mask;  /* subset of fade_mask: key still down, stays at full level */
static uint32_t color_mask; /* subset of fade_mask: uses fade_hue instead of the highlight */
static uint16_t fade_hue[RGBPK_NUM_LEDS];
static uint16_t next_hue;
static struct ripple ripples[MAX_RIPPLES];
static uint8_t ripple_next;

/* a press can land just after the renderer sampled `now`: clamp negative ages to 0 */
static uint32_t age_of(uint32_t now, uint32_t t0) {
    int32_t d = (int32_t)(now - t0);
    return d < 0 ? 0 : (uint32_t)d;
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

void rgbpk_reactive_clear(void) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    fade_mask = 0;
    held_mask = 0;
    color_mask = 0;
    for (int i = 0; i < MAX_RIPPLES; i++) {
        ripples[i].used = false;
    }
    k_spin_unlock(&lock, key);
}

void rgbpk_reactive_press(uint8_t mode, uint8_t led, uint32_t now) {
    if (led >= RGBPK_NUM_LEDS) {
        return;
    }

    k_spinlock_key_t key = k_spin_lock(&lock);
    if (mode == RGBPK_REACT_FADE || mode == RGBPK_REACT_HELD || mode == RGBPK_REACT_COLOR) {
        uint32_t bit = 1UL << led;

        fade_t0[led] = now;
        fade_mask |= bit;
        held_mask &= ~bit;
        color_mask &= ~bit;
        if (mode == RGBPK_REACT_HELD) {
            held_mask |= bit;
        } else if (mode == RGBPK_REACT_COLOR) {
            fade_hue[led] = next_hue;
            next_hue = (next_hue + COLOR_HUE_STEP) % 360;
            color_mask |= bit;
        }
    } else if (mode == RGBPK_REACT_RIPPLE) {
        ripples[ripple_next].t0 = now;
        uint32_t maxd = 0;
        for (int i = 0; i < RGBPK_NUM_LEDS; i++) {
            int dx = (int)rgbpk_led_x[i] - (int)rgbpk_led_x[led];
            int dy = (int)rgbpk_led_y[i] - (int)rgbpk_led_y[led];
            uint32_t d = isqrt32((uint32_t)(dx * dx + dy * dy));
            maxd = d > maxd ? d : maxd;
        }
        ripples[ripple_next].dur = (maxd + RIPPLE_HALF_W) * RIPPLE_MS_PER_UNIT;
        ripples[ripple_next].led = led;
        ripples[ripple_next].used = true;
        ripple_next = (ripple_next + 1) % MAX_RIPPLES;
    }
    k_spin_unlock(&lock, key);
}

bool rgbpk_reactive_release(uint8_t led, uint32_t now) {
    bool hit = false;

    if (led >= RGBPK_NUM_LEDS) {
        return false;
    }
    k_spinlock_key_t key = k_spin_lock(&lock);
    if (held_mask & (1UL << led)) {
        held_mask &= ~(1UL << led);
        fade_t0[led] = now; /* fade starts at release */
        hit = true;
    }
    k_spin_unlock(&lock, key);
    return hit;
}

bool rgbpk_reactive_busy(void) {
    bool busy = fade_mask != 0;

    for (int i = 0; i < MAX_RIPPLES; i++) {
        busy = busy || ripples[i].used;
    }
    return busy;
}

static void blend(struct led_rgb *px, struct led_rgb hi, uint32_t k) {
    /* k: 0..255, towards hi */
    px->r = (uint8_t)((px->r * (255 - k) + hi.r * k) / 255);
    px->g = (uint8_t)((px->g * (255 - k) + hi.g * k) / 255);
    px->b = (uint8_t)((px->b * (255 - k) + hi.b * k) / 255);
}

void rgbpk_reactive_apply(uint32_t now, struct led_rgb hi, uint8_t color_val,
                          uint32_t exclude_mask, struct led_rgb *px) {
    uint32_t t0[RGBPK_NUM_LEDS];
    uint16_t hue[RGBPK_NUM_LEDS];
    uint32_t mask, held, colored;
    struct ripple rip[MAX_RIPPLES];

    /* snapshot (and expire) under the lock; compute outside it */
    k_spinlock_key_t key = k_spin_lock(&lock);
    for (int i = 0; i < RGBPK_NUM_LEDS; i++) {
        uint32_t bit = 1UL << i;

        if (!(fade_mask & bit)) {
            continue;
        }
        if (held_mask & bit) {
            if (age_of(now, fade_t0[i]) >= HELD_MAX_MS) {
                held_mask &= ~bit;
                fade_t0[i] = now;
            }
        } else if (age_of(now, fade_t0[i]) >= FADE_MS) {
            fade_mask &= ~bit;
            color_mask &= ~bit;
        }
    }
    for (int i = 0; i < MAX_RIPPLES; i++) {
        if (ripples[i].used && age_of(now, ripples[i].t0) >= ripples[i].dur) {
            ripples[i].used = false;
        }
    }
    mask = fade_mask;
    held = held_mask;
    colored = color_mask;
    for (int i = 0; i < RGBPK_NUM_LEDS; i++) {
        t0[i] = fade_t0[i];
        hue[i] = fade_hue[i];
    }
    for (int i = 0; i < MAX_RIPPLES; i++) {
        rip[i] = ripples[i];
    }
    k_spin_unlock(&lock, key);

    uint32_t k[RGBPK_NUM_LEDS] = {0};

    for (int i = 0; i < RGBPK_NUM_LEDS; i++) {
        if (held & (1UL << i)) {
            k[i] = 255;
        } else if (mask & (1UL << i)) {
            uint32_t age = age_of(now, t0[i]);
            uint32_t lin = 255 * (FADE_MS - age) / FADE_MS;
            k[i] = lin * lin / 255; /* ease-out */
        }
    }

    for (int r = 0; r < MAX_RIPPLES; r++) {
        if (!rip[r].used) {
            continue;
        }
        uint32_t age = age_of(now, rip[r].t0);
        uint32_t radius = age / RIPPLE_MS_PER_UNIT;
        /* fade slowly: still 20% at the end so the far edge of the wave stays visible */
        uint32_t life = 255 - 200 * age / rip[r].dur;

        for (int i = 0; i < RGBPK_NUM_LEDS; i++) {
            int dx = (int)rgbpk_led_x[i] - (int)rgbpk_led_x[rip[r].led];
            int dy = (int)rgbpk_led_y[i] - (int)rgbpk_led_y[rip[r].led];
            uint32_t d = isqrt32((uint32_t)(dx * dx + dy * dy));
            uint32_t delta = d > radius ? d - radius : radius - d;

            if (delta < RIPPLE_HALF_W) {
                uint32_t ring = 255 * (RIPPLE_HALF_W - delta) / RIPPLE_HALF_W;
                uint32_t v = ring * life / 255;
                if (v > k[i]) {
                    k[i] = v;
                }
            }
        }
    }

    for (int i = 0; i < RGBPK_NUM_LEDS; i++) {
        if (k[i] && !(exclude_mask & (1UL << i))) {
            struct led_rgb c = (colored & (1UL << i)) ? rgbpk_hsv_to_rgb(hue[i], 100, color_val) : hi;

            blend(&px[i], c, k[i] > 255 ? 255 : k[i]);
        }
    }
}
