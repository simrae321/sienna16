/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The arpeggiator (Amber 16's, step 8 there), between the keyboard and the parts, on the audio task.
 * Plain C, so it can be tested on a PC.
 *
 * The keyboard's messages come through arp_input(). With the arpeggiator off they go straight on.
 * With it on, the keys held make a chord, and it plays the chord's notes one at a time, in time: up,
 * down, up and down, at random, or in the order they were pressed, over 1-4 octaves, at a note value
 * and note length of its own. Its notes go on as if played: so they sound on the part the keyboard
 * plays, and the loop recorder records them.
 *   - Latch: let go of the keys and it keeps playing; the next chord replaces it.
 *   - The sustain pedal holds the chord the same way while it's down.
 *   - Its tempo is the loop's (the Loop page, or Tap). While the loop's transport runs, its steps fall
 *     on the transport's beats, so arpeggios, loops and steps line up.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "midi.h"

enum { ARP_OFF, ARP_UP, ARP_DOWN, ARP_UPDOWN, ARP_RANDOM, ARP_PLAYED, ARP_MODES };
enum { ARP_DIV_4, ARP_DIV_8, ARP_DIV_8T, ARP_DIV_16, ARP_DIV_16T, ARP_DIV_32, ARP_DIVS };
const char *arp_mode_name(int mode);
const char *arp_div_name(int div);
float arp_div_beats(int div);                           /* a step, in beats (a 1/4 note is 1) */

typedef struct {
    int mode;                                           /* ARP_* */
    int div;                                            /* ARP_DIV_* */
    int octaves;                                        /* 1..4 */
    int gate;                                           /* note length, 10..100 % of a step */
    bool latch;
} arp_params_t;

typedef void (*arp_emit_t)(const midi_msg_t *m);

void arp_init(float sample_rate);
void arp_set(const arp_params_t *p);                    /* before each block (only the audio task) */
/* A keyboard message: passed on through emit, or (on) taken into the chord */
void arp_input(const midi_msg_t *m, arp_emit_t emit);
/* After the block's messages: its steps for the block. tempo: beats a minute; running: the transport's
 * place at the block's start and end (from, to, in ticks of ppq a beat), else free. */
void arp_block(int frames, float tempo, bool running, double from, double to, int ppq, arp_emit_t emit);

/* for the screen (single words: safe to read from another task) */
int arp_note(void);                                     /* the note of the step sounding, -1 none */
int arp_step(void);                                     /* its place in the pattern, 1.. */
int arp_length(void);                                   /* the pattern's length, 0: not playing */
