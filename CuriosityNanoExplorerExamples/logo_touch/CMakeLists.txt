# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.28.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(logo_touch)

target_sources(app PRIVATE src/main.c)

if(CONFIG_BOARD_SAMD21_CNANO)
  target_sources(app PRIVATE
    src/freetouch_backend.c
    src/freetouch/adafruit_ptc.c
  )
elseif(CONFIG_BOARD_SAME51_CNANO)
  set(QTOUCH_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/qtouch)
  set(QTOUCH_SOURCES
    ${QTOUCH_DIR}/qtouch_backend.c
    ${QTOUCH_DIR}/config/touch/touch.c
  )

  target_sources(app PRIVATE ${QTOUCH_SOURCES})

  # The generated QTouch sources include Harmony-style headers ("device.h",
  # "definitions.h"); keep that include path off the rest of the app.
  set_property(SOURCE ${QTOUCH_SOURCES} APPEND PROPERTY
    INCLUDE_DIRECTORIES ${QTOUCH_DIR}/config
  )

  target_link_libraries(app PRIVATE
    ${QTOUCH_DIR}/config/touch/lib/qtm_acq_same51_0x000f.X.a
    ${QTOUCH_DIR}/config/touch/lib/qtm_touch_key_cm4_0x0002.X.a
    ${QTOUCH_DIR}/config/touch/lib/qtm_freq_hop_auto_cm4_0x0004.X.a
  )
else()
  message(FATAL_ERROR "logo_touch supports only samd21_cnano and same51_cnano")
endif()
