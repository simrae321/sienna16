/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the string engine (pluck.c): tuning, decay, release, the bow, the courses, every built-in
 * sound sane, and what a voice costs; then strings sounds on the synth's parts, beside FM and analogue
 * ones (see the README for the build line). */
#include "pluck.h"
#include "synth.h"
#include "fm.h"
#include "patches.h"
#include "filter.h"
#include "steps.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define FS 48000
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

static float s_out[FS * 6];
static const an_macros_t s_m = { 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f };
static uint8_t s_patch[161];
static pk_sound_t s_snd;
static pk_voice_t s_v;
static pk_part_t s_part;

static void sound(int i) { pk_factory_get(i, s_patch, sizeof(s_patch)); pk_prepare(&s_snd, s_patch, &s_m); }
static void sound_raw(const uint8_t *raw) { pk_patch_make(s_patch, sizeof(s_patch), raw, "Test"); pk_prepare(&s_snd, s_patch, &s_m); }

/* play a note for on_s seconds, then let it go; total seconds rendered. Returns the samples kept. */
static int play(int note, int vel, double on_s, double total_s, float bend)
{
    pk_part_reset(&s_part);
    s_part.bend = bend;
    pk_voice_start(&s_v, s_patch, &s_snd, note, vel);
    int n = (int)(total_s * FS) / PK_BLOCK * PK_BLOCK, off_at = (int)(on_s * FS);
    memset(s_out, 0, sizeof(float) * (size_t)n);
    for (int k = 0; k < n; k += PK_BLOCK) {
        if (k >= off_at && s_v.gate) pk_voice_release(&s_v);
        pk_ctrl_t c;
        pk_part_block(&s_part, 0.0f, 1.0f, &c);
        pk_voice_render(&s_v, &c, s_out + k);
    }
    return n;
}
static float rms(int from, int len)
{
    double s = 0;
    for (int i = from; i < from + len; i++) s += (double)s_out[i] * s_out[i];
    return (float)sqrt(s / len);
}
/* the pitch between from and from + len, by autocorrelation near the period expected */
static double pitch(int from, int len, double hz_expected)
{
    const double P = FS / hz_expected;
    int lo = (int)(P * 0.9), hi = (int)(P * 1.1) + 2, best = lo;
    double r[4096], bv = -1e30;
    for (int lag = lo; lag <= hi; lag++) {
        double s = 0;
        for (int i = from; i < from + len; i++) s += (double)s_out[i] * s_out[i + lag];
        r[lag - lo] = s;
        if (s > bv) { bv = s; best = lag; }
    }
    double y0 = r[best - 1 - lo], y1 = r[best - lo], y2 = r[best + 1 - lo];
    double off = 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2);
    return FS / (best + off);
}
static double cents(double a, double b) { return 1200.0 * log2(a / b); }

