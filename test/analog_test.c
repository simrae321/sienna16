/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The analogue engine (analog.c) in the synth: Amber 16's sounds as a part's sound, sharing the voices
 * with FM ones. Its voices were checked against Amber 16's own engine when they were ported (equal to
 * 1.5e-7, Amber's output clipper aside); here: every sound plays cleanly, at about the FM sounds'
 * level, the voice modes and unison take the voices they should, the parts share the 16 voices, and
 * the sound controls move it. */
#include "synth.h"
#include "fm.h"
#include "analog.h"
#include "patches.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); fails++; } } while (0)

static float L[64], R[64];
static double s_sum, s_peak, s_diff;
static long s_n;
static bool s_bad;
static void render(int blocks)
{
    for (int b = 0; b < blocks; b++) {
        synth_render(L, R, 64);
        for (int i = 0; i < 64; i++) {
            if (!isfinite(L[i]) || !isfinite(R[i])) s_bad = true;
            s_sum += (double)L[i] * L[i] + (double)R[i] * R[i];
            if (fabsf(L[i]) > s_peak) s_peak = fabsf(L[i]);
            if (i) s_diff += (double)(L[i] - L[i - 1]) * (L[i] - L[i - 1]);
            s_n += 2;
        }
    }
}
static void measure(void) { s_sum = s_peak = s_diff = 0; s_n = 0; }
static double rms(void) { return s_n ? sqrt(s_sum / (double)s_n) : 0; }
static void msg(int status, int d1, int d2) { midi_msg_t m = { 0, (uint8_t)status, (uint8_t)d1, (uint8_t)d2 }; synth_midi(&m); }
static void set_part(int pt, const uint8_t *p) { while (!synth_set_patch_part(pt, p)) render(1); render(1); }
static uint8_t s_an[40][FM_VOICE_SIZE];
static int find(const char *name)
{
    for (int i = 0; i < an_factory_count(); i++) {
        char nm[AN_NAME_LEN + 1];
        an_patch_name(s_an[i], nm, sizeof nm);
        if (!strcmp(nm, name)) return i;
    }
    printf("no sound %s\n", name);
    fails++;
    return 0;
}
static int cmpf(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }

