/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The Filter page: each part's filter (filter.h), its type, cutoff, resonance and envelope, with a
 * picture of its response and of its envelope. While it's open the KeyLab's knobs work it. */
#pragma once
#include "lvgl.h"
#include <stdbool.h>

void filter_ui_load(void);                                          /* the settings kept from last time */
void filter_ui_button(lv_obj_t *parent, int x, int y, int w, int h); /* the main page's Filter button */
void filter_ui_tick(void);                                          /* from the screen's refresh */
bool filter_ui_is_open(void);
bool filter_ui_control(int cc, int value);                          /* a knob, while the page is open */
