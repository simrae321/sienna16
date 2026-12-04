/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the macros and effects (step 5), through the synth as the board runs it:
 *   cc -O2 -I../main fx_test.c ../main/synth.c ../main/fm.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c -lm -o fx_test && ./fx_test */
#include "synth.h"
#include "fm.h"
#include "fx.h"
#include "patches.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#define FS 48000
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

static float WL[FS * 12], WR[FS * 12];
static int wn;
static void msg(int st, int a, int b) { midi_msg_t m = { 0, (uint8_t)st, (uint8_t)a, (uint8_t)b }; synth_midi(&m); }
static void run(double secs)                    /* render, keeping what's heard */
{
    static float L[64], R[64];
    for (int k = 0; k < (int)(secs * FS / 64); k++) {
        synth_render(L, R, 64);
        if (wn + 64 <= (int)(sizeof(WL) / sizeof(WL[0]))) { memcpy(WL + wn, L, sizeof(L)); memcpy(WR + wn, R, sizeof(R)); wn += 64; }
    }
}
static void fresh(const uint8_t *patch)         /* a clean start: defaults, silence */
{
    synth_init(FS);
    synth_set(SET_WIDTH, 0);                        /* (mono: these tests compare the two sides) */
    while (!synth_set_patch(patch)) run(1.0 / 750);
    msg(0xB0, 7, 127);
    run(0.5);
    wn = 0;
}
static double rms(const float *x, int a, int n)
{
    double s = 0;
    for (int i = a; i < a + n; i++) s += (double)x[i] * x[i];
    return sqrt(s / n);
}
static double db(double x) { return 20 * log10(x > 1e-12 ? x : 1e-12); }

/* a short click of a note: INIT VOICE, decaying in a few ms */
static void blip(uint8_t *p)
{
    fm_init_voice(p);
    p[fm_op_offset(1, FM_OP_R2)] = 90;
    p[fm_op_offset(1, FM_OP_L2)] = 0;
    p[fm_op_offset(1, FM_OP_L3)] = 0;
}