int main(void)
{
    const int na = an_factory_count();
    for (int i = 0; i < na; i++) an_factory_get(i, s_an[i], FM_VOICE_SIZE);
    CHECK(na == 32);

    /* ---- every sound: a held chord, played hard, with the wheels and aftertouch moving: clean */
    {
        double worst = 0;
        for (int i = 0; i < na; i++) {
            synth_init(48000);
            set_part(SYNTH_KEYS, s_an[i]);
            measure();
            for (int k = 0; k < 4; k++) msg(0x90, 48 + 7 * k, 127);
            render(200);
            msg(0xB0, 1, 127);                          /* the mod wheel up, bend, aftertouch */
            msg(0xE0, 0, 127);
            msg(0xD0, 100, 0);
            render(200);
            for (int k = 0; k < 4; k++) msg(0x80, 48 + 7 * k, 0);
            for (int b = 0; b < 8000 && synth_active_voices(); b++) render(1);   /* (the longest release: 8 s) */
            if (s_peak > worst) worst = s_peak;
            if (s_bad) { char nm[20]; an_patch_name(s_an[i], nm, sizeof nm); printf("not clean: %s\n", nm); }
            CHECK(!s_bad);
            CHECK(synth_active_voices() == 0);          /* all let go, all finished */
        }
        printf("every sound: clean, the loudest peak %.2f (the limiter's ceiling 0.89)\n", worst);
        CHECK(worst <= 0.9);
    }

    /* ---- the level: a held note, the middle of the analogue sounds against the middle of the FM ones */
    {
        static float f[64], a[64];
        uint8_t p[FM_VOICE_SIZE];
        const int nf = patches_count();
        for (int i = 0; i < nf + na; i++) {
            synth_init(48000);
            if (i < nf) patches_get(i, p); else memcpy(p, s_an[i - nf], FM_VOICE_SIZE);
            set_part(SYNTH_KEYS, p);
            msg(0x90, 60, 100);
            measure();
            render(750);
            if (i < nf) f[i] = (float)rms(); else a[i - nf] = (float)rms();
        }
        qsort(f, (size_t)nf, sizeof(float), cmpf);
        qsort(a, (size_t)na, sizeof(float), cmpf);
        const float db = 20.0f * log10f(a[na / 2] / f[nf / 2]);
        printf("level: analogue %.4f, FM %.4f (middles): %+.1f dB\n", a[na / 2], f[nf / 2], db);
        CHECK(fabsf(db) < 2.0f);
    }

    /* ---- voices: poly takes one a note; unison its stack; mono and legato one stack for the part */
    {
        synth_init(48000);
        set_part(SYNTH_KEYS, s_an[find("Warm Saw")]);
        msg(0x90, 60, 100); msg(0x90, 64, 100); msg(0x90, 67, 100);
        render(10);
        printf("poly, 3 keys: %d voices\n", synth_active_voices());
        CHECK(synth_active_voices() == 3);

        synth_init(48000);
        set_part(SYNTH_KEYS, s_an[find("Super Saw")]);     /* poly, unison of 3 */
        msg(0x90, 60, 100); msg(0x90, 64, 100);
        render(10);
        printf("poly unison x3, 2 keys: %d voices\n", synth_active_voices());
        CHECK(synth_active_voices() == 6);

        synth_init(48000);
        const int ul = find("Unison Lead");                  /* legato, unison of 4 */
        CHECK(s_an[ul][AN_VOICE_MODE] * 3 / 128 == AN_LEGATO);
        set_part(SYNTH_KEYS, s_an[ul]);
        msg(0x90, 60, 100);
        render(20);
        const int one = synth_active_voices();
        msg(0x90, 64, 100); msg(0x90, 67, 100);              /* more keys: the same stack, gliding */
        measure();
        render(20);
        const int three = synth_active_voices();
        const double held = rms();
        msg(0x80, 67, 0);                                     /* the top key up: back to the one held */
        render(20);
        const int back = synth_active_voices();
        msg(0x80, 60, 0); msg(0x80, 64, 0);
        render(400);
        printf("legato x4: %d voices, %d with three keys, %d after one up (level %.3f), %d at the end\n", one, three, back, held, synth_active_voices());
        CHECK(one == 4 && three == 4 && back == 4 && held > 0.005 && synth_active_voices() == 0);
    }

    /* ---- the parts share the voices: Keys analogue, Loop FM; more notes than voices still works */
    {
        synth_init(48000);
        uint8_t fm[FM_VOICE_SIZE];
        patches_get(0, fm);
        set_part(SYNTH_KEYS, s_an[find("Soft Pad")]);
        set_part(SYNTH_LOOP, fm);
        synth_select_part(SYNTH_KEYS);
        for (int k = 0; k < 10; k++) msg(0x90, 40 + k, 100);
        render(10);
        CHECK(synth_active_voices() == 10);
        /* (the Loop part is played by the loop recorder; here, every note past 16 takes a voice over) */
        measure();
        for (int k = 0; k < 12; k++) msg(0x90, 60 + k, 100);
        render(100);
        printf("22 keys on 16 voices: %d sounding, clean\n", synth_active_voices());
        CHECK(synth_active_voices() == 16 && !s_bad);
        msg(0xB0, 123, 0);
        for (int b = 0; b < 8000 && synth_active_voices(); b++) render(1);
        CHECK(synth_active_voices() == 0);
        /* changing the Keys sound to FM and back while notes sound: no trouble */
        msg(0x90, 60, 100);
        render(5);
        set_part(SYNTH_KEYS, fm);
        msg(0x90, 64, 100);
        render(5);
        set_part(SYNTH_KEYS, s_an[find("Brass")]);
        msg(0x90, 67, 100);
        measure();
        render(20);
        printf("FM and analogue notes together after changes: %d voices\n", synth_active_voices());
        CHECK(synth_active_voices() >= 2 && !s_bad && rms() > 0.001);
    }

    /* ---- the sound controls: Brightness opens the filter, Attack slows the start */
    {
        double dull, bright, slow, fast;
        for (int k = 0; k < 2; k++) {
            synth_init(48000);
            synth_set(SET_BRIGHT, k ? 127 : 0);
            set_part(SYNTH_KEYS, s_an[find("Warm Saw")]);
            msg(0x90, 48, 100);
            render(100);
            measure();
            render(200);
            const double d = sqrt(s_diff / (double)s_n) / rms();   /* how much is high: the slope against the level */
            if (k) bright = d; else dull = d;
        }
        printf("brightness: %.3f at the bottom, %.3f at the top\n", dull, bright);
        CHECK(bright > 2.0 * dull);
        for (int k = 0; k < 2; k++) {
            synth_init(48000);
            synth_set(SET_ATTACK, k ? 127 : 0);
            set_part(SYNTH_KEYS, s_an[find("Brass")]);
            msg(0x90, 60, 100);
            measure();
            render(15);                                     /* the first 20 ms */
            if (k) fast = rms(); else slow = rms();
        }
        printf("attack: %.4f slow, %.4f fast (the first 20 ms)\n", slow, fast);
        CHECK(fast > 1.5 * slow);
    }

    /* ---- the editor's changes (synth_edit) reach the notes already sounding */
    {
        synth_init(48000);
        set_part(SYNTH_KEYS, s_an[find("Warm Saw")]);
        msg(0x90, 48, 100);
        render(100);
        measure();
        render(100);
        const double before = sqrt(s_diff / (double)s_n) / rms();
        synth_edit(AN_CUTOFF, 5);                       /* the cutoff right down, while it plays */
        synth_edit(AN_FILTER_TYPE, 48);                 /* and the ladder */
        render(20);
        measure();
        render(100);
        const double after = sqrt(s_diff / (double)s_n) / (rms() + 1e-12);
        printf("an edit while playing: brightness %.3f, then %.3f\n", before, after);
        CHECK(after < 0.3 * before && !s_bad);
    }

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
