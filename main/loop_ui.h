/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The Loop page (the loop recorder and metronome, looper.c) and the Loop button on the main page. */
#pragma once
#include "lvgl.h"

void loop_ui_load(void);                            /* the settings as they were left (from NVS), at start-up */
lv_obj_t *loop_ui_button(lv_obj_t *parent, int x, int y, int w, int h);   /* shows the loop's state; opens the page */
void loop_ui_tick(void);                            /* from the screen's refresh: the button, the page, saving */
bool loop_ui_is_open(void);
void loop_ui_tap(uint32_t now_ms);                  /* a tap of the tempo (the page's Tap, the KeyLab's), at that time */
