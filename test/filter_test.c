/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the voices' filter (filter.h) and the synth using it:
 *   cc -O2 -I../main filter_test.c ../main/filter.c ../main/synth.c ../main/fm.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c -lm -o filter_test && ./filter_test */
#include "filter.h"
#include "synth.h"
#include "fm.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define FS 48000.0f

static uint8_t P[FP_COUNT];
static void params(int type, int cutoff, int reso)
{
    memcpy(P, FILT_DEFAULTS, FP_COUNT);
    P[FP_TYPE] = (uint8_t)type; P[FP_CUTOFF] = (uint8_t)cutoff; P[FP_RESO] = (uint8_t)reso;
    P[FP_ENV] = 64; P[FP_KEY] = 0; P[FP_VEL] = 0;                    /* steady: no envelope, no key */
}
static int cut_for(float hz) { return (int)lrintf(127.0f * log10f(hz / 20.0f) / 3.0f); }

/* a sine's level through the filter, in dB, once it has settled */
static float gain_db(float hz, int note)
{
    filt_voice_t f;
    memset(&f, 0, sizeof(f));
    filter_note_on(&f, note, 100, false);
    float x[32], peak = 0;
    for (int b = 0; b < 3000; b++) {
        for (int i = 0; i < 32; i++) x[i] = sinf(6.2831853f * hz * (float)(b * 32 + i) / FS);
        filter_run(&f, P, x, 32);
        if (b >= 2000) for (int i = 0; i < 32; i++) if (fabsf(x[i]) > peak) peak = fabsf(x[i]);
    }
    return 20.0f * log10f(peak + 1e-12f);
}

