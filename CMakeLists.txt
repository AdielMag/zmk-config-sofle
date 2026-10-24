# Per-key RGB engine (rgbpk). Passed to the build as a ZMK_EXTRA_MODULE by the user-config workflow.
if(CONFIG_RGBPK)
  zephyr_library()
  zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include) # ZMK app headers
  zephyr_library_include_directories(include)
  zephyr_library_sources(
    src/engine.c
    src/config.c
    src/effects.c
    src/reactive.c
    src/behavior_rgbpk.c
  )
  if(CONFIG_RGBPK_SPLIT_SYNC)
    zephyr_library_sources(src/split_sync.c)
  endif()
  if(CONFIG_RGBPK_HID)
    zephyr_library_sources(src/hid.c)
  endif()
endif()

# Right half: tell the left half it's charging (see src/batt_charging.c)
if(CONFIG_SOFLE_PERIPHERAL_CHARGING_FLAG)
  zephyr_library_named(sofle_batt_chg)
  zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include) # ZMK app headers
  zephyr_library_sources(src/batt_charging.c)
  zephyr_ld_options(-Wl,--wrap=bt_bas_set_battery_level)
endif()
