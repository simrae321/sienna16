/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The step pattern sets' page (patset.h): 32 slots; tap one, then Load it (its 8 patterns in place of
 * the sequencer's), Save the 8 patterns as they are now into it, Rename it or Clear it. Opened from
 * Sets on the Steps page.
 */
#pragma once
#include <stdbool.h>
#include "lvgl.h"

void patset_ui_open(lv_event_t *e);
bool patset_ui_is_open(void);
const char *patset_ui_current(void);            /* the last set loaded or saved ("" none) */
