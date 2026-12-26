# SPDX-FileCopyrightText: 2026 S. Rae
# SPDX-License-Identifier: Apache-2.0
idf_component_register(
    SRCS "main.c" "board.c" "lv_mem_psram.c" "usb_core.c" "usb_midi.c" "kbmap.c" "synth.c" "fm.c" "patches.c" "syx.c" "bank.c" "fx.c" "looper.c" "smf.c" "loopfile.c" "steps.c" "filter.c" "analog.c" "analog_ui.c" "pluck.c" "pluck_ui.c" "soundfx.c" "perf.c" "perf_ui.c" "arp.c" "arp_ui.c" "chordmem.c" "drums.c" "mixfx.c" "sd.c" "audio_out.c" "ui.c" "ui_kit.c" "editor.c" "loop_ui.c" "steps_ui.c" "patset.c" "patset_ui.c" "filter_ui.c"
    INCLUDE_DIRS "."
)

# LVGL calls the PSRAM memory functions in lv_mem_psram.c, but it is linked after
# this component, so make sure the linker keeps them.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u lv_malloc_core")
