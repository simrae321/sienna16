/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The Arp page: the arpeggiator's (arp.h) pattern, note value, octaves, note length and latch, the
 * tempo it follows (the loop's), and what it's playing. Its settings are the synth's (SET_ARP_*), kept
 * with the effects'. The main screen's Arp button opens it, lit while the arpeggiator is on.
 */
#pragma once
#include "lvgl.h"
#include <stdbool.h>

void arp_ui_button(lv_obj_t *parent, int x, int y, int w, int h);
void arp_ui_tick(void);                     /* from the screen's refresh */
bool arp_ui_is_open(void);
