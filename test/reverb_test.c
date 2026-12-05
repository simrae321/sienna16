/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the reverb's types and the delay synced to the tempo:
 *   cc -O2 -I../main reverb_test.c ../main/fx.c ../main/synth.c ../main/fm.c ../main/patches.c ../main/looper.c ../main/steps.c -lm -o reverb_test && ./reverb_test */
#include "fx.h"
#include "synth.h"
#include "looper.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define FS 48000.0f
#define N 32

static float zero[N];
/* the reverb alone (no dry, no delay): an input block in, the stereo out */
static void run(const float *rs, float *L, float *R)
{
    fx_in_t in = { zero, zero, zero, zero, rs };
    fx_process(&in, 1, L, R, N);
}
static void set(int type, float time)
{
    fx_params_t p = { 0, 0.5f, 0.4f, 0, 0, time, 6000.0f, 0, type };
    fx_set(0, &p);
}
/* silence for a while (the reverb empties, and a type change takes effect) */
static void flush(int blocks) { float L[N], R[N]; for (int b = 0; b < blocks; b++) run(zero, L, R); }

/* an impulse's response: env[k] is the loudest sample in 10 ms window k */
#define WINS 1000
static float env[WINS];
static float goertzel_tail;                     /* energy near 880 Hz, 0.5..1.5 s after a 440 Hz burst */
static void response(int type, float time, bool burst)
{
    set(type, time);
    flush(3000);                                /* 2 s: the old tail gone, the type changed */
    memset(env, 0, sizeof(env));
    float L[N], R[N], x[N];
    float s1 = 0, s2 = 0;
    const float c = 2.0f * cosf(6.2831853f * 880.0f / FS);
    for (int b = 0; b < WINS * 480 / N; b++) {
        for (int i = 0; i < N; i++) {
            int t = b * N + i;
            x[i] = burst ? (t < 4800 ? 0.5f * sinf(6.2831853f * 440.0f * t / FS) : 0.0f) : (t == 0 ? 1.0f : 0.0f);
        }
        run(x, L, R);
        for (int i = 0; i < N; i++) {
            int t = b * N + i, w = t / 480;
            float a = fabsf(L[i]) > fabsf(R[i]) ? fabsf(L[i]) : fabsf(R[i]);
            if (!isfinite(L[i]) || !isfinite(R[i])) a = 1e9f;
            if (w < WINS && a > env[w]) env[w] = a;
            if (t >= 24000 && t < 72000) { float s0 = L[i] + R[i] + c * s1 - s2; s2 = s1; s1 = s0; }
        }
    }
    goertzel_tail = s1 * s1 + s2 * s2 - c * s1 * s2;
}
static int first_above(float level) { for (int w = 0; w < WINS; w++) if (env[w] > level) return w; return WINS; }
static float tail(int from, int to) { float m = 0; for (int w = from; w < to; w++) if (env[w] > m) m = env[w]; return m; }

