/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * Chord memory (after Amber 16's step 20): hold a chord and press Chord, and from then on each key
 * plays that chord, its lowest note on the key pressed. Up to CHORDMEM_MAX notes, kept as steps above
 * the lowest. The chord each key plays is the one there was when it went down, so learning a new one
 * (or switching it off) while keys are held never leaves a note sounding.
 *
 * It sits between the keyboard and the arpeggiator (synth.c): the arpeggiator, the loop recorder and
 * the parts all get the chord's notes. The step sequencer's Rec and Transpose see the key itself.
 * Plain C, so it can be tested on a PC.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "midi.h"

#define CHORDMEM_MAX 8

/* the screen's side: set (iv NULL keeps the chord learned, and only switches it on or off) and read */
void chordmem_set(const int8_t *iv, int n, bool on);
int chordmem_get(int8_t *iv, bool *on);                 /* the chord's size (0: none learned) */
/* learn the chord from the keys held (vel[k] != 0), lowest first: false if fewer than two */
bool chordmem_learn(const uint8_t vel[128]);
/* a name for the chord's shape: "maj", "m7", "sus4" ... or "" for one that isn't a common one */
const char *chordmem_name(const int8_t *iv, int n);

/* the audio task's side */
void chordmem_init(void);
typedef void (*chordmem_emit_t)(const midi_msg_t *m);
void chordmem_input(const midi_msg_t *m, chordmem_emit_t emit);   /* a key: its chord's notes out */
