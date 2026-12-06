/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the FM voice (step 2), against theory and the DX7's published behaviour:
 *   cc -O2 -I../main fm_test.c ../main/fm.c ../main/patches.c ../main/synth.c ../main/fx.c ../main/looper.c ../main/steps.c -lm -o fm_test && ./fm_test
 * It also writes patches.wav: each built-in sound in turn, a chord and a run of notes. */
#include "fm.h"
#include "patches.h"
#include "synth.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define FS 48000
#define SECS(s) ((int)((s) * FS / FM_BLOCK))

static uint8_t P[FM_VOICE_SIZE];
static fm_voice_t V;
static float buf[FS * 4];

/* a patch with only the operators given sounding: alg (1..32), each at level ol[k], ratio fc[k] */
static void make(int alg, int fb, const int ol[6], const int fc[6])
{
    fm_init_voice(P);
    P[FM_ALG] = (uint8_t)(alg - 1);
    P[FM_FB] = (uint8_t)fb;
    for (int op = 1; op <= 6; op++) {
        P[fm_op_offset(op, FM_OP_OL)] = (uint8_t)ol[op - 1];
        P[fm_op_offset(op, FM_OP_FC)] = (uint8_t)fc[op - 1];
    }
}
static void opset(int op, int p, int v) { P[fm_op_offset(op, p)] = (uint8_t)v; }

/* play a note and render blocks into buf (from the start) */
static int play_vel(int note, int vel, int blocks)
{
    memset(&V, 0, sizeof(V));
    fm_lfo_patch(P);                            /* as the synth does when a patch is chosen */
    fm_voice_on(&V, P, note, vel);
    memset(buf, 0, sizeof(buf));
    int b;
    for (b = 0; b < blocks && b * FM_BLOCK < (int)(sizeof(buf) / sizeof(buf[0])); b++) {
        fm_lfo_block();
        fm_voice_render(&V, buf + b * FM_BLOCK);
    }
    return b * FM_BLOCK;
}
static int play(int note, int blocks) { return play_vel(note, 100, blocks); }

/* the frequency over a stretch, from the zero crossings in it */
static double freq_at(double t, double len)
{
    int a = (int)(t * FS), n = (int)(len * FS);
    if (a < 1) a = 1;
    int first = -1, last = -1, z = 0;
    for (int i = a; i < a + n; i++)
        if (buf[i - 1] < 0 && buf[i] >= 0) { z++; if (first < 0) first = i; last = i; }
    return z > 1 ? (double)(z - 1) * FS / (last - first) : 0;
}
static double db(double x) { return 20 * log10(x); }

/* the amplitude of the component at hz, over n samples from start (a whole number of cycles is best) */
static double amp_at(const float *x, int n, double hz)
{
    double re = 0, im = 0;
    for (int i = 0; i < n; i++) {
        double w = 0.5 - 0.5 * cos(2 * M_PI * i / n);   /* Hann: its gain is 0.5 */
        re += x[i] * w * cos(2 * M_PI * hz * i / FS);
        im += x[i] * w * sin(2 * M_PI * hz * i / FS);
    }
    return 2 * sqrt(re * re + im * im) / n / 0.5;
}

static double zc_freq(const float *x, int n)
{
    int z = 0, first = -1, last = -1;
    for (int i = 1; i < n; i++)
        if (x[i - 1] < 0 && x[i] >= 0) { z++; if (first < 0) first = i; last = i; }
    return z > 1 ? (double)(z - 1) * FS / (last - first) : 0;
}

static float peak(const float *x, int n)
{
    float p = 0;
    for (int i = 0; i < n; i++) { if (!isfinite(x[i])) return 1e9f; if (fabsf(x[i]) > p) p = fabsf(x[i]); }
    return p;
}

