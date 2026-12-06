/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The Performances page (perf.h): 32 slots; tap one, then Recall it, Save the set-up as it is now
 * into it, Rename it or Clear it. Opened from the Performances button on the main screen's sound panel.
 */
#pragma once
#include <stdbool.h>
#include "lvgl.h"
#include "perf.h"

void perf_ui_open(lv_event_t *e);
bool perf_ui_is_open(void);
const char *perf_ui_current(void);              /* the last performance recalled or saved ("" none) */

/* the main screen's side (ui.c): a part's sound as it is now, and choosing one by bank, place and name
 * (false if it can't be found); then everything shown again */
void ui_part_now(int part, perf_part_t *out);
bool ui_part_recall(int part, const perf_part_t *pp);
void ui_recalled(void);
