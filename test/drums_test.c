/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The drums (drums.c, Amber 16's) in Sienna: the pads (channel 10) play them and no voice, at the
 * Drums level; the loop records the hits and plays them back; all-notes-off stops them. */
#include "synth.h"
#include "looper.h"
#include "drums.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); fails++; } } while (0)

static float L[64], R[64];
static double s_peak, s_sum;
static void render(int blocks)
{
    for (int b = 0; b < blocks; b++) {
        synth_render(L, R, 64);
        for (int i = 0; i < 64; i++) {
            if (fabsf(L[i]) > s_peak) s_peak = fabsf(L[i]);
            s_sum += (double)L[i] * L[i];
        }
    }
}
static void pad(int note, int vel) { midi_msg_t m = { 0, 0x99, (uint8_t)note, (uint8_t)vel }; synth_midi(&m); }

int main(void)
{
    /* ---- each pad: a sound, no voice */
    synth_init(48000);
    static const int pads[] = { 36, 37, 38, 39, 40, 41, 42, 43, 48, 49, 50, 51 };
    for (size_t k = 0; k < sizeof(pads) / sizeof(pads[0]); k++) {
        s_peak = 0;
        pad(pads[k], 110);
        render(400);
        printf("pad %d (%s): peak %.3f\n", pads[k], drum_name(drum_for_note((uint8_t)pads[k])), s_peak);
        CHECK(s_peak > 0.01 && s_peak < 0.89);
        CHECK(synth_active_voices() == 0);
    }
    /* ---- the level: off is silent, the volume moves it */
    synth_init(48000);
    pad(36, 127);
    s_peak = 0;
    render(50);
    const double full = s_peak;
    synth_init(48000);
    synth_set(SET_LVL_DRUMS, 50);                       /* -12 dB */
    pad(36, 127);
    s_peak = 0;
    render(50);
    const double low = s_peak;
    synth_init(48000);
    synth_set(SET_LVL_DRUMS, 0);
    pad(36, 127);
    s_peak = 0;
    render(50);
    printf("kick: %.3f at 0 dB, %.3f at -12 dB, %.5f off\n", full, low, s_peak);
    CHECK(s_peak == 0.0 && low < 0.35 * full && low > 0.15 * full);
    /* ---- all notes off stops them */
    synth_init(48000);
    pad(49, 127);                                       /* the cymbal: a long ring */
    render(20);
    midi_msg_t off = { 0, 0xB0, 123, 0 };
    synth_midi(&off);
    render(2);
    s_peak = 0;
    render(20);
    CHECK(s_peak < 1e-6);
    CHECK(!drum_active());

    /* ---- the loop records the hits and plays them back, on time */
    synth_init(48000);
    looper_set_bars(1);
    looper_set_metronome(false);
    looper_record();                                    /* a bar's count-in at 100 BPM (2.4 s), then a bar */
    long now = 0, first_rec = -1;
    for (int b = 0; b < 3000 * 2; b++) {
        loop_status_t st;
        looper_status(&st);
        if (st.state == LOOP_RECORDING && first_rec < 0) first_rec = now;
        if (first_rec >= 0 && now - first_rec >= 48000 * 6 / 10 && now - first_rec < 48000 * 6 / 10 + 64) pad(36, 120);   /* 0.6 s in: beat 2 */
        synth_render(L, R, 64);
        now += 64;
        if (first_rec >= 0 && now - first_rec > 48000 * 3) break;   /* (past the bar: playing) */
    }
    static loop_event_t ev[64];
    const int n = looper_copy(ev, 64);
    printf("the loop: %d event(s)", n);
    if (n) printf(", the first a %s at tick %u", (ev[0].status & 0x0F) == 9 ? "drum" : "note", (unsigned)ev[0].tick);
    printf("\n");
    CHECK(n == 1 && (ev[0].status & 0x0F) == 9 && ev[0].d1 == 36 && labs((long)ev[0].tick - 480) < 20);
    /* played back: a kick near beat 2 of the next time round */
    {
        long hit = -1;
        for (int b = 0; b < 2000 && hit < 0; b++) {
            synth_render(L, R, 64);
            for (int i = 0; i < 64; i++) if (fabsf(L[i]) > 0.02f) { hit = b; break; }
        }
        CHECK(hit >= 0);
        CHECK(synth_active_voices() == 0);              /* (a drum, not a note on the Loop part) */
    }

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
