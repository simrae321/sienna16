/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The synth, as the audio task sees it: 16 FM voices (fm.c) behind a queue for the keyboard.
 *
 *   synth_midi()          the keyboard's messages (from the USB task)
 *   synth_set_patch()     the sound to play (from the screen's task)
 *   synth_set_master()    the volume slider (any task)
 *   synth_render()        the audio task, one block at a time
 *
 * The keyboard's messages go through a queue with one task putting them in and synth_render()
 * taking them out, so neither needs a lock. They take effect at the next block (1.3 ms).
 *
 * Playing: velocity; pitch bend (±2 semitones); the mod wheel (CC 1: vibrato); the sustain pedal (CC 64); the volume (CC 7, or fader 9 on the KeyLab, which sends CC 85); all notes
 * off (CC 120 and 123). When all 16 voices are in use, a new note takes the voice that has been
 * releasing longest, or failing that the oldest. Program changes are left to the screen, which
 * chooses the patch.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "midi.h"

#define SYNTH_VOICES 16

void synth_init(float sample_rate);
void synth_midi(const midi_msg_t *m);                   /* the USB task only */
/* A new patch (FM_VOICE_SIZE bytes, copied), for notes from now on; notes already sounding finish
 * with the old one. False if the last one hasn't been taken up yet: try again a little later. */
bool synth_set_patch(const uint8_t *voice);
void synth_set_master(int v);                           /* 0..127; any task */
int synth_master(void);
void synth_render(float *left, float *right, int frames);   /* frames: a multiple of FM_BLOCK */
int synth_active_voices(void);                          /* sounding now, for the screen */
/* The limiter's lowest gain since last asked (1: not limiting), for the screen. The mix is held
 * one block (1.3 ms) for the limiter to look ahead. */
float synth_limiting(void);
