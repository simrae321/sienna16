/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The filter: one for each voice, after its operators, beyond the DX7. Each part (Keys, Loop, Steps)
 * has its own settings; each note has its own filter and its own envelope, as on an analogue
 * polysynth. Plain C, so it can be tested on a PC.
 *
 *   Types   Off (the default: the sound as the DX7 makes it, and no work at all), low-pass 24 dB,
 *           low-pass 12 dB, band-pass and high-pass. A state-variable filter (Zavalishin's
 *           "topology-preserving" form), two of them in turn for the 24 dB low-pass.
 *   Cutoff  20 Hz to 20 kHz; Resonance up to the edge of ringing.
 *   The envelope (attack, decay, sustain, release) moves the cutoff by up to 6 octaves either way
 *   (Envelope: the centre is none); Key tracking moves it with the note (C4 none, 100% an octave an
 *   octave); Velocity is how much playing harder opens the envelope.
 *
 * All the settings are 0..127. The cutoff is worked out every 32 samples and glides across them.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>

enum { FILT_OFF, FILT_LP24, FILT_LP12, FILT_BP, FILT_HP, FILT_TYPES };
enum {
    FP_TYPE,                    /* FILT_OFF .. FILT_HP (not 0..127) */
    FP_CUTOFF, FP_RESO, FP_ENV, FP_ATTACK, FP_DECAY, FP_SUSTAIN, FP_RELEASE, FP_KEY, FP_VEL,
    FP_COUNT
};
extern const uint8_t FILT_DEFAULTS[FP_COUNT];

/* One voice's filter: its state, and its envelope */
typedef struct {
    float s1[2], s2[2];         /* the two filters' states */
    float g;                    /* the cutoff's coefficient at the end of the last block */
    float env;                  /* 0..1 */
    uint8_t stage;              /* 0 attack, 1 decay/sustain, 2 release, 3 done */
    uint8_t note, vel;
    bool fresh;                 /* no block worked out yet (no glide in from an old cutoff) */
} filt_voice_t;

void filter_init(float sample_rate);
void filter_note_on(filt_voice_t *f, int note, int vel, bool restart);   /* restart: the same voice again (keeps its state) */
void filter_note_off(filt_voice_t *f);
/* n samples of a voice through its filter, in place, with its part's settings p (FP_COUNT values) */
void filter_run(filt_voice_t *f, const uint8_t *p, float *x, int n);

/* for the screen */
void filter_text(int param, int value, char *buf, int cap);
float filter_cutoff_hz(int value);
