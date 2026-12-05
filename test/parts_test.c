/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the parts (Keys, Loop, Steps): each plays its own sound. A part is made silent by
 * turning its sine (INIT VOICE) off, so what sounds shows which part played:
 *   cc -O2 -I../main parts_test.c ../main/synth.c ../main/fm.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c -lm -o parts_test && ./parts_test */
#include "synth.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "fm.h"
#include "looper.h"
#include "steps.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void msg(uint8_t st, uint8_t a, uint8_t b) { midi_msg_t m = { 0, st, a, b }; synth_midi(&m); }
static void on(int n, int v) { msg(0x90, (uint8_t)n, (uint8_t)v); }
static void off(int n) { msg(0x80, (uint8_t)n, 0); }

static float L[64], R[64];
static float run(int blocks)                    /* the loudest sample, either side */
{
    float pk = 0;
    for (int b = 0; b < blocks; b++) {
        synth_render(L, R, 64);
        for (int i = 0; i < 64; i++) {
            if (fabsf(L[i]) > pk) pk = fabsf(L[i]);
            if (fabsf(R[i]) > pk) pk = fabsf(R[i]);
        }
    }
    return pk;
}

static uint8_t s_loud[FM_VOICE_SIZE], s_quiet[FM_VOICE_SIZE];
static void sounds(int keys, int loop, int steps)    /* 1: the sine, 0: silent */
{
    synth_set_patch_part(SYNTH_KEYS, keys ? s_loud : s_quiet);
    synth_set_patch_part(SYNTH_LOOP, loop ? s_loud : s_quiet);
    synth_set_patch_part(SYNTH_STEPS, steps ? s_loud : s_quiet);
    run(1);
}

int main(void)
{
    synth_init(48000);
    fm_init_voice(s_loud);
    fm_init_voice(s_quiet);
    s_quiet[fm_op_offset(1, FM_OP_OL)] = 0;
    synth_set(SET_CHORUS, 0); synth_set(SET_DLY_LEVEL, 0); synth_set(SET_REV_LEVEL, 0);
    looper_set_metronome(false);
    looper_set_tempo(120);
    looper_set_bars(1);
    steps_enable(false);
    run(10);

    /* the keyboard: the Keys part */
    sounds(1, 0, 0);
    on(60, 100); CHECK(run(40) > 0.01f); off(60); run(400);
    sounds(0, 1, 1);
    on(60, 100); CHECK(run(40) < 1e-4f); off(60); run(400);
    CHECK(synth_live_part() == SYNTH_KEYS);

    /* while the loop counts in and records: the Loop part */
    looper_record(); run(2);
    CHECK(synth_live_part() == SYNTH_LOOP);
    sounds(0, 1, 0);
    on(64, 100); CHECK(run(40) > 0.01f); off(64); run(200);
    while (looper_capturing()) {                /* through the count-in, a note in the recording ... */
        loop_status_t st; looper_status(&st);
        static bool played;
        if (st.state == LOOP_RECORDING && !played) { on(67, 100); run(100); off(67); played = true; }
        run(1);
    }
    CHECK(synth_live_part() == SYNTH_KEYS);     /* ... and back to Keys when it plays */

    /* the loop plays back on its part: silent with Loop quiet, heard with Loop loud */
    sounds(1, 0, 0);
    run(1500);                                  /* (a note already sounding finishes on the old sound) */
    CHECK(run(1500) < 1e-4f);                   /* (a bar at 120: 1500 blocks of 64) */
    sounds(0, 1, 0);
    CHECK(run(1500) > 0.01f);
    looper_play_stop(); run(800);
    looper_clear(); run(2);

    /* the steps play on theirs (their drums at the Drums level: off for this, then heard on their own) */
    steps_enable(true);
    sounds(1, 1, 0);
    synth_set(SET_LVL_DRUMS, 0);
    looper_play_stop(); run(2);
    CHECK(run(1500) < 1e-4f);
    synth_set(SET_LVL_DRUMS, 100); run(2);
    CHECK(run(1500) > 0.01f);                   /* (pattern 1's beat, with its notes silent) */
    synth_set(SET_LVL_DRUMS, 0); run(400);      /* (the last hits ring on) */
    sounds(0, 0, 1);
    CHECK(run(1500) > 0.01f);
    synth_set(SET_LVL_DRUMS, 100);
    looper_play_stop(); run(800);

    /* recording steps: the keyboard plays the Steps part (stopped or playing), and Keys again after */
    steps_enable(false);
    const pattern_t kept = *steps_pattern(steps_selected());
    sounds(0, 0, 1);
    steps_record(true); run(1);
    CHECK(synth_live_part() == SYNTH_STEPS);
    on(62, 100); CHECK(run(40) > 0.01f); off(62); run(400);
    sounds(1, 1, 0);
    on(62, 100); CHECK(run(40) < 1e-4f); off(62); run(400);
    on(65, 100); run(5);                        /* held as Rec goes off: it ends on Steps, and the next key plays Keys */
    steps_record(false); run(1);
    CHECK(synth_live_part() == SYNTH_KEYS);
    off(65); run(400);
    sounds(0, 0, 1);
    CHECK(run(40) < 1e-4f);
    on(60, 100); CHECK(run(40) < 1e-4f); off(60); run(400);
    steps_record(true); run(1);                 /* the loop recording comes first */
    looper_record(); run(2);
    CHECK(synth_live_part() == SYNTH_LOOP);
    looper_record(); run(2);                    /* (counting in: Record again stops it) */
    CHECK(synth_live_part() == SYNTH_STEPS);
    steps_record(false); run(1);
    *steps_pattern(steps_selected()) = kept;    /* (what Rec put in: out again) */
    steps_set_cursor(0);

    /* a key held across a change of part goes off on the part it started on */
    sounds(1, 1, 1);
    steps_enable(false);
    on(72, 100); run(20);
    looper_record(); run(5);                    /* (now the keys play Loop) */
    off(72); run(5);
    CHECK(synth_active_voices() <= 1);
    looper_record(); run(5);                    /* (cancel the count-in) */
    run(2000);
    CHECK(synth_active_voices() == 0);

    /* the parts' levels: Keys at 50 is a quarter as loud (-12 dB); Loop's level leaves Keys alone */
    sounds(1, 1, 1);
    on(60, 100); run(40); const float full = run(40); off(60); run(400);
    synth_set(SET_LVL_KEYS, 50); run(2);
    on(60, 100); run(40); const float quarter = run(40); off(60); run(400);
    CHECK(fabsf(quarter / full - 0.25f) < 0.02f);
    synth_set(SET_LVL_KEYS, 100); synth_set(SET_LVL_LOOP, 0); run(2);
    on(60, 100); run(40); CHECK(fabsf(run(40) / full - 1.0f) < 0.02f); off(60); run(400);
    synth_set(SET_LVL_KEYS, 0); run(2);
    on(60, 100); CHECK(run(80) < 1e-4f); off(60); run(400);
    synth_set(SET_LVL_KEYS, 100); synth_set(SET_LVL_LOOP, 100);

    printf(fails ? "%d failed\n" : "all passed\n", fails);
    return fails != 0;
}
