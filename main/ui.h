/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The 7" touchscreen (1024 x 600).
 *
 * Step 1, the skeleton: one page showing that everything is connected and working:
 *   - the keyboard (its name, or why it isn't being used), the DAC found and the microSD card
 *     (with how many .syx patch banks are on it, ready for step 3);
 *   - the keys held, the pitch bend and the sustain pedal;
 *   - the synth's volume and the speaker's;
 *   - the voices sounding, the sound queue, how busy the audio task is, and any late blocks.
 */
#pragma once
#include "midi.h"

void ui_start(void);                    /* build the screen (call with the display running) */
void ui_midi(const midi_msg_t *m);      /* a message from the keyboard (any task) */
