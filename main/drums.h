/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The drums (step 32): five 808-style voices played from the KeyLab's pads.
 *
 *   kick        a sine that drops quickly in pitch, then a long fade
 *   snare       two tuned sines (180 and 330 Hz) and high-passed noise
 *   clap        band-passed noise: three quick bursts, then a short tail
 *   hi-hats     six square waves at the 808's own odd frequencies, through a band-pass and a
 *               high-pass. Closed and open share one voice, so a closed hat cuts an open one off.
 * Step 33 adds the rest of the 808:
 *   toms, conga a sine that drops a little in pitch; the toms with a touch of low noise
 *   rimshot     two tones (455 and 1667 Hz) clipped square, a few ms long, high-passed
 *   claves      a 2.5 kHz sine, very short
 *   cowbell     two square waves (540 and 800 Hz), band-passed, a sharp drop then a tail
 *   cymbal      the hats' six squares: a band-passed part that fades fast, a bright one that rings
 *   maracas     high-passed noise with a soft start
 *
 * Each voice plays once per hit (one of each at a time, as on an 808): note-offs are ignored.
 * Everything here runs on the audio task: synth_render() passes the messages in and mixes the drums
 * into its output, so no queue or lock is needed. (Amber 16's, as it was at its step 35, without its
 * metronome click: Sienna's loop recorder has its own.)
 *
 * The pads, as the KeyLab sends them (channel 10, the General MIDI drum notes):
 *   Bank A: 1 = 40 open hat   2 = 41 low tom   3 = 42 closed hat  4 = 43 mid tom
 *           5 = 36 kick       6 = 37 rimshot   7 = 38 snare       8 = 39 clap
 *   Bank B: 1 = 48 claves     2 = 49 cymbal    3 = 50 maracas     4 = 51 cowbell
 *           5 = 44 closed hat 6 = 45 high tom  7 = 46 open hat    8 = 47 conga
 * Where GM agrees, Bank B follows it; the 808's extras take the pads GM gives to other drums. The
 * GM notes for the extras (56 cowbell, 57 crash, 62-64 congas, 70 maracas, 75 claves) play them too.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DRUM_CHANNEL 9          /* MIDI channel 10, counted from 0 */

enum {
    DRUM_KICK, DRUM_SNARE, DRUM_CLAP, DRUM_HAT_CLOSED, DRUM_HAT_OPEN,
    DRUM_TOM_LO, DRUM_TOM_MID, DRUM_TOM_HI, DRUM_CONGA,               /* step 33: the rest of the kit */
    DRUM_RIM, DRUM_CLAVES, DRUM_COWBELL, DRUM_CYMBAL, DRUM_MARACAS,
    DRUM_COUNT
};

typedef struct {
    float level;                /* 0..1 */
    float tune;                 /* pitch, times: 1.0 as an 808 */
    float decay;                /* seconds to fade 60 dB */
    float tone;                 /* 0..1. Kick: how far the pitch drops. Snare: noise against tone.
                                   Clap and hats: brightness. */
} drum_params_t;

void drum_init(float sample_rate);

/* A message from the keyboard's main port. True if it was the drums' (a note or pressure on
 * channel 10), so it goes no further. "All sound off" (CC 120 or 123, any channel) also stops the
 * drums, but returns false so the synth sees it too. Audio task only. */
bool drum_midi(uint8_t status, uint8_t d1, uint8_t d2);

void drum_hit(int drum, uint8_t velocity);      /* audio task only */

/* Add n frames of drums (centred) to left[] and right[]. Audio task only. */
void drum_render_add(float *left, float *right, int n);
void drum_set_gain(float g);                    /* the master volume, 1.0 at its usual setting (step 32b) */

int drum_for_note(uint8_t note);                /* step 34: the drum a pad's note plays, -1 none */
const char *drum_name(int drum);                /* step 34: "Kick", "Closed hat" ... for the screen */
const char *drum_key(int drum);                 /* step 34: "kick", "hat_closed" ... for the backup file */
drum_params_t *drum_params(int drum);           /* read on each hit: a change is heard from the next one */
void drum_map_note(uint8_t note, int drum);     /* -1: the note plays nothing */
bool drum_active(void);                         /* anything sounding, for the screen */
