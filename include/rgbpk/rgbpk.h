/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <rgbpk/config.h>

#define RGBPK_HUE_MAX 360
#define RGBPK_SAT_MAX 100
#define RGBPK_VAL_MAX 100

enum rgbpk_effect {
    RGBPK_EFFECT_SOLID,
    RGBPK_EFFECT_BREATHE,
    RGBPK_EFFECT_SPECTRUM,
    RGBPK_EFFECT_SWIRL,
    RGBPK_EFFECT_WAVE,      /* colour band sweeping along x */
    RGBPK_EFFECT_RADIAL,    /* hue rings expanding from the centre */
    RGBPK_EFFECT_GRADIENT,  /* static hue gradient along x: hue .. hue+120 */
    RGBPK_EFFECT_STARLIGHT, /* random twinkles */
    RGBPK_EFFECT_NONE,      /* no base lighting; keys dark until typed */
    RGBPK_EFFECT_NUMBER,
};

enum rgbpk_react {
    RGBPK_REACT_OFF,
    RGBPK_REACT_FADE,
    RGBPK_REACT_RIPPLE,
    RGBPK_REACT_HELD,  /* lit while pressed, fades after release */
    RGBPK_REACT_COLOR, /* like FADE, a different hue per keystroke */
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

/* Config access (Phase 3 web app). The set_* calls validate (-EINVAL), update the live config and
 * redraw, but do NOT persist: call rgbpk_save() (writes within ~0 s) or let behaviors save lazily.
 * `layer` 0..RGBPK_NUM_LAYERS-1, `pos` 0..RGBPK_NUM_POS-1. */
int rgbpk_get_key(uint8_t layer, uint8_t pos, struct rgbpk_key_entry *out);
int rgbpk_set_key(uint8_t layer, uint8_t pos, const struct rgbpk_key_entry *e);
int rgbpk_get_layer(uint8_t layer, struct rgbpk_layer_cfg *out);
int rgbpk_set_layer(uint8_t layer, const struct rgbpk_layer_cfg *l);
int rgbpk_get_global(struct rgbpk_global *out);
int rgbpk_set_global(const struct rgbpk_global *g);
int rgbpk_get_fx(struct rgbpk_effect_cfg *out);
int rgbpk_set_fx(const struct rgbpk_effect_cfg *fx);
int rgbpk_save(void);
int rgbpk_restore_defaults(void); /* resets the live config to defaults and persists it */
