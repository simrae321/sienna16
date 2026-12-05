/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The effects (step 5), after the voices: chorus, then delay, then reverb. Mono in, stereo out.
 * Plain C, so it can be tested on a PC; the audio task owns it. From Amber 16, unchanged but for
 * having one strip (Amber 16 has one for each of its two parts).
 *
 *   Chorus  a Juno-style ensemble: one short delay line (about 1.5 to 5.5 ms) read by two taps
 *           swept in opposite directions by a triangle LFO, one tap for each side, slightly darkened.
 *   Delay   ping-pong echoes (left, right, left...) up to 1.5 s, darkened a little on each repeat.
 *           Changing the time glides, like a tape echo.
 *   Reverb  Dattorro's plate (J. Dattorro, "Effect Design, Part 1", JAES 1997): four input diffusers,
 *           then a figure-of-eight "tank" with a slowly moving allpass in each half. Four types (below).
 *
 * Delay and reverb are sends: turning one down lets what's already in it ring out, as on a mixer,
 * so changing patches never chops off a tail. All changes are smoothed.
 *
 * The code can run more than one strip (a chorus and a delay each, one reverb between them), as
 * Amber 16 does for its parts; Sienna 16 has one.
 */
#pragma once
#include <stdbool.h>

typedef struct {
    float chorus;           /* 0..1 (0 = off) */
    float chorus_hz;        /* its sweep */
    float delay_s;          /* 0.02..1.5 */
    float delay_fb;         /* 0..0.9: how much of each echo comes back */
    float delay_send;       /* 0..1 */
    float rev_time_s;       /* time to die away by 60 dB */
    float rev_tone_hz;      /* the damping in the tank: lower is darker */
    float rev_send;         /* 0..1 */
    int rev_type;           /* FX_ROOM, FX_PLATE, FX_HALL or FX_SHIMMER */
} fx_params_t;

/* The reverb's types, all from the one plate (Dattorro's tank):
 *   Room     the tank at half size: short, close, early reflections close together
 *   Plate    the plate as it always was: dense and bright from the start
 *   Hall     the tank with 30 ms before it starts, gentler diffusion and a slower, deeper movement:
 *            a softer, wider, more distant sound
 *   Shimmer  the plate, with its sound pitched up an octave and fed back in, so it rises as it rings */
enum { FX_ROOM, FX_PLATE, FX_HALL, FX_SHIMMER, FX_REV_TYPES };

#define FX_DELAY_MAX_S 1.5f
#define FX_STRIPS 1         /* one chorus and delay (Amber 16 has two) */
#define FX_MAX_BLOCK 32         /* the engine's block (FM_BLOCK) */

/* One part's sound going in: in (mono), in_l, in_r (panned, step 22, or NULL: in on both sides),
 * dsend, rsend (what goes to its delay and the reverb, already scaled by its sends, step 17). */
typedef struct { const float *in, *in_l, *in_r, *dsend, *rsend; } fx_in_t;

/* Allocates the delay lines (the long echoes in PSRAM). False if there wasn't room: then fx_process
 * just passes the dry sound. If there's room for Part A's strip but not Part B's, Part B shares A's. */
bool fx_init(float sample_rate);
/* A part's chorus and delay. rev_send sends its echoes on to the reverb; delay_send is unused (the
 * sends come with the sound). The reverb's time and tone are taken from strip 0 (Part A) only. */
void fx_set(int strip, const fx_params_t *p);
bool fx_own(int strip);             /* that part has its own chorus and delay */
void fx_process(const fx_in_t *in, int parts, float *left, float *right, int frames);
const char *fx_memory(void);        /* where the lines went, for the log */
