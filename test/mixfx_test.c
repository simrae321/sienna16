/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of colour and motion (mixfx.h):
 *   cc -O2 -I../main mixfx_test.c ../main/mixfx.c -lm -o mixfx_test && ./mixfx_test */
#include "mixfx.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define FS 48000.0f
#define N 32

static mixfx_params_t P;
static void set(int col, float amt, int mot, float rate, float depth, bool fast)
{
    P = (mixfx_params_t){ col, amt, 0.9f, mot, rate, depth, fast };
    mixfx_set(&P);
}
/* a sine through it for a while: L and R kept, from 'from' blocks on */
#define BLOCKS 3000
static float OL[BLOCKS * N], OR[BLOCKS * N];
static long s_t;                                      /* the input's time, carried on from run to run */
static float run(float hz, float amp)                    /* the largest step between samples (clicks) */
{
    static float last;                                    /* (carried on, as the input is) */
    float step = 0;
    for (int b = 0; b < BLOCKS; b++) {
        float l[N], r[N];
        for (int i = 0; i < N; i++, s_t++) l[i] = r[i] = amp * sinf((float)fmod(6.2831853 * hz * (double)s_t / FS, 6.2831853));
        mixfx_process(l, r, N);
        memcpy(OL + b * N, l, sizeof(l));
        memcpy(OR + b * N, r, sizeof(r));
        for (int i = 0; i < N; i++) { if (!isfinite(l[i]) || !isfinite(r[i])) step = 1e9f; float d = fabsf(l[i] - last); if (d > step) step = d; last = l[i]; }
    }
    return step;
}
static float harm(const float *x, int from, int n, float hz)  /* the amplitude at hz */
{
    double re = 0, im = 0;
    for (int i = from; i < from + n; i++) { double a = 6.2831853 * hz * i / FS; re += x[i] * cos(a); im += x[i] * sin(a); }
    return (float)(2.0 * sqrt(re * re + im * im) / n);
}
static float rms(const float *x, int from, int n) { double s = 0; for (int i = from; i < from + n; i++) s += (double)x[i] * x[i]; return (float)sqrt(s / n); }

int main(void)
{
    mixfx_init(FS);
    CHECK(!mixfx_active());

    /* drive: a 3rd harmonic appears, the level stays about the same */
    set(COL_DRIVE, 0.8f, MOT_OFF, 0, 0, false);
    run(440, 0.5f);
    const int from = BLOCKS * N / 2, n = 24000;
    printf("drive: 440 Hz %.3f, 1320 Hz %.3f\n", harm(OL, from, n, 440), harm(OL, from, n, 1320));
    CHECK(harm(OL, from, n, 1320) > 0.05f * harm(OL, from, n, 440));
    CHECK(rms(OL, from, n) > 0.15f && rms(OL, from, n) < 0.6f);

    /* lo-fi at most: 5 bits, held for 6 samples: the steps show */
    set(COL_LOFI, 1.0f, MOT_OFF, 0, 0, false);
    run(440, 0.5f);
    int changes = 0;
    for (int i = from; i < from + 600; i++) if (OL[i] != OL[i - 1]) changes++;
    printf("lo-fi: %d changes in 600 samples (tone-filtered held steps)\n", changes);
    CHECK(harm(OL, from, n, 440) > 0.2f);
    set(COL_OFF, 0, MOT_OFF, 0, 0, false);
    run(440, 0.5f);
    CHECK(!mixfx_active());
    { float l[N], r[N], x[N]; for (int i = 0; i < N; i++) l[i] = r[i] = x[i] = sinf(0.1f * i); mixfx_process(l, r, N);
      CHECK(!memcmp(l, x, sizeof(x)) && !memcmp(r, x, sizeof(x))); }                    /* off: untouched */

    /* ensemble: left and right differ (width), and it moves */
    set(COL_OFF, 0, MOT_ENSEMBLE, 0.5f, 0.8f, false);
    run(440, 0.3f);
    double dif = 0; for (int i = from; i < from + n; i++) dif += fabs(OL[i] - OR[i]);
    printf("ensemble: mean |L-R| %.4f\n", dif / n);
    CHECK(dif / n > 0.01);

    /* phaser and flanger: the level of a steady tone rises and falls as they sweep */
    for (int t = MOT_PHASER; t <= MOT_FLANGER; t++) {
        set(COL_OFF, 0, t, 0.8f, 1.0f, false);
        run(1000, 0.3f);
        float lo = 1e9f, hi = 0;
        for (int w = 0; w < 40; w++) { float v = rms(OL, from + w * 600, 600); if (v < lo) lo = v; if (v > hi) hi = v; }
        printf("%s: level from %.3f to %.3f\n", t == MOT_PHASER ? "phaser" : "flanger", lo, hi);
        CHECK(hi > 1.5f * lo);
    }

    /* rotary: slow, then fast: the swelling speeds up (count the rises of the level) */
    for (int f = 0; f < 2; f++) {
        set(COL_OFF, 0, MOT_ROTARY, 0.5f, 1.0f, f);
        run(3000, 0.3f); run(3000, 0.3f);                    /* (4 s: up to speed) */
        /* how often the level swells: count crossings of its mean, over 2 s, in 5 ms windows */
        float v[400], mean = 0;
        for (int w = 0; w < 400; w++) { v[w] = rms(OL, w * 240, 240); mean += v[w] / 400; }
        int ups = 0;
        for (int w = 1; w < 400; w++) if (v[w - 1] < mean && v[w] >= mean) ups++;
        printf("rotary %s: %d swells in 2 s\n", f ? "fast" : "slow", ups);
        CHECK(f ? ups >= 10 : ups <= 6);
    }

    /* every change of type fades: no step bigger than the effects themselves make when steady */
    {
        const int order[][2] = { { COL_DRIVE, MOT_PHASER }, { COL_LOFI, MOT_ROTARY }, { COL_OFF, MOT_ENSEMBLE }, { COL_DRIVE, MOT_FLANGER }, { COL_OFF, MOT_OFF } };
        float steady[5];
        for (int k = 0; k < 5; k++) {                       /* each setting's own steps, once settled */
            set(order[k][0], 0.3f, order[k][1], 0.5f, 0.5f, false);
            run(220, 0.3f);
            steady[k] = run(220, 0.3f);
        }
        float before = steady[4], worse = 0;
        for (int k = 0; k < 5; k++) {
            set(order[k][0], 0.3f, order[k][1], 0.5f, 0.5f, false);
            const float s = run(220, 0.3f), allowed = 1.25f * (before > steady[k] ? before : steady[k]);
            if (s / allowed > worse) worse = s / allowed;
            before = steady[k];
        }
        printf("type changes: the largest step is %.2f of the steady effects' own\n", worse);
        CHECK(worse <= 1.0f);
    }
    printf(fails ? "%d failed\n" : "all passed\n", fails);
    return fails != 0;
}