int main(void)
{
    uint8_t P[FM_VOICE_SIZE];

    /* ---- the settings: defaults, knobs 1-9 by CC, and the change counter */
    fm_init_voice(P);
    fresh(P);
    CHECK(synth_get(SET_BRIGHT) == 64 && synth_get(SET_CHORUS) == 0 && synth_get(SET_REV_TIME) == 60);
    unsigned c = synth_settings_changed();
    /* knobs 1-9: the macros and the width; faders 1-8: the effects */
    static const int ccs[17] = { 74, 71, 76, 77, 93, 18, 19, 16, 17, 73, 75, 79, 72, 80, 81, 82, 83 };
    static const int ids[17] = { SET_BRIGHT, SET_ATTACK, SET_RELEASE, SET_VIBRATO, SET_VIB_SPEED, SET_DECAY, SET_DETUNE, SET_VELOCITY, SET_WIDTH,
                                 SET_CHORUS, SET_CHORUS_RATE, SET_DLY_LEVEL, SET_DLY_TIME, SET_DLY_FB, SET_REV_LEVEL, SET_REV_TIME, SET_REV_TONE };
    for (int k = 0; k < 17; k++) {
        msg(0xB0, ccs[k], 100 + k);
        run(1.0 / 750);
        CHECK(synth_get(ids[k]) == 100 + k);
        CHECK(synth_set_cc(ids[k]) == ccs[k]);
    }
    CHECK(synth_settings_changed() != c);
    char t[32];
    synth_set(SET_DLY_TIME, 90); synth_set_text(SET_DLY_TIME, t, sizeof t); printf("delay time 90: %s\n", t);
    synth_set(SET_REV_TIME, 60); synth_set_text(SET_REV_TIME, t, sizeof t); printf("reverb time 60: %s\n", t);
    synth_set(SET_BRIGHT, 64); synth_set_text(SET_BRIGHT, t, sizeof t); CHECK(!strcmp(t, "as the patch"));

    /* ---- chorus: off, both sides the same; on, they differ, and the level is about the same */
    for (int ch = 0; ch <= 127; ch += 127) {
        fresh(P);
        synth_set(SET_CHORUS, ch);
        msg(0x90, 57, 100);
        run(1.0);
        double diff = 0;
        for (int i = FS / 2; i < wn; i++) diff += fabs(WL[i] - WR[i]);
        diff /= wn - FS / 2;
        double lv = db(rms(WL, FS / 2, FS / 2) / 0.0625 * sqrt(2));
        printf("chorus %3d: sides differ by %.4f on average, level %+.1f dB\n", ch, diff, lv);
        CHECK(ch ? diff > 0.005 : diff == 0);
        CHECK(fabs(lv) < 4);                    /* Amber 16's chorus: the wet on top of most of the dry */
    }

    /* ---- delay: a blip comes back at the delay time, first on the left, then the right */
    {
        blip(P);
        fresh(P);
        synth_set(SET_DLY_LEVEL, 127); synth_set(SET_DLY_TIME, 90); synth_set(SET_DLY_FB, 64);
        synth_set_text(SET_DLY_TIME, t, sizeof t);
        double want = atof(t) / 1000.0;
        run(0.1);
        int start = wn;
        msg(0x90, 69, 100);
        run(0.02);
        msg(0x80, 69, 0);
        run(2.5);
        /* where the echoes are: the loudest 10 ms stretches after the first */
        int bestl = 0, bestr = 0;
        double el = 0, er = 0;
        for (int i = start + (int)(0.05 * FS); i < start + (int)(1.5 * FS); i += 48) {
            double a = rms(WL, i, 480), b = rms(WR, i, 480);
            if (a > el && i - start < (int)(want * 1.5 * FS)) { el = a; bestl = i; }
            if (b > er && i - start > (int)(want * 1.5 * FS)) { er = b; bestr = i; }
        }
        double tl = (bestl - start) / (double)FS, tr = (bestr - start) / (double)FS;
        printf("delay %s: first echo on the left at %.3f s, the next on the right at %.3f s\n", t, tl, tr);
        CHECK(fabs(tl - want) < 0.02 && fabs(tr - 2 * want) < 0.03);
    }

    /* ---- reverb: a blip dies away by 60 dB in about the reverb time */
    for (int rt = 40; rt <= 80; rt += 40) {
        blip(P);
        fresh(P);
        synth_set(SET_REV_LEVEL, 127); synth_set(SET_REV_TIME, rt);
        synth_set_text(SET_REV_TIME, t, sizeof t);
        double want = atof(t);
        msg(0x90, 69, 100);
        run(0.02);
        msg(0x80, 69, 0);
        run(want * 1.2 + 0.5);
        /* the decay's slope from 50 ms windows between -10 and -40 dB below its loudest */
        double top = 0;
        int n50 = FS / 20;
        for (int i = 0; i + n50 < wn; i += n50) { double r = rms(WL, i, n50); if (r > top) top = r; }
        double t10 = -1, t40 = -1;
        for (int i = 0; i + n50 < wn; i += n50) {
            double d = db(rms(WL, i, n50) / top);
            if (t10 < 0 && d < -10 && i > n50 * 2) t10 = (double)i / FS;
            if (t40 < 0 && d < -40 && t10 > 0) t40 = (double)i / FS;
        }
        double rt60 = (t40 - t10) * 2.0;
        printf("reverb %s: dies away by 60 dB in about %.2f s\n", t, rt60);
        CHECK(t40 > 0 && rt60 > want * 0.6 && rt60 < want * 1.4);
    }
    /* turning the reverb down lets what's in it ring on */
    {
        blip(P);
        fresh(P);
        synth_set(SET_REV_LEVEL, 127); synth_set(SET_REV_TIME, 80);
        msg(0x90, 69, 100); run(0.02); msg(0x80, 69, 0);
        run(0.1);
        synth_set(SET_REV_LEVEL, 0);
        int a = wn;
        run(0.5);
        printf("reverb turned down: the tail carries on at %.1f dB\n", db(rms(WL, a + FS / 4, FS / 4)));
        CHECK(rms(WL, a + FS / 4, FS / 4) > 1e-4);
    }

    /* ---- brightness: a modulator's depth, so the upper harmonics, up and down */
    {
        double h[3];
        int v[3] = { 0, 64, 127 };
        fm_init_voice(P);                       /* operator 2 modulating 1, steadily: pi/2 radians */
        P[fm_op_offset(2, FM_OP_OL)] = 75;
        for (int k = 0; k < 3; k++) {
            fresh(P);
            synth_set(SET_BRIGHT, v[k]);
            msg(0x90, 57, 100);
            run(0.3);
            /* the energy above 1 kHz against all of it */
            double hi = 0, all = 0;
            float prev = 0;
            for (int i = FS / 20; i < wn; i++) { float d = WL[i] - prev; prev = WL[i]; hi += (double)d * d; all += (double)WL[i] * WL[i]; }
            h[k] = hi / all;
        }
        printf("brightness 0, 64, 127: upper energy %.4f, %.4f, %.4f\n", h[0], h[1], h[2]);
        CHECK(h[0] < h[1] * 0.7 && h[2] > h[1] * 1.3);
    }

    /* ---- attack and release: 12 steps slower or faster is 8 times the time */
    {
        fm_init_voice(P);
        P[fm_op_offset(1, FM_OP_R1)] = 60;
        P[fm_op_offset(1, FM_OP_R4)] = 60;
        double ta[2], tr[2];
        int v[2] = { 64, 32 };
        for (int k = 0; k < 2; k++) {
            fresh(P);
            synth_set(SET_ATTACK, v[k]);
            synth_set(SET_RELEASE, v[k] == 64 ? 64 : 127);   /* 64, then 127: 12 steps faster */
            msg(0x90, 69, 100);
            run(3.0);
            int i = 0;
            while (i < wn && rms(WL, i, 480) < 0.0625 * 0.707 * 0.5) i += 48;
            ta[k] = (double)i / FS;
            int off = wn;
            msg(0x80, 69, 0);
            run(3.0);
            i = off;
            while (i < wn - 480 && rms(WL, i, 480) > 0.0625 * 0.707 * 0.01) i += 48;
            tr[k] = (double)(i - off) / FS;
        }
        printf("attack 64 -> 32: %.3f s -> %.3f s (x%.1f, expected x8); release 64 -> 127: %.3f s -> %.3f s (x%.2f, expected x0.125)\n",
               ta[0], ta[1], ta[1] / ta[0], tr[0], tr[1], tr[1] / tr[0]);
        CHECK(fabs(ta[1] / ta[0] / 8 - 1) < 0.25 && fabs(tr[1] / tr[0] * 8 - 1) < 0.25);
    }

    /* ---- decay: 7 quarter-octave steps slower is 2^(7/4) = 3.36 times as long to die away (stage 2) */
    {
        fm_init_voice(P);
        P[fm_op_offset(1, FM_OP_R2)] = 60;
        P[fm_op_offset(1, FM_OP_L2)] = 0;
        P[fm_op_offset(1, FM_OP_L3)] = 0;
        double td[2];
        int v[2] = { 64, 43 };                      /* 43: 21 below the centre: 21 * 24 / 64 = 7 steps */
        for (int k = 0; k < 2; k++) {
            fresh(P);
            synth_set(SET_DECAY, v[k]);
            msg(0x90, 69, 100);
            run(6.0);
            int i = 4800;
            while (i < wn - 480 && rms(WL, i, 480) > 0.0625 * 0.707 * 0.01) i += 48;
            td[k] = (double)i / FS;
            msg(0x80, 69, 0);
        }
        printf("decay 64 -> 43: %.3f s -> %.3f s (x%.2f, expected x3.36)\n", td[0], td[1], td[1] / td[0]);
        CHECK(fabs(td[1] / td[0] / 3.36 - 1) < 0.1);
    }

    /* ---- vibrato: the macro bends a plain sine by up to 60 cents either way, at the LFO's speed,
     * which the Vibrato speed macro doubles */
    {
        double cents[2], rate[2];
        for (int k = 0; k < 2; k++) {
            fm_init_voice(P);
            P[FM_LPMS] = 0;                         /* the patch itself: no vibrato at all */
            fresh(P);
            synth_set(SET_VIBRATO, 127);
            synth_set(SET_VIB_SPEED, k ? 96 : 64);
            msg(0x90, 69, 100);
            run(4.0);
            /* the period of each cycle, from upward zero crossings (interpolated) */
            static double per[4000];
            int np = 0;
            double last = -1;
            for (int i = FS / 2; i < wn && np < 4000; i++)
                if (WL[i - 1] < 0 && WL[i] >= 0) {
                    double t = (i - 1) + WL[i - 1] / (WL[i - 1] - WL[i]);
                    if (last >= 0) per[np++] = t - last;
                    last = t;
                }
            double lo = 1e9, hi = 0, mean = 0;
            for (int i = 0; i < np; i++) { if (per[i] < lo) lo = per[i]; if (per[i] > hi) hi = per[i]; mean += per[i]; }
            mean /= np;
            cents[k] = 1200 * log2(hi / lo) / 2;
            int crossings = 0;                      /* how often the period swings through its mean */
            for (int i = 1; i < np; i++) if ((per[i - 1] - mean) * (per[i] - mean) < 0) crossings++;
            rate[k] = crossings / 2.0 / (np * mean / FS);
            msg(0x80, 69, 0);
        }
        printf("vibrato 127: +-%.0f cents (expected about 60); speed 64 -> 96: %.2f Hz -> %.2f Hz (x%.2f, expected x2)\n",
               cents[0], rate[0], rate[1], rate[1] / rate[0]);
        CHECK(cents[0] > 50 && cents[0] < 70);
        CHECK(fabs(rate[1] / rate[0] / 2 - 1) < 0.2);
    }

    /* ---- detune: two carriers in unison (algorithm 32) beat when the operators are pulled apart */
    {
        double swing[2];
        for (int k = 0; k < 2; k++) {
            fm_init_voice(P);
            P[FM_ALG] = 31;
            P[fm_op_offset(2, FM_OP_OL)] = 99;
            fresh(P);
            synth_set(SET_DETUNE, k ? 127 : 0);
            msg(0x90, 69, 100);
            run(2.0);
            double lo = 1e9, hi = 0;
            for (int i = FS / 2; i + 960 < wn; i += 480) { double r = rms(WL, i, 960); if (r < lo) lo = r; if (r > hi) hi = r; }
            swing[k] = hi / (lo + 1e-9);
            msg(0x80, 69, 0);
        }
        printf("detune off -> 127: two carriers' level swings x%.2f -> x%.1f\n", swing[0], swing[1]);
        CHECK(swing[0] < 1.05 && swing[1] > 4);
    }

    /* ---- velocity: none, every note the same; as the patch; double, soft notes softer still */
    {
        double ratio[3];
        int v[3] = { 0, 64, 127 };
        for (int k = 0; k < 3; k++) {
            fm_init_voice(P);
            P[fm_op_offset(1, FM_OP_KVS)] = 4;
            double lv[2];
            for (int h = 0; h < 2; h++) {
                fresh(P);
                synth_set(SET_VELOCITY, v[k]);
                msg(0x90, 69, h ? 127 : 40);
                run(0.5);
                lv[h] = rms(WL, FS / 4, FS / 4);
                msg(0x80, 69, 0);
            }
            ratio[k] = db(lv[1]) - db(lv[0]);
        }
        printf("velocity 0, 64, 127: hard over soft %.1f dB, %.1f dB, %.1f dB\n", ratio[0], ratio[1], ratio[2]);
        CHECK(fabs(ratio[0]) < 0.1 && ratio[1] > 3 && fabs(ratio[2] / ratio[1] - 2) < 0.2);
    }

    /* ---- the click guard: on (as it starts), INIT VOICE takes at least 3 ms to reach full and to
     * stop; off, it's as the DX7: under a millisecond to start */
    for (int on = 1; on >= 0; on--) {
        fm_init_voice(P);
        fresh(P);
        CHECK(synth_get(SET_CLICK_GUARD) == 127);
        synth_set(SET_CLICK_GUARD, on ? 127 : 0);
        run(0.01);
        int a = wn;
        msg(0x90, 93, 100);
        run(0.1);
        /* A6 (1760 Hz): the envelope from the peak of each 32 samples (a cycle is 27) */
        float full = 0;
        for (int i = a; i < wn; i++) if (fabsf(WL[i]) > full) full = fabsf(WL[i]);
        int s0 = a; while (s0 < wn && fabsf(WL[s0]) < full * 0.001f) s0++;
        int s1 = s0; while (s1 < wn - 32) { float pk = 0; for (int i = s1; i < s1 + 32; i++) if (fabsf(WL[i]) > pk) pk = fabsf(WL[i]); if (pk > full * 0.95f) break; s1 += 4; }
        int off = wn;
        msg(0x80, 93, 0);
        run(0.1);
        int e0 = off; while (e0 < wn - 32) { float pk = 0; for (int i = e0; i < e0 + 32; i++) if (fabsf(WL[i]) > pk) pk = fabsf(WL[i]); if (pk < full * 0.95f) break; e0 += 4; }
        int e1 = e0; while (e1 < wn - 32) { float pk = 0; for (int i = e1; i < e1 + 32; i++) if (fabsf(WL[i]) > pk) pk = fabsf(WL[i]); if (pk < full * 0.5f) break; e1 += 4; }
        double up = (s1 + 32 - s0) * 1000.0 / FS, down = (e1 - e0) * 1000.0 / FS;
        printf("click guard %s: INIT VOICE up to full in %.1f ms; on release, down by half in %.1f ms\n", on ? "on " : "off", up, down);
        if (on) CHECK(up >= 2.9 && down >= 1.2);
        else CHECK(up < 2.0 && down < 0.8);
    }
    /* the guard leaves slow envelopes alone: a slow attack takes as long with it as without */
    {
        double t[2];
        for (int on = 0; on < 2; on++) {
            fm_init_voice(P);
            P[fm_op_offset(1, FM_OP_R1)] = 60;
            fresh(P);
            synth_set(SET_CLICK_GUARD, on ? 127 : 0);
            msg(0x90, 69, 100);
            run(0.5);
            int i = 0;
            while (i < wn && rms(WL, i, 480) < 0.0625 * 0.707 * 0.5) i += 48;
            t[on] = (double)i / FS;
            msg(0x80, 69, 0);
            run(0.2);
        }
        printf("a slower attack: %.3f s without the guard, %.3f s with it\n", t[0], t[1]);
        CHECK(fabs(t[0] - t[1]) < 0.002);
    }

    /* ---- everything up and 16 loud notes: never over the limiter's ceiling, and finite */
    {
        fm_init_voice(P);
        P[FM_ALG] = 31;
        for (int op = 1; op <= 6; op++) P[fm_op_offset(op, FM_OP_OL)] = 99;
        fresh(P);
        for (int i = 0; i < SET_COUNT; i++) synth_set(i, 127);
        for (int k = 0; k < 16; k++) msg(0x90, 40 + 3 * k, 127);
        run(3);
        float pk = 0;
        bool ok = true;
        for (int i = 0; i < wn; i++) { if (!isfinite(WL[i]) || !isfinite(WR[i])) ok = false; if (fabsf(WL[i]) > pk) pk = fabsf(WL[i]); if (fabsf(WR[i]) > pk) pk = fabsf(WR[i]); }
        printf("all the effects up, 16 loud notes: peak %.3f\n", pk);
        CHECK(ok && pk <= 0.8901f);
    }

    /* ---- what the effects cost on their own (here, on the PC), with everything on */
    {
        static float in[FX_MAX_BLOCK], d[FX_MAX_BLOCK], r[FX_MAX_BLOCK], L[FX_MAX_BLOCK], R[FX_MAX_BLOCK];
        fx_params_t p = { 0.6f, 0.5f, 0.4f, 0.5f, 0.5f, 3.0f, 5000.0f, 0.5f };
        fx_set(0, &p);
        double best = 1e9;
        for (int rep = 0; rep < 3; rep++) {
            clock_t a = clock();
            for (int k = 0; k < FS * 10 / FX_MAX_BLOCK; k++) {
                for (int i = 0; i < FX_MAX_BLOCK; i++) { in[i] = (float)rand() / RAND_MAX - 0.5f; d[i] = r[i] = in[i] * 0.5f; }
                const fx_in_t x = { in, NULL, NULL, d, r };
                fx_process(&x, 1, L, R, FX_MAX_BLOCK);
            }
            double s = (double)(clock() - a) / CLOCKS_PER_SEC / 10;
            if (s < best) best = s;
        }
        printf("the effects alone: %.2f %% of a PC core\n", best * 100);
    }

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
