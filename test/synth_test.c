/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the synth's queue, voices, pedal, bend and volume, playing INIT VOICE (a sine):
 *   cc -O2 -I../main synth_test.c ../main/synth.c ../main/fm.c -lm -o synth_test && ./synth_test */
#include "synth.h"
#include <stdio.h>
#include <math.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void msg(uint8_t cable, uint8_t st, uint8_t a, uint8_t b) { midi_msg_t m = { cable, st, a, b }; synth_midi(&m); }
static void on(int n, int v) { msg(0, 0x90, (uint8_t)n, (uint8_t)v); }
static void off(int n) { msg(0, 0x80, (uint8_t)n, 0); }

static float L[64], R[64];
static float run(int blocks)                    /* the loudest sample */
{
    float pk = 0;
    for (int b = 0; b < blocks; b++) {
        synth_render(L, R, 64);
        for (int i = 0; i < 64; i++) {
            if (!isfinite(L[i]) || L[i] != R[i]) { printf("FAIL: a bad sample\n"); fails++; return -1; }
            if (fabsf(L[i]) > pk) pk = fabsf(L[i]);
        }
    }
    return pk;
}
static double freq(int blocks)                  /* by counting upward zero crossings */
{
    int z = 0;
    float prev = 0;
    for (int b = 0; b < blocks; b++) {
        synth_render(L, R, 64);
        for (int i = 0; i < 64; i++) { if (prev < 0 && L[i] >= 0) z++; prev = L[i]; }
    }
    return z * 750.0 / blocks;                  /* 750 blocks a second */
}

int main(void)
{
    synth_init(48000);
    CHECK(run(10) == 0);
    CHECK(synth_active_voices() == 0);

    /* one note: A4 at 440 Hz */
    on(69, 100);
    run(10);
    CHECK(synth_active_voices() == 1);
    double f = freq(750);
    printf("A4: %.1f Hz\n", f);
    CHECK(fabs(f - 440) < 1.5);

    /* pitch bend: full up is two semitones */
    msg(0, 0xE0, 127, 127);
    run(2);
    f = freq(750);
    printf("A4 bent up: %.1f Hz (B4 is 493.9)\n", f);
    CHECK(fabs(f - 493.9) < 2);
    msg(0, 0xE0, 0, 64);
    run(2);

    /* let go: silent within a second, and the voice free */
    off(69);
    run(750);
    CHECK(run(10) == 0);
    CHECK(synth_active_voices() == 0);

    /* the KeyLab's DAW port (cable 1) doesn't play */
    msg(1, 0x90, 60, 100);
    run(10);
    CHECK(synth_active_voices() == 0);

    /* 16 voices, then a 17th takes the oldest; all 16 at full velocity stay inside full scale */
    for (int n = 0; n < 16; n++) on(48 + n, 127);
    float pk = run(100);
    printf("16 notes at full velocity: peak %.3f\n", pk);
    CHECK(synth_active_voices() == 16);
    CHECK(pk <= 1.0f);
    on(80, 100);
    run(2);
    CHECK(synth_active_voices() == 16);
    msg(0, 0xB0, 123, 0);                       /* all notes off */
    run(800);
    CHECK(synth_active_voices() == 0);

    /* the sustain pedal holds a note after its key is let go */
    msg(0, 0xB0, 64, 127);
    on(60, 100);
    run(10);
    off(60);
    run(750);
    CHECK(synth_active_voices() == 1);
    CHECK(run(10) > 0.02f);
    msg(0, 0xB0, 64, 0);
    run(750);
    CHECK(synth_active_voices() == 0);

    /* the volume: CC 7 and fader 9 (CC 85) both set it; 0 is silence */
    msg(0, 0xB0, 85, 0);
    run(1);
    CHECK(synth_master() == 0);
    on(60, 100);
    run(200);
    CHECK(run(10) < 1e-4f);
    msg(0, 0xB0, 7, 127);
    run(200);
    CHECK(synth_master() == 127);
    CHECK(run(10) > 0.02f);
    off(60);

    /* velocity 0 is a note off */
    run(800);
    on(64, 90);
    run(5);
    on(64, 0);
    run(800);
    CHECK(synth_active_voices() == 0);

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
