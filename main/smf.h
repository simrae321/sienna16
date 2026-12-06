/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * Standard MIDI Files for the loop recorder (looper.h): a loop written as a .mid file a DAW can open,
 * and a .mid file (Sienna's, or a DAW's) read back as a loop.
 *
 * Writing: format 0, 480 ticks to a beat (the loop's own), the tempo and time signature first, and the
 * track ending at the loop's end, so a DAW sees its length. The keys on channel 1; the drum hits on
 * channel 10, each with a note off a sixteenth later (the loop itself keeps none).
 * Reading: any format and ticks to a beat, all tracks together. Kept: notes (channel 10's note ons as
 * drum hits, every other channel's notes as the keys'), the sustain pedal, the mod wheel and pitch
 * bend. Left out: program changes and the other controllers. The loop's length is the track's end
 * (or its last event), in whole bars: 1, 2, 4 or 8 (a longer file: its first 8 bars). The tempo and
 * the beats to a bar come from the file, if it says. Plain C, testable on a PC.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stddef.h>
#include "looper.h"

bool smf_write(FILE *f, const loop_event_t *ev, int n, int bars, int beats, float bpm);

typedef struct {
    int bars, beats;                    /* the loop's, as read */
    float bpm;                          /* 0: the file doesn't say */
    bool cut;                           /* longer than 8 bars, or more events than a loop holds: cut short */
} smf_info_t;
/* Up to max events into out, in time order; returns how many, or -1 with the reason in msg. */
int smf_read(const uint8_t *buf, size_t len, loop_event_t *out, int max, smf_info_t *info, char *msg, int cap);