int main(void)
{
    CHECK(fx_init(FS));

    /* every type: something comes out, and it dies away; none run away */
    for (int type = 0; type < FX_REV_TYPES; type++) {
        response(type, 2.0f, false);
        CHECK(tail(0, 50) > 0.01f);
        CHECK(tail(0, WINS) < 10.0f);
        CHECK(tail(900, 1000) < 0.01f * tail(0, 100));
    }
    /* a room dies away sooner than the plate, at the same time setting's length ... */
    response(FX_PLATE, 2.0f, false);
    const float plate_early = tail(0, 50), plate_late = tail(100, 120);
    response(FX_ROOM, 2.0f, false);
    const float room_late = tail(100, 120) / tail(0, 50);
    printf("late/early: plate %.3f, room %.3f\n", plate_late / plate_early, room_late);
    /* (the time setting is the time to die away in both; the room's tank is smaller, so denser and closer) */
    CHECK(room_late < 2.0f * plate_late / plate_early && room_late > 0.2f * plate_late / plate_early);
    /* ... the hall starts later (its 30 ms pre-delay) */
    response(FX_PLATE, 2.0f, false);
    const int plate_on = first_above(0.002f);
    response(FX_HALL, 2.0f, false);
    const int hall_on = first_above(0.002f);
    printf("onset: plate %d ms, hall %d ms\n", plate_on * 10, hall_on * 10);
    CHECK(hall_on >= plate_on + 2);
    /* ... and the shimmer rings an octave up: more 880 Hz in its tail than the plate's */
    response(FX_PLATE, 4.0f, true);
    const float plate_oct = goertzel_tail;
    response(FX_SHIMMER, 4.0f, true);
    printf("880 Hz in the tail: shimmer / plate = %.1f\n", goertzel_tail / plate_oct);
    CHECK(goertzel_tail > 4.0f * plate_oct);
    /* the shimmer at its longest time still dies away */
    response(FX_PLATE, 10.0f, true);
    printf("plate at 10 s: peak %.3f, at 9-10 s %.4f\n", tail(0, 100), tail(900, 1000));
    response(FX_SHIMMER, 10.0f, true);
    printf("shimmer at 10 s: peak %.3f, at 9-10 s %.4f\n", tail(0, 100), tail(900, 1000));
    CHECK(tail(900, 1000) < 0.5f * tail(0, 100));
    for (int k = 0; k < 6; k++) flush(1500 * 10);
    { float L[N], R[N], m = 0; for (int b = 0; b < 1500; b++) { run(zero, L, R); for (int i = 0; i < N; i++) if (fabsf(L[i]) > m) m = fabsf(L[i]); }
      printf("shimmer at 10 s, a minute later: %.6f\n", m); CHECK(m < 1e-3f); }

    /* a change of type while it rings: no jump bigger than the sound itself makes */
    {
        set(FX_PLATE, 3.0f);
        flush(3000);
        float L[N], R[N], x[N], last = 0, jump = 0, biggest = 0;
        for (int b = 0; b < 3000; b++) {
            for (int i = 0; i < N; i++) x[i] = b < 150 ? 0.3f * sinf(6.2831853f * 220.0f * (b * N + i) / FS) : 0.0f;
            if (b == 400) set(FX_HALL, 3.0f);
            run(x, L, R);
            for (int i = 0; i < N; i++) {
                float d = fabsf(L[i] - last);
                last = L[i];
                if (b >= 300 && b < 420 && d > jump) jump = d;   /* around the change */
                if (b < 300 && d > biggest) biggest = d;           /* the sound's own steps */
            }
        }
        printf("type change: largest step %.4f (the sound's own %.4f)\n", jump, biggest);
        CHECK(jump <= 1.25f * biggest);                            /* (no click: within the sound's own movement) */
    }

    /* the delay synced: at 120 BPM a quarter note is 0.5 s; the text names the note */
    synth_init(48000);
    looper_set_tempo(120);
    synth_set(SET_DLY_SYNC, 127);
    synth_set(SET_DLY_TIME, 6 * 128 / 10 + 1);                  /* the 7th of the 10 notes: 1/4 */
    char b[32];
    synth_set_text(SET_DLY_TIME, b, sizeof(b));
    CHECK(strncmp(b, "1/4  500 ms", 10) == 0);
    synth_set(SET_DLY_TIME, 127);
    synth_set_text(SET_DLY_TIME, b, sizeof(b));
    CHECK(strncmp(b, "1/2  1000 ms", 11) == 0);
    synth_set(SET_DLY_SYNC, 0);
    synth_set_text(SET_DLY_TIME, b, sizeof(b));
    CHECK(strstr(b, "ms") != NULL);
    /* and the echo arrives on time: a short note, the delay alone (no feedback), find the echo */
    synth_set(SET_DLY_SYNC, 127);
    synth_set(SET_DLY_TIME, 6 * 128 / 10 + 1);
    synth_set(SET_DLY_LEVEL, 127); synth_set(SET_DLY_FB, 0); synth_set(SET_REV_LEVEL, 0);
    synth_set(SET_CHORUS, 0);
    {
        float L[64], R[64];
        for (int k = 0; k < 400; k++) synth_render(L, R, 64);   /* (the delay glides to its time first) */
        midi_msg_t on = { 0, 0x90, 69, 100 }, off = { 0, 0x80, 69, 0 };
        synth_midi(&on);
        int t = 0, echo = -1;
        float dry = 0;
        for (int k = 0; k < 1500; k++) {
            if (k == 8) synth_midi(&off);
            synth_render(L, R, 64);
            for (int i = 0; i < 64; i++, t++) {
                float a = fabsf(L[i]) + fabsf(R[i]);
                if (t < 2000 && a > dry) dry = a;
                if (t > 12000 && echo < 0 && a > 0.3f * dry) echo = t;
            }
        }
        printf("echo at %.3f s (want 0.5)\n", echo / 48000.0);
        CHECK(echo > 0.49f * 48000 && echo < 0.52f * 48000);
    }

    printf(fails ? "%d failed\n" : "all passed\n", fails);
    return fails != 0;
}
