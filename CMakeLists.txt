# SPDX-FileCopyrightText: 2026 S. Rae
# SPDX-License-Identifier: Apache-2.0
# Sienna 16: an FM synthesiser for the ESP32-P4 7" board (Waveshare ESP32-P4-WIFI6-Touch-LCD-7B).
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

add_compile_options(-Wno-format)
add_compile_options(-Wno-ignored-qualifiers)
add_compile_options(-Wno-attributes)
add_compile_options(-Wno-unused-function)
project(sienna16)
