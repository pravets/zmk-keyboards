if(CONFIG_ZMK_PREDICT_1C)
  zephyr_library_named(zmk_predict_1c)
  zephyr_library_include_directories(include src src/gen ${CMAKE_SOURCE_DIR}/include)
  zephyr_library_sources(
    src/model.c
    src/gen/assets_1c.c
    src/predict.c
    src/words.c
    src/complete.c
    src/session.c
    src/adapter.c
    src/accept.c
    src/behavior_predict_accept.c
  )
endif()