int main(void)
{
    pk_init(FS);
    pk_voice_init(&s_v, 3);

    /* ---- every built-in sound: marked, named, sane at three notes */
    printf("%d built-in sounds\n", pk_factory_count());
    CHECK(pk_factory_count() >= 16);
    for (int i = 0; i < pk_factory_count(); i++) {
        sound(i);
        char nm[20], d[80];
        pk_patch_name(s_patch, nm, sizeof(nm));
        pk_patch_describe(s_patch, d, sizeof(d));
        CHECK(pk_patch_is(s_patch) && nm[0]);
        const int notes[3] = { 36, 60, 84 };
        float pk = 0, r60 = 0;
        bool finite = true;
        for (int k = 0; k < 3; k++) {
            int n = play(notes[k], 100, 1.0, 1.5, 0.0f);
            for (int j = 0; j < n; j++) { if (!isfinite(s_out[j])) finite = false; if (fabsf(s_out[j]) > pk) pk = fabsf(s_out[j]); }
            if (k == 1) r60 = rms(0, FS / 2);
        }
        printf("  %-16s %-34s peak %.2f  rms(C4, first 0.5 s) %.3f\n", nm, d, pk, r60);
        CHECK(finite && pk > 0.01f && pk < 4.0f && r60 > 0.005f);
    }

    /* ---- tuning: within 2 cents across the keyboard (a single string, the low-pass's delay allowed for) */
    sound(0);                                   /* Nylon Guitar */
    const int tn[6] = { 28, 40, 52, 64, 76, 96 };
    double worst = 0;
    for (int k = 0; k < 6; k++) {
        const double want = 440.0 * pow(2.0, (tn[k] - 69) / 12.0);
        play(tn[k], 100, 2.0, 0.8, 0.0f);
        const double got = pitch(FS / 5, FS / 4, want), c = cents(got, want);
        if (fabs(c) > fabs(worst)) worst = c;
        printf("  note %d: %.2f Hz (want %.2f): %+.2f cents\n", tn[k], got, want, c);
    }
    CHECK(fabs(worst) < 2.0);
    /* bent up a whole tone: 200 cents up */
    play(60, 100, 2.0, 0.8, 1.0f);
    const double bent = pitch(FS / 5, FS / 4, 261.63 * 1.1225);
    printf("bent up 2 semitones: %+.1f cents from C4 (expected +200)\n", cents(bent, 261.6256));
    CHECK(fabs(cents(bent, 261.6256) - 200.0) < 3.0);

    /* ---- decay: a Nylon C4 dies away at about 60 dB in its Decay (the fundamental, late on) */
    {
        uint8_t raw[PK_COUNT] = { 40, 58, 34, 72, 40, 45, 0, 38, 0, 0, 0, 80, 100 };   /* no body: the string alone */
        sound_raw(raw);
        const float t60 = 0.2f * exp2f(7.0f * 72 / 127.0f);
        play(60, 100, 5.0, 3.0, 0.0f);
        const float a = rms(FS, FS / 10), b = rms(2 * FS, FS / 10);
        const float db_s = 20.0f * log10f(a / b);
        printf("decay: %.1f dB a second (the setting's %.2f s: %.1f dB/s)\n", db_s, t60, 60.0f / t60);
        CHECK(db_s > 0.7f * 60.0f / t60 && db_s < 2.0f * 60.0f / t60);
    }

    /* ---- release: let go, it stops in about its Release time, and the voice finishes */
    sound(0);
    play(60, 100, 0.3, 2.0, 0.0f);
    const float before = rms((int)(0.25 * FS), FS / 20), after = rms((int)(0.3 * FS + 0.15 * FS), FS / 20);
    printf("release: %.1f dB down 0.15 s after the key went up; voice %s\n", 20.0f * log10f(before / fmaxf(after, 1e-9f)),
           pk_voice_active(&s_v) ? "STILL ON" : "finished");
    CHECK(after < before * 0.5f && !pk_voice_active(&s_v));

    /* ---- the bow: it speaks, holds while the key is down, and stops when it's up */
    sound(18);                                  /* Viola Bow */
    play(55, 100, 3.0, 4.0, 0.0f);
    const float r1 = rms(FS, FS / 4), r2 = rms((int)(2.5 * FS), FS / 4), r3 = rms((int)(3.8 * FS), FS / 10);
    printf("bow: %.3f at 1 s, %.3f at 2.5 s, %.4f 0.8 s after letting go\n", r1, r2, r3);
    CHECK(r1 > 0.02f && r2 > 0.7f * r1 && r2 < 1.4f * r1 && r3 < 0.1f * r2);

    /* ---- the same key again rings on (no silence at the restart) */
    sound(0);
    pk_voice_start(&s_v, s_patch, &s_snd, 60, 100);
    pk_ctrl_t c1 = { 1.0f };
    float tmp[PK_BLOCK * 200];
    memset(tmp, 0, sizeof(tmp));
    for (int k = 0; k < 100; k++) pk_voice_render(&s_v, &c1, tmp + k * PK_BLOCK);
    pk_voice_start(&s_v, s_patch, &s_snd, 60, 100);
    float again = 0;
    for (int k = 100; k < 102; k++) pk_voice_render(&s_v, &c1, tmp + k * PK_BLOCK);
    for (int i = 100 * PK_BLOCK; i < 102 * PK_BLOCK; i++) if (fabsf(tmp[i]) > again) again = fabsf(tmp[i]);
    CHECK(again > 0.01f);

    /* ---- stop: silent at once */
    pk_voice_stop(&s_v);
    float z[PK_BLOCK] = { 0 };
    CHECK(!pk_voice_render(&s_v, &c1, z) && z[0] == 0.0f);

    /* ---- the octave course: a second string an octave up shows in the spectrum (its period half) */
    {
        uint8_t raw[PK_COUNT] = { 40, 90, 24, 86, 38, 45, 0, 50, 110, 0, 0, 80, 100 };
        sound_raw(raw);
        CHECK(pk_courses_of(s_patch) == PK_OCTAVE);
        play(48, 100, 2.0, 0.6, 0.0f);
        const double p1 = pitch(FS / 5, FS / 4, 130.81);
        CHECK(fabs(cents(p1, 130.81)) < 5.0);
    }

    /* ---- the user's file: written and read back, every byte; a setting left out takes Init's */
    {
        static uint8_t ps[3][161], back[3][161];
        for (int i = 0; i < 3; i++) pk_factory_get(i * 7, ps[i], 161);
        FILE *f = tmpfile();
        CHECK(f && pk_file_write(f, (const uint8_t (*)[161])ps, 3));
        int got = 0;
        CHECK(pk_file_read(f, 0, 3, back, &got) == 3 && got == 3 && !memcmp(ps, back, sizeof ps));
        CHECK(pk_file_read(f, 2, 3, back, &got) == 3 && got == 1 && !memcmp(back[0], ps[2], 161));   /* skip 2 */
        fclose(f);
        f = tmpfile();
        fprintf(f, "%s\n[sound 1]\nname = Sparse\ndecay = 5\nfrets = 22\n", PK_FILE_HEADER);
        CHECK(pk_file_read(f, 0, 1, back, &got) == 1 && got == 1);
        uint8_t init[161];
        pk_init_sound(init, 161);
        char nm[20];
        pk_patch_name(back[0], nm, sizeof nm);
        CHECK(!strcmp(nm, "Sparse") && back[0][PK_DECAY] == 5 && back[0][PK_LEVEL] == init[PK_LEVEL] && pk_patch_is(back[0]));
        fclose(f);
        f = tmpfile();
        fprintf(f, "# Amber 16 patches\n");
        CHECK(!pk_file_is(f));
        fclose(f);
    }

    /* ---- what it costs: 16 voices, two strings each */
    {
        static pk_voice_t vs[16];
        sound(2);                               /* 12-String */
        for (int i = 0; i < 16; i++) { pk_voice_init(&vs[i], i); pk_voice_start(&vs[i], s_patch, &s_snd, 40 + i * 2, 100); }
        float out[PK_BLOCK];
        pk_ctrl_t c = { 1.0f };
        const int blocks = FS / PK_BLOCK;       /* a second */
        clock_t t0 = clock();
        for (int b = 0; b < blocks; b++) { memset(out, 0, sizeof(out)); for (int i = 0; i < 16; i++) pk_voice_render(&vs[i], &c, out); }
        const double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
        printf("cost: 16 two-string voices, a second of sound in %.1f ms here (%.1f ns a string-sample)\n",
               secs * 1000, secs * 1e9 / (16.0 * 2 * FS));
    }

    /* ---- in the synth: a strings sound on a part, beside FM and analogue ones */
    {
        synth_init(FS);
        synth_set(SET_CHORUS, 0); synth_set(SET_DLY_LEVEL, 0); synth_set(SET_REV_LEVEL, 0);
        static float L[64], R[64];
        uint8_t str[FM_VOICE_SIZE], fmv[FM_VOICE_SIZE], anv[FM_VOICE_SIZE];
        pk_factory_get(0, str, sizeof(str));
        patches_get(0, fmv);
        an_factory_get(0, anv, sizeof(anv));
        while (!synth_set_patch_part(SYNTH_KEYS, str)) synth_render(L, R, 64);
        while (!synth_set_patch_part(SYNTH_LOOP, fmv)) synth_render(L, R, 64);
        while (!synth_set_patch_part(SYNTH_STEPS, anv)) synth_render(L, R, 64);
        synth_render(L, R, 64);
#define MSG(st, a, b) do { midi_msg_t m_ = { 0, (uint8_t)(st), (uint8_t)(a), (uint8_t)(b) }; synth_midi(&m_); } while (0)
        float pk = 0;
        bool finite = true;
#define RUN(nb) do { for (int b_ = 0; b_ < (nb); b_++) { synth_render(L, R, 64); \
            for (int i_ = 0; i_ < 64; i_++) { if (!isfinite(L[i_]) || !isfinite(R[i_])) finite = false; \
                if (fabsf(L[i_]) > pk) pk = fabsf(L[i_]); } } } while (0)
        MSG(0x90, 60, 100);
        RUN(100);
        printf("synth: a strings note on Keys: peak %.3f, %d voice\n", pk, synth_active_voices());
        CHECK(pk > 0.01f && synth_active_voices() == 1);
        MSG(0x90, 60, 100); RUN(10);            /* the same key again: the same voice */
        CHECK(synth_active_voices() == 1);
        MSG(0x80, 60, 0); MSG(0x80, 60, 0);
        RUN(1500);
        CHECK(synth_active_voices() == 0);      /* let go: it stops, and the voice is free */
        /* every voice taken by FM, then strings take some over, then analogue (on Steps, through its Rec) */
        while (!synth_set_patch_part(SYNTH_KEYS, fmv)) synth_render(L, R, 64);
        synth_render(L, R, 64);
        for (int k = 0; k < 16; k++) MSG(0x90, 40 + k, 100);
        RUN(20);
        CHECK(synth_active_voices() == 16);
        while (!synth_set_patch_part(SYNTH_KEYS, str)) synth_render(L, R, 64);   /* (the FM notes ring on) */
        for (int k = 0; k < 6; k++) MSG(0x90, 70 + k, 100);
        RUN(20);
        steps_record(true);
        for (int k = 0; k < 4; k++) MSG(0x90, 80 + k, 100);
        RUN(200);
        steps_record(false);
        printf("synth: 16 FM notes, then 6 strings and 4 analogue taking voices over: %d sounding, %s\n",
               synth_active_voices(), finite ? "all finite" : "NOT FINITE");
        CHECK(finite && synth_active_voices() == 16);
        /* the filter, on a strings part */
        synth_filter_set(SYNTH_KEYS, FP_TYPE, FILT_LP24);
        MSG(0x90, 48, 127); RUN(200);
        CHECK(finite);
        synth_filter_set(SYNTH_KEYS, FP_TYPE, FILT_OFF);
        MSG(0xB0, 123, 0);                      /* all notes off */
        for (int k = 0; k < 16; k++) MSG(0x80, 40 + k, 0);
        for (int k = 0; k < 6; k++) MSG(0x80, 70 + k, 0);
        for (int k = 0; k < 4; k++) MSG(0x80, 80 + k, 0);
        RUN(6000);
        printf("synth: everything let go: %d voices still sounding\n", synth_active_voices());
        CHECK(synth_active_voices() == 0 && finite);
    }

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
