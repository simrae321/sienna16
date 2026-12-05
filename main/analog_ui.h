/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The analogue editor: one page for an analogue sound (analog.h), opened by Edit when the part's
 * sound is analogue. The oscillators, the filter (with LFO 1), both envelopes, and how it's played
 * (poly, mono or legato; unison; glide; its level). Changes are heard at once; Compare plays it as it
 * was; Save puts it into a slot of sienna/User analogue.txt (bank.h). While it's open the KeyLab works
 * it as on Amber 16: knobs 1-9 the filter, mix, detune, LFO and glide; faders 1-8 the two envelopes.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "editor.h"                                 /* editor_hooks_t */

void anedit_open(uint8_t *voice, const editor_hooks_t *hooks);
bool anedit_is_open(void);
void anedit_tick(void);                             /* from the screen's refresh */
bool anedit_control(int cc, int value);             /* a knob or fader, while it's open */