int main(void)
{
    filter_init(FS);
    const int c1k = cut_for(1000.0f);
    printf("cutoff %d: %.0f Hz\n", c1k, (double)filter_cutoff_hz(c1k));

    params(FILT_LP24, c1k, 0);
    float lo = gain_db(250, 60), at = gain_db(1000, 60), hi = gain_db(4000, 60);
    printf("low 24 at 1 kHz: 250 Hz %.1f dB, 1 kHz %.1f, 4 kHz %.1f\n", lo, at, hi);
    CHECK(fabsf(lo) < 1.0f && at < -2.0f && at > -9.0f && hi < -40.0f);
    params(FILT_LP12, c1k, 0);
    hi = gain_db(4000, 60);
    printf("low 12: 4 kHz %.1f dB\n", hi);
    CHECK(hi < -20.0f && hi > -28.0f);
    params(FILT_HP, c1k, 0);
    lo = gain_db(250, 60); hi = gain_db(4000, 60);
    printf("high: 250 Hz %.1f dB, 4 kHz %.1f\n", lo, hi);
    CHECK(lo < -20.0f && fabsf(hi) < 1.0f);
    params(FILT_BP, c1k, 64);
    at = gain_db(1000, 60); lo = gain_db(250, 60); hi = gain_db(4000, 60);
    printf("band: 1 kHz %.1f dB, 250 Hz %.1f, 4 kHz %.1f\n", at, lo, hi);
    CHECK(fabsf(at) < 1.0f && lo < -6.0f && hi < -6.0f);

    /* resonance: a peak at the cutoff; at the most, still stable, and quiet again once the sound stops */
    params(FILT_LP12, c1k, 100);
    at = gain_db(1000, 60);
    printf("low 12, resonance 100: 1 kHz %+.1f dB\n", at);
    CHECK(at > 5.0f);
    params(FILT_LP24, c1k, 127);
    at = gain_db(1000, 60);
    printf("low 24, resonance 127: 1 kHz %+.1f dB\n", at);
    CHECK(isfinite(at) && at > 20.0f && at < 45.0f);
    {
        filt_voice_t f;
        memset(&f, 0, sizeof(f));
        filter_note_on(&f, 60, 100, false);
        float x[32], last = 0;
        for (int b = 0; b < 6000; b++) {
            for (int i = 0; i < 32; i++) x[i] = b < 100 ? ((b * 32 + i) % 48 < 24 ? 1.0f : -1.0f) : 0.0f;
            filter_run(&f, P, x, 32);
            for (int i = 0; i < 32; i++) CHECK(isfinite(x[i]));
            last = fabsf(x[31]);
        }
        printf("rings out to %g\n", (double)last);
        CHECK(last < 1e-6f);
    }

    /* key tracking at 100%: an octave up the keyboard, the cutoff an octave up */
    params(FILT_LP24, c1k, 0);
    P[FP_KEY] = 127;
    const float a60 = gain_db(1000, 60), a72 = gain_db(2000, 72);
    printf("key tracking: note 60 at 1 kHz %.1f dB, note 72 at 2 kHz %.1f\n", a60, a72);
    CHECK(fabsf(a60 - a72) < 1.0f);

    /* the envelope: a low cutoff opened by +6 octaves, falling to the sustain; harder playing opens it more */
    {
        params(FILT_LP24, cut_for(200.0f), 0);
        P[FP_ENV] = 127; P[FP_ATTACK] = 30; P[FP_DECAY] = 70; P[FP_SUSTAIN] = 0; P[FP_RELEASE] = 40; P[FP_VEL] = 127;
        float lev[2][200];
        for (int v = 0; v < 2; v++) {
            filt_voice_t f;
            memset(&f, 0, sizeof(f));
            filter_note_on(&f, 60, v ? 127 : 40, false);
            float x[32];
            for (int b = 0; b < 200 * 10; b++) {
                for (int i = 0; i < 32; i++) x[i] = sinf(6.2831853f * 3000.0f * (float)(b * 32 + i) / FS);
                filter_run(&f, P, x, 32);
                float pk = 0;
                for (int i = 0; i < 32; i++) if (fabsf(x[i]) > pk) pk = fabsf(x[i]);
                if (b % 10 == 0) lev[v][b / 10] = pk;
            }
        }
        int top = 0;
        for (int k = 1; k < 200; k++) if (lev[1][k] > lev[1][top]) top = k;
        printf("3 kHz through the envelope (hard): start %.4f, peak %.3f at %d ms, at 1.3 s %.4f; soft at the peak %.3f\n",
               (double)lev[1][0], (double)lev[1][top], top * 20 / 3, (double)lev[1][199], (double)lev[0][top]);
        CHECK(lev[1][top] > 10.0f * lev[1][0] && lev[1][199] < 0.2f * lev[1][top] && lev[1][top] > 2.0f * lev[0][top]);
    }

    /* through the synth: off is the sound as it was; a low cutoff darkens it */
    {
        float L[64], R[64];
        double e[2][2] = { { 0 } };
        for (int run = 0; run < 2; run++) {
            synth_init(48000);
            synth_set(SET_WIDTH, 0); synth_set(SET_REV_LEVEL, 0); synth_set(SET_DLY_LEVEL, 0); synth_set(SET_CHORUS, 0);
            uint8_t v[FM_VOICE_SIZE];
            fm_init_voice(v);
            v[fm_op_offset(2, FM_OP_OL)] = 90;              /* a bright sound: operator 2 modulating 1 */
            while (!synth_set_patch(v)) synth_render(L, R, 64);
            if (run) { synth_filter_set(SYNTH_KEYS, FP_TYPE, FILT_LP24); synth_filter_set(SYNTH_KEYS, FP_CUTOFF, cut_for(500.0f));
                       synth_filter_set(SYNTH_KEYS, FP_ENV, 64); synth_filter_set(SYNTH_KEYS, FP_KEY, 0); }
            midi_msg_t on = { 0, 0x90, 57, 100 };
            synth_midi(&on);
            float prev = 0;
            for (int b = 0; b < 300; b++) {
                synth_render(L, R, 64);
                if (b < 100) continue;
                for (int i = 0; i < 64; i++) { float d = L[i] - prev; prev = L[i]; e[run][0] += (double)d * d; e[run][1] += (double)L[i] * L[i]; }
            }
        }
        printf("brightness (difference energy / energy): off %.4f, low 24 at 500 Hz %.4f\n", e[0][0] / e[0][1], e[1][0] / e[1][1]);
        CHECK(e[1][0] / e[1][1] < 0.3 * e[0][0] / e[0][1]);
    }

    printf(fails ? "%d failed\n" : "all passed\n", fails);
    return fails != 0;
}
