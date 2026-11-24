/* SPDX-License-Identifier: MIT */

#define DT_DRV_COMPAT zmk_behavior_rgbpk

#include <errno.h>

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zephyr/logging/log.h>

#include <dt-bindings/zmk/rgb.h>
#include <dt-bindings/zmk/rgbpk.h>
#include <zmk/keymap.h>

#include <rgbpk/rgbpk.h>
#include "internal.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)

#define RGBPK_PARAM(_name, _val)                                                                   \
    {                                                                                              \
        .display_name = _name,                                                                     \
        .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE,                                               \
        .value = _val,                                                                             \
    }

static const struct behavior_parameter_value_metadata no_arg_values[] = {
    RGBPK_PARAM("Toggle On/Off", RGB_TOG_CMD),
    RGBPK_PARAM("Turn On", RGB_ON_CMD),
    RGBPK_PARAM("Turn OFF", RGB_OFF_CMD),
    RGBPK_PARAM("Hue Up", RGB_HUI_CMD),
    RGBPK_PARAM("Hue Down", RGB_HUD_CMD),
    RGBPK_PARAM("Saturation Up", RGB_SAI_CMD),
    RGBPK_PARAM("Saturation Down", RGB_SAD_CMD),
    RGBPK_PARAM("Brightness Up", RGB_BRI_CMD),
    RGBPK_PARAM("Brightness Down", RGB_BRD_CMD),
    RGBPK_PARAM("Speed Up", RGB_SPI_CMD),
    RGBPK_PARAM("Speed Down", RGB_SPD_CMD),
    RGBPK_PARAM("Next Effect", RGB_EFF_CMD),
    RGBPK_PARAM("Previous Effect", RGB_EFR_CMD),
    RGBPK_PARAM("LED Walk Test", RGBPK_WALK_CMD),
    RGBPK_PARAM("Keypress Effect", RGBPK_REACT_CMD),
};

static const struct behavior_parameter_metadata_set no_args_set = {
    .param1_values = no_arg_values,
    .param1_values_len = ARRAY_SIZE(no_arg_values),
};

static const struct behavior_parameter_metadata_set sets[] = {
    no_args_set,
};

static const struct behavior_parameter_metadata metadata = {
    .sets_len = ARRAY_SIZE(sets),
    .sets = sets,
};

#endif // IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)

static int on_keymap_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
#if IS_ENABLED(CONFIG_RGBPK_SPLIT_SYNC)
    if (RGBPK_SYNC_IS(binding->param1)) {
        return rgbpk_split_rx(binding->param1, binding->param2, (uint8_t)event.position);
    }
#endif
    switch (binding->param1) {
    case RGB_TOG_CMD:
        return rgbpk_toggle();
    case RGB_ON_CMD:
        return rgbpk_on();
    case RGB_OFF_CMD:
        return rgbpk_off();
    case RGB_HUI_CMD:
        return rgbpk_change_hue(1);
    case RGB_HUD_CMD:
        return rgbpk_change_hue(-1);
    case RGB_SAI_CMD:
        return rgbpk_change_sat(1);
    case RGB_SAD_CMD:
        return rgbpk_change_sat(-1);
    case RGB_BRI_CMD:
        return rgbpk_change_brt(1);
    case RGB_BRD_CMD:
        return rgbpk_change_brt(-1);
    case RGB_SPI_CMD:
        return rgbpk_change_spd(1);
    case RGB_SPD_CMD:
        return rgbpk_change_spd(-1);
    case RGB_EFS_CMD:
        return rgbpk_select_effect(binding->param2);
    case RGB_EFF_CMD:
        return rgbpk_cycle_effect(1);
    case RGB_EFR_CMD:
        return rgbpk_cycle_effect(-1);
    case RGB_COLOR_HSB_CMD:
        return rgbpk_set_hsb((binding->param2 >> 16) & 0xFFFF, (binding->param2 >> 8) & 0xFF,
                             binding->param2 & 0xFF);
    case RGBPK_WALK_CMD:
        return rgbpk_walk();
    case RGBPK_REACT_CMD:
        return rgbpk_cycle_react();
    }

    return -ENOTSUP;
}

static int on_keymap_binding_released(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_rgbpk_driver_api = {
    .binding_pressed = on_keymap_binding_pressed,
    .binding_released = on_keymap_binding_released,
    .locality = BEHAVIOR_LOCALITY_GLOBAL,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .parameter_metadata = &metadata,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &behavior_rgbpk_driver_api);

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
