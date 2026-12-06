/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The step sequencer (from Amber 16's): 8 patterns of up to 32 steps (two bars), in 16th notes. Each step is a
 * note or a rest, and can be accented (played harder) or tied (held into the next step). Each pattern
 * keeps its own length, note length and swing.
 *
 * It runs on the loop recorder's clock (looper.c): the same tempo and the same Play/Stop, so steps and
 * loops always line up. While it's switched on, the pattern plays whenever the transport runs, from its
 * start. The keyboard comes through steps_input() first:
 *   - recording: each key pressed is written into the step at the cursor (or, while it plays, the
 *     nearest step), and the cursor moves on; the key sounds with the Steps part's sound;
 *   - transpose: while it plays, a key moves the pattern (C4 = as written) and isn't played itself.
 * Each pattern also has a drum part (from Amber 16's step 34): for each step, which of the kit's drums
 * (drums.h) play there and which of those are accented. It plays with the notes, at the same length and
 * swing, through steps_set_drum_out(). The pads record into it with Rec on (steps_drum_rec): while it
 * plays, into the nearest step; while stopped, into the cursor's step, which stays put so several drums
 * can go on one step.
 * Plain C, so it can be tested on a PC. The screen keeps the patterns in NVS.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "midi.h"
#include "looper.h"

#define STEPS_MAX      32          /* (16 until format 3: patterns kept before load into the first 16) */
#define STEPS_PATTERNS 8

enum { ST_ON = 1, ST_ACCENT = 2, ST_TIE = 4 };
typedef struct { uint8_t note, flags; } step_t;
typedef struct {
    uint8_t len;            /* 1..STEPS_MAX */
    uint8_t gate;           /* 10..100 % of a step */
    uint8_t swing;          /* 50..75 %: how much of each pair of steps the first gets */
    uint8_t spare;
    step_t s[STEPS_MAX];
    /* the drums: bit n = drums.h's drum n, for each step; and which of those are accented */
    uint16_t drums[STEPS_MAX];
    uint16_t drum_acc[STEPS_MAX];
} pattern_t;
#define STEPS_V2_MAX 16                                  /* the steps a pattern had before 32 */
#define STEPS_PATTERN_V1_SIZE (4 + 2 * STEPS_V2_MAX)    /* a pattern as kept before the drums: its header and 16 steps */
#define STEPS_PATTERN_V2_SIZE (4 + 6 * STEPS_V2_MAX)    /* ... and with the drums, before 32 steps */
void steps_from_v2(pattern_t *p, const uint8_t *v2, bool drums);   /* one of those, into a pattern (the rest empty) */
typedef void (*steps_drum_out_t)(int drum, uint8_t velocity);

/* the audio task */
void steps_init(void);
bool steps_input(const midi_msg_t *m);          /* the keyboard first: true = used up (not to be played) */
/* each block: the transport's position (in LOOP_PPQ ticks since it started) from and to, and whether it
 * runs; the steps due go out through emit */
void steps_block(double from, double to, bool running, looper_emit_t emit);
void steps_set_drum_out(steps_drum_out_t out);  /* where the drum parts play (drum_hit); none: silent */
void steps_drum_rec(int drum, uint8_t velocity);/* a pad hit: recorded if Rec is on */

/* the screen's side */
void steps_defaults(void);                      /* the starting patterns (two to try, six empty) */
pattern_t *steps_pattern(int i);                /* to read and edit; call steps_edited() after */
void steps_edited(int i);
void steps_select(int i);                       /* while playing: from the start of its next time round */
int steps_selected(void);
void steps_enable(bool on);                     /* play along whenever the transport runs */
bool steps_enabled(void);
int steps_pos(void);                            /* the step playing, -1 when not */
void steps_record(bool on);
bool steps_recording(void);
int steps_cursor(void);
void steps_set_cursor(int i);
void steps_transpose_mode(bool on);
bool steps_transposing(void);
int steps_transpose(void);                      /* semitones */
uint32_t steps_dirty(void);                     /* patterns changed since steps_clean(): a bit each */
void steps_clean(uint32_t bits);
unsigned steps_changes(void);                   /* goes up on any change, for redrawing */
unsigned steps_pad_hits(int *drum);             /* pad hits so far, and the last one's drum */
bool steps_default_notes(int i, const pattern_t *p);   /* pattern i's notes as they start (for NVS from before the drums) */
