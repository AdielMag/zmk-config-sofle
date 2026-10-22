/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define RGBPK_HUE_MAX 360
#define RGBPK_SAT_MAX 100
#define RGBPK_VAL_MAX 100

enum rgbpk_effect {
    RGBPK_EFFECT_SOLID,
    RGBPK_EFFECT_BREATHE,
    RGBPK_EFFECT_SPECTRUM,
    RGBPK_EFFECT_SWIRL,
    RGBPK_EFFECT_NUMBER,
};

enum rgbpk_react {
    RGBPK_REACT_OFF,
    RGBPK_REACT_FADE,
    RGBPK_REACT_RIPPLE,
    RGBPK_REACT_NUMBER,
};

/* All return 0 or a negative errno (-ENODEV if the LED strip is not ready). */
int rgbpk_get_on(bool *on);
int rgbpk_on(void);
int rgbpk_off(void);
int rgbpk_toggle(void);
int rgbpk_change_hue(int direction);
int rgbpk_change_sat(int direction);
int rgbpk_change_brt(int direction);
int rgbpk_change_spd(int direction);
int rgbpk_select_effect(int effect);
int rgbpk_cycle_effect(int direction);
int rgbpk_set_hsb(uint16_t h, uint8_t s, uint8_t v);
int rgbpk_walk(void);
int rgbpk_cycle_react(void);
