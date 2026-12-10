if(CONFIG_ZMK_BEHAVIOR_RANDOM_JIGGLER)
  zephyr_library()
  zephyr_library_sources(src/behavior_random_jiggler.c)
endif()
