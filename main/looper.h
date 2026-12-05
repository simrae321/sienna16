/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The loop recorder and metronome. What you play (notes, the sustain pedal, the pitch bend and the
 * mod wheel) is recorded against a tempo, a loop of 1 to 8 bars, which then plays back round and
 * round; more can be recorded on top (overdubbing), and the last layer taken off again (undo).
 *
 * Record: from stop, one bar of count-in, then recording. The first time round makes the loop; after
 * that it plays. Pressed while playing, it records on top until it's pressed again.
 * Play/Stop: starts (at bar 1, with or without a loop: with the metronome on it's a click track) or
 * stops everything.
 *
 * It runs in the audio task: synth_render() gives it the keyboard's messages (looper_input) and asks
 * it for what's due in each block (looper_block), and adds its click to the output (looper_click).
 * The screen's task sends commands and settings; they're taken up at the next block. Times are kept
 * in ticks of LOOP_PPQ to a beat, so changing the tempo keeps the loop as played.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "midi.h"

#define LOOP_PPQ 480                    /* ticks to a beat (a quarter note) */
#define LOOP_DRUM_CHANNEL 9             /* drum hits (drums.h's channel 10): recorded as they come, played back as they went */
#define LOOP_EVENTS 4096                /* notes on and off, pedal, bend and wheel moves */

typedef enum { LOOP_STOPPED, LOOP_COUNT_IN, LOOP_RECORDING, LOOP_PLAYING, LOOP_OVERDUB } loop_state_t;

typedef struct {
    uint32_t tick;                      /* from the start of the loop */
    uint8_t pass;                       /* which recording it came from (1, 2 ...), for undo */
    uint8_t status, d1, d2;             /* the MIDI message (channel 1; a drum hit on channel 10) */
} loop_event_t;

typedef struct {
    loop_state_t state;
    uint32_t tick, length;              /* where it is, and the loop's length, in ticks */
    int bar, beat;                      /* 1-based; in the count-in, beat counts the bar down */
    int events, passes;
    unsigned version;                   /* goes up whenever the recording changes */
} loop_status_t;

/* the audio task */
void looper_init(float sample_rate);
void looper_input(const midi_msg_t *m);                 /* the keyboard, as it's played */
typedef void (*looper_emit_t)(const midi_msg_t *m);
void looper_block(int frames, looper_emit_t emit);      /* what's due in this block, through emit */
void looper_click(float *left, float *right, int frames);   /* the metronome, added to the output */
/* The transport, for the step sequencer: where it was at the start and end of the last block, in ticks
 * since it started (not wrapping round the loop); false while stopped or counting in. */
bool looper_transport(double *from, double *to);

/* any task: the transport */
void looper_record(void);                               /* the Record button */
void looper_play_stop(void);                            /* the Play/Stop button */
void looper_undo(void);                                 /* take off the last recording */
void looper_clear(void);                                /* the whole loop */

/* any task: the settings */
void looper_set_tempo(float bpm);                       /* 40..240 */
float looper_tempo(void);
void looper_set_bars(int bars);                         /* 1, 2, 4 or 8 */
int looper_bars(void);
void looper_set_beats(int beats);                       /* to a bar, 2..7 */
int looper_beats(void);
void looper_set_quantise(int q);                        /* 0 off, 1 eighths, 2 sixteenths */
int looper_quantise(void);
void looper_set_metronome(bool on);                     /* the click while it runs (the count-in always clicks) */
bool looper_metronome(void);
bool looper_capturing(void);                    /* the audio task: counting in or recording (the keys play the Loop part) */
void looper_set_click_level(int v);                     /* 0..127 */
int looper_click_level(void);

void looper_status(loop_status_t *out);
/* A copy of the recording, for the screen: up to max events; returns how many. */
int looper_copy(loop_event_t *out, int max);
/* A recording to put in place of the loop's (a file read back), in time order (offs before ons at the
 * same tick), each tick inside the loop's length: the audio task takes it at its next block, stopping
 * the loop. ev must stay as it is until looper_loading() is false. Set the bars, beats and tempo first. */
void looper_load(const loop_event_t *ev, int n);
bool looper_loading(void);
