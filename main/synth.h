/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The synth, as the audio task sees it: 16 voices, each playing an FM sound (fm.c) or an analogue one
 * (analog.c), behind a queue for the keyboard.
 *
 *   synth_midi()          the keyboard's messages (from the USB task)
 *   synth_set_patch()     the sound to play (from the screen's task)
 *   synth_set_master()    the volume slider (any task)
 *   synth_render()        the audio task, one block at a time
 *
 * The keyboard's messages go through a queue with one task putting them in and synth_render()
 * taking them out, so neither needs a lock. They take effect at the next block (1.3 ms).
 *
 * Playing: velocity; pitch bend (±2 semitones); the mod wheel (CC 1: vibrato); the sustain pedal (CC 64);
 * the KeyLab's knobs 1-9 (CC 74, 71, 76, 77, 93, 18, 19, 16, 17): the macros and effects below; the volume (CC 7, or fader 9 on the KeyLab, which sends CC 85); all notes
 * off (CC 120 and 123). When all 16 voices are in use, a new note takes the voice that has been
 * releasing longest, or failing that the oldest. Program changes are left to the screen, which
 * chooses the patch.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "midi.h"

#define SYNTH_VOICES 16
#define SYNTH_MAX_BLOCK 64                      /* the most synth_render works out at once (the audio block) */

/* The parts, each with its own sound, sharing the 16 voices, the knobs' settings and the effects:
 * the keyboard (Keys), the loop recorder (Loop) and the step sequencer (Steps). While the loop counts
 * in or records, the keyboard plays the Loop part, so you hear what goes in. */
enum { SYNTH_KEYS, SYNTH_LOOP, SYNTH_STEPS, SYNTH_PARTS };

void synth_init(float sample_rate);
void synth_midi(const midi_msg_t *m);                   /* the USB task only */
/* A new patch (FM_VOICE_SIZE bytes, copied), for notes from now on; notes already sounding finish
 * with the old one. False if the last one hasn't been taken up yet: try again a little later. */
bool synth_set_patch(const uint8_t *voice);           /* the selected part's (below) */
bool synth_set_patch_part(int part, const uint8_t *voice);
/* The part synth_set_patch and synth_edit change: the one the screen is showing (Keys at start). */
void synth_select_part(int part);
int synth_selected_part(void);
int synth_live_part(void);                              /* the part the keyboard plays now: Loop while the loop
                                                           counts in or records, Steps while their Rec is on,
                                                           else the part selected on the screen */
/* Each part's filter (filter.h): parameter p (FP_TYPE .. FP_VEL) of part, 0..127 (the type 0..4). */
void synth_filter_set(int part, int p, int v);
int synth_filter_get(int part, int p);
unsigned synth_filter_changes(void);                    /* goes up with every change (for saving) */
/* One value of the selected part's patch changed (the editor): offset into the FM_VOICE_SIZE bytes. Notes
 * sounding take it up at once. False if the queue is full (it can't be, in practice). */
bool synth_edit(int offset, int value);
void synth_set_master(int v);                           /* 0..127; any task */
int synth_master(void);
void synth_render(float *left, float *right, int frames);   /* frames: a multiple of FM_BLOCK */
int synth_active_voices(void);                          /* sounding now, for the screen */
/* how busy the voices' helper keeps the other core (core 0): its share of each block's time,
 * smoothed, and the highest since the last call (0 on the PC, where there's no other core) */
void synth_core0_load(float *avg, float *peak);
/* The settings (step 5), each 0..127, the same for every patch: the macros and the effects. Set from
 * any task (the screen, or the KeyLab's knobs 1-9 through synth_midi); the audio task takes them up
 * at its next block. synth_settings_changed() goes up whenever one changes, so the screen can follow
 * the knobs and keep them. */
enum {
    SET_BRIGHT, SET_ATTACK, SET_RELEASE,            /* macros: 64 is "as the patch" */
    SET_CHORUS, SET_CHORUS_RATE,
    SET_DLY_LEVEL, SET_DLY_TIME, SET_DLY_FB,
    SET_REV_LEVEL, SET_REV_TIME, SET_REV_TONE,
    SET_CLICK_GUARD,                                /* 0: off; otherwise on */
    SET_WIDTH,                                      /* the stereo spread by key: 0 is mono (last, so older saved settings still load) */
    SET_VIBRATO,                                    /* the performance macros (knobs 4-8, step 9): added later, so last */
    SET_VIB_SPEED,
    SET_DECAY,
    SET_DETUNE,
    SET_VELOCITY,
    SET_LVL_KEYS, SET_LVL_LOOP, SET_LVL_STEPS,      /* the parts' levels (in part order): 100 is 0 dB */
    SET_REV_TYPE,                                   /* the reverb's type: FX_ROOM .. FX_SHIMMER (fx.h), not 0..127 */
    SET_DLY_SYNC,                                   /* on (not 0): the delay time is a note at the loop's tempo */
    SET_COL_TYPE, SET_COL_AMOUNT, SET_COL_TONE,     /* colour (mixfx.h): its type (COL_*, not 0..127), amount, tone */
    SET_MOT_TYPE, SET_MOT_RATE, SET_MOT_DEPTH,      /* motion: its type (MOT_*), rate, depth */
    SET_ROT_FAST,                                   /* the rotary fast (not 0) or slow */
    SET_ARP_MODE, SET_ARP_DIV,                      /* the arpeggiator (arp.h): ARP_*, ARP_DIV_* (not 0..127) */
    SET_ARP_OCT,                                    /* octaves, 1..4 */
    SET_ARP_GATE,                                   /* note length, 10..100 (%) */
    SET_ARP_LATCH,                                  /* on (not 0) or off */
    SET_LVL_DRUMS,                                  /* the drums' level (drums.h): 100 is 0 dB */
    SET_COUNT
};
void synth_set(int id, int v);
int synth_get(int id);
int synth_default(int id);
const char *synth_set_name(int id);
int synth_set_cc(int id);                       /* the KeyLab knob's CC, or 0 */
void synth_set_text(int id, char *buf, int cap);    /* what it means: "+6 dB", "430 ms" ... */
void synth_set_short(int id, char *buf, int cap);   /* the same, at most 9 characters: "patch", "4.8x slow" ... */
unsigned synth_settings_changed(void);
/* While the editor is open, the KeyLab's knobs are the editor's (it hands back any a page doesn't
 * use, through synth_set): the synth leaves knob CCs alone. */
void synth_knobs_elsewhere(bool yes);
int synth_set_for_cc(int cc);                   /* the setting a knob's CC sets, or -1 */

/* The limiter's lowest gain since last asked (1: not limiting), for the screen. The mix is held
 * one block (1.3 ms) for the limiter to look ahead. */
float synth_limiting(void);
