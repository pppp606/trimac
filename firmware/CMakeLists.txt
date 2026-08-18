# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(btrouter)

target_include_directories(app PRIVATE include)

target_sources(app PRIVATE
  src/main.c
  src/input_keyboard.c
  src/output_keyboard.c
  src/router.c
  src/keymap.c
  src/buttons.c
  src/host_slots.c
  src/leds.c
)
