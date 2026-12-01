/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The 7" board (Waveshare ESP32-P4-WIFI6-Touch-LCD-7B): its screen, through Waveshare's BSP. */
#pragma once
#include <stdbool.h>
#include "lvgl.h"

lv_display_t *board_display_start(void);    /* LVGL, the screen and touch; NULL if it failed */
bool ui_lock(int timeout_ms);               /* LVGL may only be used with this held; -1: wait */
void ui_unlock(void);
void board_brightness(int percent);
