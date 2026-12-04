/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The Steps page (the step sequencer, steps.c) and the Steps button on the main page. */
#pragma once
#include "lvgl.h"

void steps_ui_load(void);                           /* the patterns as they were left (from NVS), at start-up */
lv_obj_t *steps_ui_button(lv_obj_t *parent, int x, int y, int w, int h);
void steps_ui_tick(void);                           /* from the screen's refresh: the button, the page, saving */
bool steps_ui_is_open(void);