int main(void)
{
    fm_init(FS);
    const int one[6] = { 99, 0, 0, 0, 0, 0 }, r1[6] = { 1, 1, 1, 1, 1, 1 };

    /* ---- the output level curve: 0.75 dB a step from 20 up */
    CHECK(fm_scale_level(99) == 127 && fm_scale_level(20) == 48 && fm_scale_level(19) == 46 && fm_scale_level(0) == 0);

    /* ---- INIT VOICE: a sine at the note's pitch, a carrier at full level */
    fm_init_voice(P);
    char nm[16];
    fm_patch_name(P, nm, sizeof nm);
    CHECK(!strcmp(nm, "INIT VOICE"));
    int n = play(69, SECS(1));
    double f = zc_freq(buf + FS / 10, n - FS / 10);
    float pk = peak(buf + FS / 10, n - FS / 10);
    printf("INIT VOICE at A4: %.2f Hz, peak %.4f (expected 440, %.4f)\n", f, pk, 2 * FM_CARRIER_GAIN);
    CHECK(fabs(f - 440) < 0.2);
    CHECK(fabsf(pk - 2 * FM_CARRIER_GAIN) < 0.001f);

    /* ---- frequencies: ratios, fine, fixed, transpose, detune */
    struct { int fc, ff, mode, note; double hz; } fr[] = {
        { 0, 0, 0, 69, 220 }, { 2, 0, 0, 69, 880 }, { 1, 50, 0, 69, 660 }, { 3, 17, 0, 57, 220 * 3 * 1.17 },
        { 2, 0, 1, 69, 100 }, { 2, 0, 1, 40, 100 }, { 3, 0, 1, 69, 1000 }, { 1, 30, 1, 60, 10 * pow(10, 0.3) },
    };
    for (unsigned i = 0; i < sizeof fr / sizeof fr[0]; i++) {
        make(1, 0, one, r1);
        opset(1, FM_OP_FC, fr[i].fc); opset(1, FM_OP_FF, fr[i].ff); opset(1, FM_OP_MODE, fr[i].mode);
        n = play(fr[i].note, SECS(2));
        f = zc_freq(buf + FS / 10, n - FS / 10);
        printf("  coarse %2d fine %2d %s note %d: %.2f Hz (expected %.2f)\n", fr[i].fc, fr[i].ff, fr[i].mode ? "fixed" : "ratio", fr[i].note, f, fr[i].hz);
        CHECK(fabs(f / fr[i].hz - 1) < 0.001);
    }
    make(1, 0, one, r1);
    P[FM_TRNSP] = 36;                           /* up an octave */
    n = play(69, SECS(1));
    CHECK(fabs(zc_freq(buf + 4800, n - 4800) - 880) < 0.5);
    for (int note = 33; note <= 93; note += 30) {
        make(1, 0, one, r1);
        opset(1, FM_OP_DET, 14);
        n = play(note, SECS(2));
        double base = 440 * pow(2, (note - 69) / 12.0), cents = 1200 * log2(zc_freq(buf + 4800, n - 4800) / base);
        printf("  detune +7 at note %d: %+.2f cents\n", note, cents);
        CHECK(cents > 1.0 && cents < 25);       /* wider for lower notes */
    }

    /* ---- modulation depth: two operators, the modulator at levels 91 and 99 (2 pi and 4 pi
     * radians). Carrier at 20x, modulator at 1x: the sidebands at (20 +- k) f are J_k(beta) (the
     * carrier high enough that sidebands folded back below zero are too small to matter). */
    for (int lv = 91; lv <= 99; lv += 8) {
        const int ol[6] = { 99, lv, 0, 0, 0, 0 }, fc[6] = { 20, 1, 1, 1, 1, 1 };
        make(1, 0, ol, fc);
        n = play(33, SECS(1.2));                /* A1: 55 Hz; 0.4 s from 0.6 s is 22 cycles */
        const float *x = buf + (int)(0.6 * FS);
        int len = (int)(0.4 * FS);
        double beta = 2 * M_PI * pow(2, (lv - 91) / 8.0), worst = 0;
        printf("modulator at %d: beta %.3f rad\n", lv, beta);
        for (int k = -6; k <= 6; k++) {
            double got = amp_at(x, len, 55.0 * (20 + k)) / (2 * FM_CARRIER_GAIN);
            double want = fabs(jn(abs(k), beta));
            printf("   sideband %+d: %.4f (Bessel %.4f)\n", k, got, want);
            if (fabs(got - want) > worst) worst = fabs(got - want);
        }
        CHECK(worst < 0.01);
    }

    /* ---- envelopes: a carrier decaying from L1 99 to L2 0 at rate 35 falls 48 dB (8 doublings,
     * 2048 steps) in 2048 / rate seconds; rate scaling speeds it up for higher notes */
    for (int rs = 0; rs <= 7; rs += 7) {
        make(1, 0, one, r1);
        opset(1, FM_OP_R2, 35); opset(1, FM_OP_L2, 0); opset(1, FM_OP_L3, 0); opset(1, FM_OP_RS, rs);
        int note = 84;
        n = play(note, SECS(4));
        int start = -1, end = -1;               /* where it leaves the top, and where it's 48 dB down */
        float top = 2 * FM_CARRIER_GAIN;
        for (int b = 0; b * FM_BLOCK < n; b++) {
            float p = peak(buf + b * FM_BLOCK, FM_BLOCK);
            if (start < 0 && b > 2 && p < top * 0.999f) start = b;
            if (end < 0 && start >= 0 && p < top * powf(10, -48 / 20.0f)) end = b;
        }
        int x = note / 3 - 7;
        double want = 2048.0 / fm_rate_per_s(35, (rs * x) >> 3), got = (end - start) * (double)FM_BLOCK / FS;
        printf("decay at rate 35, rate scaling %d: 48 dB in %.3f s (expected %.3f)\n", rs, got, want);
        CHECK(fabs(got / want - 1) < 0.05);
    }
    /* the attack: rate 99 reaches the top within a few ms; rate 40 takes much longer */
    for (int r = 40; r <= 99; r += 59) {
        make(1, 0, one, r1);
        opset(1, FM_OP_R1, r);
        n = play(60, SECS(3));
        int b;
        for (b = 0; b * FM_BLOCK < n; b++) if (peak(buf + b * FM_BLOCK, FM_BLOCK) > 0.95f * 2 * FM_CARRIER_GAIN) break;
        printf("attack at rate %d: %.1f ms to the top\n", r, b * 1000.0 * FM_BLOCK / FS);
        CHECK(r == 99 ? b * FM_BLOCK < FS * 0.005 : b * FM_BLOCK > FS * 0.1);
    }
    /* the release ends the voice; a release to level 0 at rate 99 is quick */
    make(1, 0, one, r1);
    memset(&V, 0, sizeof(V));
    fm_voice_on(&V, P, 60, 100);
    for (int b = 0; b < 100; b++) fm_voice_render(&V, buf);
    fm_voice_off(&V);
    int b;
    for (b = 0; b < SECS(1) && V.active; b++) { memset(buf, 0, FM_BLOCK * sizeof(float)); fm_voice_render(&V, buf); }
    printf("release at rate 99: ended after %.1f ms\n", b * 1000.0 * FM_BLOCK / FS);
    CHECK(!V.active && b * FM_BLOCK < FS * 0.05);


    /* ---- velocity: no sensitivity, no change; sensitivity 7, the DX7's curve */
    {
        make(1, 0, one, r1);
        opset(1, FM_OP_L1, 99); opset(1, FM_OP_OL, 90);
        n = play_vel(60, 20, SECS(0.3)); float quiet = peak(buf + 4800, n - 4800);
        n = play_vel(60, 127, SECS(0.3)); float loud = peak(buf + 4800, n - 4800);
        CHECK(fabsf(loud - quiet) < 1e-4f);
        opset(1, FM_OP_KVS, 7);
        for (int vel = 32; vel <= 127; vel += 95) {
            n = play_vel(60, vel, SECS(0.3));
            double got = db(peak(buf + 4800, n - 4800) / loud);
            double want = fm_velocity_offset(vel, 7) / 256.0 * 6.0206;
            printf("velocity %3d, sensitivity 7: %+.2f dB (expected %+.2f)\n", vel, got, want);
            CHECK(fabs(got - want) < 0.15);
        }
    }

    /* ---- keyboard level scaling: -LIN to the left, +EXP to the right, of the break point C3 */
    {
        make(1, 0, one, r1);
        opset(1, FM_OP_OL, 80); opset(1, FM_OP_BP, 39);
        opset(1, FM_OP_LD, 99); opset(1, FM_OP_LC, 0); opset(1, FM_OP_RD, 60); opset(1, FM_OP_RC, 2);
        n = play(60, SECS(0.3)); float mid = peak(buf + 4800, n - 4800);
        CHECK(fm_level_scaling(P + fm_op_offset(1, 0), 60) == 0);
        for (int note = 36; note <= 96; note += 60) {
            n = play(note, SECS(0.3));
            double got = db(peak(buf + 4800, n - 4800) / mid);
            double want = fm_level_scaling(P + fm_op_offset(1, 0), note) * 0.75;   /* 0.75 dB a step */
            printf("level scaling at note %d: %+.2f dB (expected %+.2f)\n", note, got, want);
            CHECK(fabs(got - want) < 0.15);
            CHECK(note < 60 ? got < -5 : got > 5);
        }
    }

    /* ---- the LFO: vibrato at the published speed and depth (sine, speed 35, depth 99, sensitivity 7) */
    {
        make(1, 0, one, r1);
        P[FM_LFS] = 35; P[FM_LFW] = 4; P[FM_LPMD] = 99; P[FM_LPMS] = 7; P[FM_LFD] = 0;
        n = play(69, SECS(3));
        double lo = 1e9, hi = 0;
        int ups = 0; double prev = 0;
        for (double t = 0.1; t < 2.9; t += 0.01) {     /* the pitch every 10 ms, over 2.8 s */
            double f = freq_at(t, 0.012);
            if (f < lo) lo = f;
            if (f > hi) hi = f;
            if (prev && prev < 440 && f >= 440) ups++;
            prev = f;
        }
        double rate = ups / 2.8, swing = 1200 * log2(hi / 440);
        printf("vibrato: %.2f Hz (expected %.2f), up to %+.0f cents (expected about %+.0f)\n",
               rate, fm_lfo_hz(35), swing, 1200 * 127.0 * 255 * 0.5 / 32768);
        CHECK(fabs(rate - fm_lfo_hz(35)) < 0.4);
        CHECK(fabs(swing - 1200 * 127.0 * 255 * 0.5 / 32768) < 40);
        CHECK(fabs(1200 * log2(lo / 440) + swing) < 40);              /* as far down as up */
    }
    /* the LFO's speeds, as published: about 0.06 Hz at 0, 5.8 at 35, 24 at 99 */
    printf("LFO speeds: %.3f, %.2f, %.2f Hz\n", fm_lfo_hz(0), fm_lfo_hz(35), fm_lfo_hz(99));
    CHECK(fabsf(fm_lfo_hz(0) - 0.0645f) < 0.002f && fabsf(fm_lfo_hz(35) - 5.81f) < 0.05f && fabsf(fm_lfo_hz(99) - 23.9f) < 0.2f);
    /* the delay: none at first, then the vibrato fades in */
    {
        make(1, 0, one, r1);
        P[FM_LFS] = 35; P[FM_LFW] = 4; P[FM_LPMD] = 99; P[FM_LPMS] = 7; P[FM_LFD] = 70;
        n = play(69, SECS(3));
        double early = 0, late = 0;
        for (double t = 0.05; t < 0.6; t += 0.01) { double d = fabs(1200 * log2(freq_at(t, 0.012) / 440)); if (d > early) early = d; }
        for (double t = 2.0; t < 2.9; t += 0.01) { double d = fabs(1200 * log2(freq_at(t, 0.012) / 440)); if (d > late) late = d; }
        printf("LFO delay 70: %.1f cents at first, %.0f cents after 2 s\n", early, late);
        CHECK(early < 3 && late > 400);
    }
    /* the mod wheel: vibrato with no depth in the patch, at the voice's sensitivity */
    {
        make(1, 0, one, r1);
        P[FM_LFW] = 4; P[FM_LPMD] = 0; P[FM_LPMS] = 3;
        fm_lfo_wheel(127);
        n = play(69, SECS(2));
        fm_lfo_wheel(0);
        double hi = 0;
        for (double t = 0.1; t < 1.9; t += 0.01) { double f = freq_at(t, 0.012); if (f > hi) hi = f; }
        double want = 1200 * 127.0 * 33 * 0.5 / 32768;
        printf("mod wheel up, sensitivity 3: up to %+.1f cents (expected about %+.1f)\n", 1200 * log2(hi / 440), want);
        CHECK(fabs(1200 * log2(hi / 440) - want) < 8);
    }
    /* tremolo: an operator with AMS 3 at full depth swings about 48 dB; with AMS 0, not at all */
    for (int ams = 0; ams <= 3; ams += 3) {
        make(1, 0, one, r1);
        P[FM_LFS] = 20; P[FM_LFW] = 4; P[FM_LAMD] = 99; P[FM_LFD] = 0;
        opset(1, FM_OP_AMS, ams);
        n = play(69, SECS(2.5));
        float lo = 1, hi = 0;
        for (int b = SECS(0.2); b < SECS(2.4); b += 2) {
            float p = peak(buf + b * FM_BLOCK, FM_BLOCK * 2);
            if (p < lo) lo = p;
            if (p > hi) hi = p;
        }
        printf("tremolo, AMS %d: swings %.1f dB\n", ams, db(hi / (lo > 0 ? lo : 1e-9f)));
        if (ams) CHECK(db(hi / lo) > 40 && db(hi / lo) < 56);
        else CHECK(db(hi / lo) < 0.1);
    }

    /* ---- the pitch envelope: up 0.75 octave while held (levels 74), back down on release */
    {
        make(1, 0, one, r1);
        for (int k = 0; k < 4; k++) P[FM_PR1 + k] = 99;
        P[FM_PL1] = P[FM_PL1 + 1] = P[FM_PL1 + 2] = 74; P[FM_PL1 + 3] = 50;
        opset(1, FM_OP_R4, 30);                 /* a slow release, to hear the pitch come back */
        CHECK(fabsf(fm_penv_octaves(74) - 0.75f) < 1e-6f && fm_penv_octaves(50) == 0.0f);
        memset(&V, 0, sizeof(V));
        fm_lfo_patch(P);
        fm_voice_on(&V, P, 69, 100);
        memset(buf, 0, sizeof(buf));
        for (int k = 0; k < SECS(1); k++) { fm_lfo_block(); fm_voice_render(&V, buf + k * FM_BLOCK); }
        fm_voice_off(&V);
        for (int k = SECS(1); k < SECS(2); k++) { fm_lfo_block(); fm_voice_render(&V, buf + k * FM_BLOCK); }
        double held = freq_at(0.5, 0.4), after = freq_at(1.5, 0.4);
        printf("pitch envelope: %.1f Hz held (expected %.1f), %.1f Hz after release (expected 440)\n", held, 440 * pow(2, 0.75), after);
        CHECK(fabs(held - 440 * pow(2, 0.75)) < 1 && fabs(after - 440) < 1);
    }
    /* its speed: rate 50 moves 41 / 21.3 octaves a second, so half way to 0.75 octave in 0.195 s */
    {
        make(1, 0, one, r1);
        P[FM_PR1] = 50; P[FM_PL1] = P[FM_PL1 + 1] = P[FM_PL1 + 2] = 74; P[FM_PL1 + 3] = 50;
        n = play(69, SECS(1));
        double f = freq_at(0.19, 0.01), want = 440 * pow(2, 0.375);
        printf("pitch envelope rate 50: %.1f Hz at 0.195 s (expected about %.1f)\n", f, want);
        CHECK(fabs(f / want - 1) < 0.02);
    }
    /* fixed-frequency operators stay put: no pitch envelope, no vibrato */
    {
        make(1, 0, one, r1);
        opset(1, FM_OP_MODE, 1); opset(1, FM_OP_FC, 2);
        P[FM_PL1] = P[FM_PL1 + 1] = P[FM_PL1 + 2] = 74; P[FM_LPMD] = 99; P[FM_LPMS] = 7; P[FM_LFW] = 4;
        n = play(69, SECS(1));
        double f = freq_at(0.2, 0.7);
        printf("fixed 100 Hz with the pitch envelope and vibrato on: %.2f Hz\n", f);
        CHECK(fabs(f - 100) < 0.05);
    }

    /* ---- the algorithms: carriers as on the DX7's chart; every operator either a carrier or
     * modulating another; and, sounding alone, a carrier is heard and a modulator isn't */
    static const int carriers[32] = { 2, 2, 2, 2, 3, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 3, 3, 4, 4, 4, 5, 5, 3, 3, 3, 4, 4, 5, 6 };
    for (int a = 0; a < 32; a++) {
        int c = 0;
        for (int op = 1; op <= 6; op++) {
            c += fm_alg_carrier(a, op);
            bool modulates = false;
            for (int t = 1; t <= 6; t++) if (fm_alg_mods(a, t) & (1u << (op - 1))) { modulates = true; CHECK(op > t); }
            if (fm_alg_carrier(a, op) == modulates) { printf("FAIL: algorithm %d operator %d\n", a + 1, op); fails++; }
            int ol[6] = { 0, 0, 0, 0, 0, 0 };
            ol[op - 1] = 99;
            make(a + 1, 0, ol, r1);
            n = play(60, 40);
            if ((peak(buf, n) > 0.01f) != fm_alg_carrier(a, op)) { printf("FAIL: algorithm %d operator %d alone\n", a + 1, op); fails++; }
        }
        if (c != carriers[a]) { printf("FAIL: algorithm %d has %d carriers\n", a + 1, c); fails++; }
        /* and each modulator, at a different ratio, changes what its carrier sounds like */
        for (int t = 1; t <= 6; t++) {
            if (!fm_alg_carrier(a, t)) continue;
            for (int m = t + 1; m <= 6; m++) {
                if (!(fm_alg_mods(a, t) & (1u << (m - 1)))) continue;
                int ol[6] = { 0 }, fc[6] = { 1, 1, 1, 1, 1, 1 };
                ol[t - 1] = 99; ol[m - 1] = 75; fc[m - 1] = 3;     /* index pi/2: J1 0.57 */
                make(a + 1, 0, ol, fc);
                n = play(57, SECS(0.5));        /* A3, 220 Hz: sidebands at 4x and 2x */
                double side = amp_at(buf + 4800, 19200, 880);
                if (side < 0.005) { printf("FAIL: algorithm %d: %d doesn't modulate %d\n", a + 1, m, t); fails++; }
            }
        }
    }
    printf("32 algorithms checked\n");

    /* ---- feedback: on a lone operator 6 (algorithm 32), more feedback, more harmonics */
    double last = -1;
    for (int fb = 0; fb <= 7; fb++) {
        const int ol[6] = { 0, 0, 0, 0, 0, 99 };
        make(32, fb, ol, r1);
        n = play(57, SECS(0.5));
        double h2 = amp_at(buf + 4800, 19200, 440) / amp_at(buf + 4800, 19200, 220);
        printf("  feedback %d: 2nd harmonic %.3f of the 1st\n", fb, h2);
        if (fb == 0) CHECK(h2 < 0.001);
        else if (fb <= 5) CHECK(h2 > last);
        last = h2;
        CHECK(peak(buf, n) < 1);
    }
    /* algorithm 4's loop (4 -> 6 -> 5 -> 4) and 6's (5 -> 6 -> 5): feedback changes the sound */
    for (int a = 4; a <= 6; a += 2) {
        double h[2];
        for (int fb = 0; fb <= 7; fb += 7) {
            const int ol[6] = { 0, 0, 0, a == 4 ? 99 : 0, a == 4 ? 80 : 99, 80 };
            make(a, fb, ol, r1);
            n = play(57, SECS(0.5));
            h[fb ? 1 : 0] = amp_at(buf + 4800, 19200, 660);
            CHECK(peak(buf, n) < 1);
        }
        printf("algorithm %d's feedback loop: 3rd harmonic %.4f without, %.4f with\n", a, h[0], h[1]);
        CHECK(fabs(h[1] - h[0]) > 0.002);
    }

    /* ---- anything at all: random patches never blow up */
    srand(7);
    float worst = 0;
    for (int t = 0; t < 200; t++) {
        fm_init_voice(P);
        for (int op = 1; op <= 6; op++) {
            for (int k = 0; k < 8; k++) opset(op, FM_OP_R1 + k, rand() % 100);
            opset(op, FM_OP_OL, 50 + rand() % 50); opset(op, FM_OP_L1, 99); opset(op, FM_OP_FC, rand() % 32); opset(op, FM_OP_FF, rand() % 100);
            opset(op, FM_OP_DET, rand() % 15); opset(op, FM_OP_RS, rand() % 8); opset(op, FM_OP_MODE, rand() % 2);
        }
        P[FM_ALG] = (uint8_t)(rand() % 32); P[FM_FB] = (uint8_t)(rand() % 8);
        n = play(24 + rand() % 80, SECS(0.3));
        float p = peak(buf, n);
        if (p > worst) worst = p;
    }
    printf("200 random patches: loudest %.3f (at most %.3f)\n", worst, 12 * FM_CARRIER_GAIN);
    CHECK(worst <= 12 * FM_CARRIER_GAIN);

    /* ---- the built-in sounds: each plays, and is neither silent nor too loud on its own */
    for (int i = 0; i < patches_count(); i++) {
        patches_get(i, P);
        fm_patch_name(P, nm, sizeof nm);
        n = play(60, SECS(1));
        float p = peak(buf, n);
        printf("  %-10s algorithm %2d: peak %.3f\n", nm, P[FM_ALG] + 1, p);
        CHECK(p > 0.02f && p < 0.5f);
    }

    /* ---- the synth: 16 voices, the pedal, and patches changed while notes sound */
    synth_init(FS);
    static float L[64], R[64];
    patches_get(0, P);
    CHECK(synth_set_patch(P));
    CHECK(!synth_set_patch(P));                 /* not taken up yet */
    synth_render(L, R, 64);
    CHECK(synth_set_patch(P));
    synth_render(L, R, 64);
    midi_msg_t m = { 0, 0x90, 60, 100 };
    for (int k = 0; k < 20; k++) { m.d1 = (uint8_t)(48 + k); synth_midi(&m); }
    synth_render(L, R, 64);
    CHECK(synth_active_voices() == 16);
    m.status = 0xB0; m.d1 = 123; m.d2 = 0; synth_midi(&m);
    for (int k = 0; k < 750 * 3; k++) synth_render(L, R, 64);
    CHECK(synth_active_voices() == 0);
    patches_get(4, P);                          /* the organ: sustains while held */
    synth_set_patch(P);
    m = (midi_msg_t){ 0, 0xB0, 64, 127 }; synth_midi(&m);
    m = (midi_msg_t){ 0, 0x90, 60, 100 }; synth_midi(&m);
    m = (midi_msg_t){ 0, 0x80, 60, 0 }; synth_midi(&m);
    for (int k = 0; k < 750; k++) synth_render(L, R, 64);
    CHECK(synth_active_voices() == 1);           /* held by the pedal */
    patches_get(0, P);
    synth_set_patch(P);                         /* a new sound: the held note carries on */
    m = (midi_msg_t){ 0, 0x90, 64, 100 }; synth_midi(&m);
    for (int k = 0; k < 10; k++) synth_render(L, R, 64);
    CHECK(synth_active_voices() == 2);
    m = (midi_msg_t){ 0, 0xB0, 64, 0 }; synth_midi(&m);
    m = (midi_msg_t){ 0, 0x80, 64, 0 }; synth_midi(&m);
    for (int k = 0; k < 750 * 2; k++) synth_render(L, R, 64);
    CHECK(synth_active_voices() == 0);
    {   /* the mod wheel through the synth: vibrato on INIT VOICE (sensitivity 3) */
        uint8_t init[FM_VOICE_SIZE];
        fm_init_voice(init);
        synth_set_patch(init);
        m = (midi_msg_t){ 0, 0xB0, 1, 127 }; synth_midi(&m);
        m = (midi_msg_t){ 0, 0x90, 69, 100 }; synth_midi(&m);
        for (int k = 0; k < SECS(1.5) / 2; k++) { synth_render(L, R, 64); memcpy(buf + k * 64, L, sizeof(L)); }
        double lo = 1e9, hi = 0;
        for (double t = 0.2; t < 1.4; t += 0.01) { double f = freq_at(t, 0.012); if (f > 0 && f < lo) lo = f; if (f > hi) hi = f; }
        printf("synth, mod wheel up: %.1f to %.1f Hz\n", lo, hi);
        CHECK(hi > 455 && lo < 425);
        m = (midi_msg_t){ 0, 0xB0, 1, 0 }; synth_midi(&m);
        m = (midi_msg_t){ 0, 0x80, 69, 0 }; synth_midi(&m);
        for (int k = 0; k < 750; k++) synth_render(L, R, 64);
    }

    /* ---- patches.wav: each sound in turn: a note, a chord, then a quick run up and down */
    {
        int total = 0, cap = FS * 8 * patches_count();
        float *w = calloc((size_t)cap, sizeof(float));
        synth_init(FS);
        #define RUN(sec) for (int k = 0; k < (int)((sec) * FS / 64) && total + 64 <= cap; k++) { \
            synth_render(L, R, 64); memcpy(w + total, L, sizeof(L)); total += 64; }
        #define KEY(st, nn) do { m = (midi_msg_t){ 0, (st), (uint8_t)(nn), 100 }; synth_midi(&m); } while (0)
        static const int chord[4] = { 48, 60, 64, 67 }, run[8] = { 60, 64, 67, 72, 76, 72, 67, 64 };
        for (int i = 0; i < patches_count(); i++) {
            patches_get(i, P);
            synth_set_patch(P);
            KEY(0x90, 60); RUN(1.0); KEY(0x80, 60); RUN(0.6);
            for (int k = 0; k < 4; k++) KEY(0x90, chord[k]);
            RUN(1.6);
            for (int k = 0; k < 4; k++) KEY(0x80, chord[k]);
            RUN(0.6);
            for (int k = 0; k < 8; k++) { KEY(0x90, run[k]); RUN(0.14); KEY(0x80, run[k]); }
            RUN(1.4);
        }
        FILE *o = fopen("patches.wav", "wb");
        if (o) {
            int bytes = total * 2, v;
            unsigned char h[44];
            memcpy(h, "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\1\0\1\0\0\0\0\0\0\0\0\0\2\0\x10\0data\0\0\0\0", 44);
            v = 36 + bytes; memcpy(h + 4, &v, 4);
            v = FS; memcpy(h + 24, &v, 4);
            v = FS * 2; memcpy(h + 28, &v, 4);
            v = bytes; memcpy(h + 40, &v, 4);
            fwrite(h, 1, 44, o);
            for (int i = 0; i < total; i++) { short s = (short)lrintf(w[i] * 32767); fwrite(&s, 2, 1, o); }
            fclose(o);
            printf("wrote patches.wav (%.1f s, peak %.2f)\n", (double)total / FS, peak(w, total));
        }
        free(w);
    }

    /* ---- the same note again while it sounds: with key sync on, the phases carry on (no jump in the
     *      wave, no click); once it has died away, key sync starts them afresh as ever */
    {
        uint8_t tp[FM_VOICE_SIZE];
        patches_get(0, tp);                     /* TINE PIANO: key sync on */
        CHECK(tp[FM_OKS] == 1);
        fm_voice_t w;
        memset(&w, 0, sizeof(w));
        float o[FM_BLOCK];
        fm_voice_on(&w, tp, 60, 100);
        for (int b = 0; b < 40; b++) { memset(o, 0, sizeof(o)); fm_voice_render(&w, o); }
        uint32_t ph[FM_OPS];
        for (int k = 0; k < FM_OPS; k++) ph[k] = w.op[k].phase;
        fm_voice_off(&w);
        fm_voice_on(&w, tp, 60, 100);           /* a quick repeat */
        bool kept = true;
        for (int k = 0; k < FM_OPS; k++) if (w.op[k].phase != ph[k]) kept = false;
        CHECK(kept);
        fm_voice_off(&w);
        for (int b = 0; b < SECS(3) && w.active; b++) { memset(o, 0, sizeof(o)); fm_voice_render(&w, o); }
        w.active = true;                        /* (died away, but taken again before it was let go) */
        bool quiet = true;
        for (int k = 0; k < FM_OPS; k++) if (w.op[k].gain > 0) quiet = false;
        fm_voice_on(&w, tp, 60, 100);
        bool afresh = true;
        for (int k = 0; k < FM_OPS; k++) if (w.op[k].phase != 0) afresh = false;
        CHECK(!quiet || afresh);
        printf("a quick repeat: phases %s; after dying away: %s\n", kept ? "carry on" : "JUMP", afresh ? "afresh" : "carry on");
    }

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
