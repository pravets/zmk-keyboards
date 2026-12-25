if(CONFIG_ZMK_PREDICT_1C)
  zephyr_library_named(zmk_predict_1c)
  zephyr_library_include_directories(include src)
  zephyr_library_sources(
    src/behavior_predict_accept.c
  )
endif()
