/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The strings editor: one page for a strings sound (pluck.h), opened by Edit when the part's sound is
 * strings. How the string is played (pluck, pick, hammer or bow; its brightness; where along it),
 * the string itself (decay, damping, release, the bow's attack), the second string and the body, and
 * the level. Changes are heard at once; Compare plays it as it was; Save puts it into a slot of
 * sienna/User strings.txt (bank.h). While it's open the KeyLab's knobs 1-9 and faders 1-2 work it.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "editor.h"                                 /* editor_hooks_t */

void pkedit_open(uint8_t *voice, const editor_hooks_t *hooks);
bool pkedit_is_open(void);
void pkedit_tick(void);                             /* from the screen's refresh */
bool pkedit_control(int cc, int value);             /* a knob or fader, while it's open */
