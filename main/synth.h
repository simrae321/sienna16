/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The synth, as the audio task sees it.
 *
 * Step 1 (the skeleton): a stand-in engine of 16 sine voices, just enough to show that the
 * keyboard, the audio task and the DACs all work. The FM engine takes its place in step 2, behind
 * the same functions.
 *
 *   synth_midi()          the keyboard's messages (from the USB task)
 *   synth_set_master()    the screen's volume slider (from the screen's task)
 *   synth_render()        the audio task, one block at a time
 *
 * The keyboard's messages go through a queue with one task putting them in and synth_render()
 * taking them out, so neither needs a lock. They take effect at the next block (1.3 ms).
 *
 * Playing: 16 voices; velocity; pitch bend (±2 semitones); the sustain pedal (CC 64); the volume
 * (CC 7, or fader 9 on the KeyLab, which sends CC 85); all notes off (CC 120 and 123).
 * When all 16 are in use, a new note takes the voice that has been releasing longest, or failing
 * that the oldest.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "midi.h"

#define SYNTH_VOICES 16

void synth_init(float sample_rate);
void synth_midi(const midi_msg_t *m);                   /* the USB task only */
void synth_set_master(int v);                           /* 0..127; any task */
int synth_master(void);
void synth_render(float *left, float *right, int frames);   /* the audio task only */
int synth_active_voices(void);                          /* sounding now, for the screen */
