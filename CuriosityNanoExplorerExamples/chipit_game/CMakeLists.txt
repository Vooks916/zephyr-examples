# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

# Out-of-tree binding: <app>/dts/bindings/microchip,mcp4821.yaml (speaker example).
# Zephyr searches <DTS_ROOT>/dts/bindings; the application directory is a DTS
# root by default. Appending it explicitly is harmless (de-duplicated) and
# documents the dependency.
list(APPEND DTS_ROOT ${CMAKE_CURRENT_SOURCE_DIR})

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(chipit_game)

target_include_directories(app PRIVATE
	src
	src/hw
	src/inputs
	src/touch
	audio
)

target_sources(app PRIVATE
	src/main.c
	src/game.c
	src/ui.c
	src/ring.c
	src/audio.c
	src/dac_mcp4821.c
	src/hw/ioexp.c
	src/hw/vcnl4200.c
	src/hw/analog.c
	src/inputs/inputs.c
	src/inputs/detector.c
	src/inputs/input_chip.c
	src/inputs/input_cover.c
	src/inputs/input_touch.c
	src/inputs/input_twirl.c
	src/inputs/input_twist.c
	src/inputs/input_move.c
	src/inputs/input_warm.c
	src/inputs/input_say.c
)

# Logo touch button backend, per board (same split as the logo_touch example).
if(CONFIG_BOARD_SAMD21_CNANO)
  target_sources(app PRIVATE
    src/touch/freetouch_backend.c
    src/touch/freetouch/adafruit_ptc.c
  )
elseif(CONFIG_BOARD_SAME51_CNANO)
  set(QTOUCH_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/touch/qtouch)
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
  # Other boards build without the logo button; input_chip reports itself
  # unavailable at runtime via the stub backend.
  target_sources(app PRIVATE src/touch/touch_backend_stub.c)
  message(WARNING "chipit_game: no logo touch backend for this board; "
                  "the CHIP IT! (logo) input will be unavailable")
endif()
