/* SPDX-License-Identifier: MIT */
/* Extra &rgbpk params. Values must not collide with RGB_*_CMD (0..14) in dt-bindings/zmk/rgb.h. */

#define RGBPK_WALK_CMD 32  /* LED walk test */
#define RGBPK_REACT_CMD 33 /* cycle keypress effect: OFF -> FADE -> RIPPLE -> HELD -> COLOR -> OFF */

#define RGBPK_WALK RGBPK_WALK_CMD 0
#define RGBPK_REACT RGBPK_REACT_CMD 0
