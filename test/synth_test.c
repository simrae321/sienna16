/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the synth's queue, voices, pedal, bend and volume, playing INIT VOICE (a sine):
 *   cc -O2 -I../main synth_test.c ../main/synth.c ../main/fm.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c -lm -o synth_test && ./synth_test */
#include "synth.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "fm.h"
#include "looper.h"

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
static void run2(int blocks) { for (int b = 0; b < blocks; b++) synth_render(L, R, 64); }   /* stereo allowed */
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
    CHECK(synth_get(SET_WIDTH) == 51);           /* the stereo spread is on by default ... */
    synth_set(SET_WIDTH, 0);                    /* ... and these tests want it off: at 0 the left and right must be identical */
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

    /* the limiter: 16 notes of six full carriers each (about 6 times full scale) never go over
     * -1 dB; it settles to a steady gain while they're held; and a quiet note is untouched */
    {
        static uint8_t loud[FM_VOICE_SIZE];
        fm_init_voice(loud);
        loud[FM_ALG] = 31;                                  /* algorithm 32: all six carriers */
        for (int op = 1; op <= 6; op++) loud[fm_op_offset(op, FM_OP_OL)] = 99;
        while (!synth_set_patch(loud)) run(1);
        msg(0, 0xB0, 7, 127);
        for (int k = 0; k < 16; k++) on(48 + 2 * k, 127);
        float pk = run(750);
        synth_limiting();                                   /* (the notes starting together: lowest of all) */
        run(375);
        float g1 = synth_limiting();
        run(375);
        float g2 = synth_limiting();
        printf("limiter: 16 loud notes peak %.3f (ceiling 0.890), gain %.3f then %.3f (%.1f dB)\n", pk, g1, g2, 20 * log10(g2));
        CHECK(pk <= 0.8901f && g2 < 0.5f && fabsf(g2 - g1) < 0.05f);
        msg(0, 0xB0, 123, 0);
        run(800);
        CHECK(synth_active_voices() == 0);
        run(750);                                           /* and back up: the gain recovers */
        synth_limiting();
        run(10);
        CHECK(synth_limiting() > 0.99f);
    }
    {   /* a quiet note comes through exactly as the voice made it, one block later */
        uint8_t init[FM_VOICE_SIZE];
        fm_init_voice(init);
        synth_init(48000);
        synth_set(SET_WIDTH, 0);                        /* (mono: these tests want left = right) */
        while (!synth_set_patch(init)) run(1);
        run(2);
        msg(0, 0xB0, 7, 127);
        run(400);                                           /* the volume settled at 127: gain 1 */
        on(69, 100);
        fm_voice_t v;                                       /* the same note, made directly */
        memset(&v, 0, sizeof(v));
        fm_voice_on(&v, init, 69, 100);
        float worst = 0;
        static float made[64 * 101];
        memset(made, 0, sizeof(made));
        for (int b = 0; b < 2 * 101; b++) fm_voice_render(&v, made + b * 32);
        for (int b = 0; b < 101; b++) {
            synth_render(L, R, 64);
            if (b == 0) continue;                           /* the first block heard is the one before the note */
            for (int i = 0; i < 64; i++) { float d = fabsf(L[i] - made[(b - 1) * 64 + i]); if (d > worst) worst = d; }
        }
        printf("a quiet note through the limiter: differs by at most %.2g\n", worst);
        CHECK(worst < 1e-6f);
        CHECK(synth_limiting() > 0.999f);
    }

    /* live editing (step 6): a held note follows the patch as it's edited */
    {
        uint8_t init[FM_VOICE_SIZE];
        fm_init_voice(init);
        synth_init(48000);
        synth_set(SET_WIDTH, 0);                        /* (mono: these tests want left = right) */
        while (!synth_set_patch(init)) run(1);
        msg(0, 0xB0, 7, 127);
        on(69, 100);
        run(100);
        float before = run(50);
        CHECK(synth_edit(fm_op_offset(1, FM_OP_FC), 2));       /* operator 1 an octave up */
        run(2);
        double f = 0;
        {   /* the pitch, from zero crossings over 0.5 s */
            static float Lb[64], Rb[64];
            int z = 0, first = -1, last = -1, n = 0;
            float prev = 0;
            for (int b = 0; b < 375; b++) {
                synth_render(Lb, Rb, 64);
                for (int i = 0; i < 64; i++, n++) { if (prev < 0 && Lb[i] >= 0) { z++; if (first < 0) first = n; last = n; } prev = Lb[i]; }
            }
            f = (double)(z - 1) * 48000 / (last - first);
        }
        printf("held A4, operator 1 edited to coarse 2: %.1f Hz\n", f);
        CHECK(fabs(f - 880) < 1);
        CHECK(synth_edit(fm_op_offset(1, FM_OP_OL), 75));     /* 24 x 0.75 = 18 dB down */
        run(20);
        float after = run(50);
        printf("output level 99 -> 75: %.1f dB\n", 20 * log10(after / before));
        CHECK(fabs(20 * log10(after / before) + 18) < 0.5);
        CHECK(synth_edit(fm_op_offset(1, FM_OP_L3), 0));      /* the sustain level: the held note dies away */
        run(400);
        CHECK(run(10) < 1e-3f);
        off(69);
        run(100);
    }

    /* the stereo spread: low notes to the left, high to the right, middle C in the middle at the
     * level it had in mono; the delay and reverb off */
    {
        static const struct { int note; float lo, hi; } want[] = {   /* right/left level ratio, in dB */
            { 60, -0.01f, 0.01f },              /* middle C: the middle */
            { 36, -999.0f, -60.0f },            /* C2: hard left */
            { 84, 60.0f, 999.0f },              /* C6: hard right */
            { 72, 2.0f, 12.0f },                /* C5: a little right */
        };
        synth_set(SET_DLY_LEVEL, 0);
        synth_set(SET_REV_LEVEL, 0);
        synth_set(SET_CHORUS, 0);
        float mono_c = 0;
        for (int w = 0; w < 3; w++) {
            const int width = w == 0 ? 0 : w == 1 ? 51 : 127;
            synth_set(SET_WIDTH, width);
            for (int t = 0; t < 4; t++) {
                if (w == 0 && t > 0) break;
                on(want[t].note, 100);
                double el = 0, er = 0;
                for (int b = 0; b < 200; b++) {
                    synth_render(L, R, 64);
                    for (int i = 0; i < 64; i++) { el += (double)L[i] * L[i]; er += (double)R[i] * R[i]; }
                }
                off(want[t].note);
                run2(400);
                const float db = 10.0f * log10f((float)((er + 1e-30) / (el + 1e-30)));
                if (w == 0) { mono_c = (float)el; CHECK(fabsf(db) < 0.001f); continue; }
                printf("width %3d, note %d: right is %+.1f dB on the left\n", width, want[t].note, (double)db);
                if (t == 0) CHECK(fabsf((float)el / mono_c - 1.0f) < 0.01f);   /* middle C: as loud as in mono */
                if (width == 127) CHECK(db > want[t].lo && db < want[t].hi);
                else if (t == 1) CHECK(db < -1.0f && db > -12.0f);              /* the default: some spread, not hard */
            }
        }
        synth_set(SET_WIDTH, 0);
    }

    /* the loop recorder, through the whole synth: a note played over the count-in's end is recorded
     * and sounds again the next time round, by itself; the metronome off means no click */
    {
        synth_init(48000);
        synth_set(SET_WIDTH, 0);
        msg(0, 0xB0, 7, 127);
        looper_set_tempo(240);                  /* a 1 s loop of 4 beats; the count-in 1 s */
        looper_set_bars(1);
        looper_set_beats(4);
        looper_set_metronome(false);
        looper_set_click_level(0);
        looper_record();
        int b = 0;
        for (; b < 750 + 188; b++) synth_render(L, R, 64);      /* 1 s of count-in, then 0.25 s */
        msg(0, 0x90, 69, 100);
        for (int k = 0; k < 188; k++, b++) synth_render(L, R, 64);
        msg(0, 0x80, 69, 0);
        for (; b < 1500 + 8; b++) synth_render(L, R, 64);       /* round to the top */
        double quiet = 0, loud = 0;
        for (; b < 1500 + 150; b++) { synth_render(L, R, 64); for (int i = 0; i < 64; i++) quiet += (double)L[i] * L[i]; }   /* 0.01-0.2 s */
        for (; b < 1500 + 200; b++) synth_render(L, R, 64);
        for (; b < 1500 + 340; b++) { synth_render(L, R, 64); for (int i = 0; i < 64; i++) loud += (double)L[i] * L[i]; }    /* 0.27-0.45 s: the note */
        printf("the loop's second time round: silent before the note (%.2e), the note after (%.2e)\n", quiet, loud);
        CHECK(quiet < 1e-6 && loud > 1.0);
        looper_play_stop();
        synth_render(L, R, 64);
        looper_clear();
        looper_set_click_level(80);
        looper_set_metronome(true);
    }

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
