/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * Colour and motion: two effects on the whole mix, before the chorus, delay and reverb, beyond the
 * DX7. Plain C, so it can be tested on a PC; the audio task owns it.
 *
 *   Colour   Off, Drive (a warm soft clip, with a tone control after it) or Lo-fi (fewer bits and a
 *            lower sample rate, from a DX7's 12-bit grit down to a crunchy sampler).
 *   Motion   Off, Ensemble (a rich three-voice string-machine chorus), Phaser (six stages, with
 *            feedback), Flanger (a short swept delay with feedback), or Rotary (a rotating-speaker
 *            cabinet: a horn and a drum, each with its own speed, slow or fast, speeding up and
 *            slowing down as a real one does).
 *
 * Both off: nothing at all is done (the sound sample for sample as without). A change of type fades
 * the effect out and back in, so it never clicks.
 */
#pragma once
#include <stdbool.h>

enum { COL_OFF, COL_DRIVE, COL_LOFI, COL_TYPES };
enum { MOT_OFF, MOT_ENSEMBLE, MOT_PHASER, MOT_FLANGER, MOT_ROTARY, MOT_TYPES };

typedef struct {
    int colour;         /* COL_* */
    float amount;       /* 0..1: drive, or how lo-fi */
    float tone;         /* 0..1: dark .. bright */
    int motion;         /* MOT_* */
    float rate;         /* 0..1: the sweep's speed (the rotary: a little slower or faster) */
    float depth;        /* 0..1 */
    bool fast;          /* the rotary at its fast speed */
} mixfx_params_t;

bool mixfx_init(float sample_rate);
void mixfx_set(const mixfx_params_t *p);
bool mixfx_active(void);                    /* anything on, or still fading out */
void mixfx_process(float *left, float *right, int n);
