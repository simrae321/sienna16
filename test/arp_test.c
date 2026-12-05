/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The arpeggiator (arp.c): its patterns, timing, note length, latch and pedal, the transport's grid,
 * and turning it on and off with keys held. Then in the synth: its notes sound and the loop records them. */
#include "arp.h"
#include "synth.h"
#include "looper.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); fails++; } } while (0)

#define MAXEV 512
static struct { long t; uint8_t st, d1, d2; } s_ev[MAXEV];
static int s_nev;
static long s_now;                                      /* samples */
static void emit(const midi_msg_t *m)
{
    if (s_nev < MAXEV) { s_ev[s_nev].t = s_now; s_ev[s_nev].st = m->status & 0xF0; s_ev[s_nev].d1 = m->d1; s_ev[s_nev].d2 = m->d2; s_nev++; }
}
static void key(int st, int n, int v) { midi_msg_t m = { 0, (uint8_t)st, (uint8_t)n, (uint8_t)v }; arp_input(&m, emit); }
static void run(long samples) { for (long k = 0; k < samples; k += 64) { arp_block(64, 120.0f, false, 0, 0, 480, emit); s_now += 64; } }
static void setp(int mode, int div, int oct, int gate, bool latch) { arp_params_t p = { mode, div, oct, gate, latch }; arp_set(&p); }
/* the notes started, in order */
static int ons(int *out, int max)
{
    int n = 0;
    for (int i = 0; i < s_nev && n < max; i++) if (s_ev[i].st == 0x90 && s_ev[i].d2) out[n++] = s_ev[i].d1;
    return n;
}
static void fresh(void) { arp_init(48000); s_nev = 0; s_now = 0; }

int main(void)
{
    int got[64];
    /* ---- up, over two octaves: C E G C' E' G', a 1/16 at 120 = 6000 samples, 50 % long */
    fresh();
    setp(ARP_UP, ARP_DIV_16, 2, 50, false);
    key(0x90, 64, 100); key(0x90, 60, 90); key(0x90, 67, 80);   /* (pressed out of order) */
    run(6000 * 7 + 1000);
    int n = ons(got, 64);
    printf("up x2:");
    for (int i = 0; i < n; i++) printf(" %d", got[i]);
    printf("\n");
    CHECK(n >= 7 && got[0] == 60 && got[1] == 64 && got[2] == 67 && got[3] == 72 && got[4] == 76 && got[5] == 79 && got[6] == 60);
    {
        long t0 = -1, t1 = -1, off = -1;                 /* the gap between steps, and the length of one */
        for (int i = 0; i < s_nev; i++) {
            if (s_ev[i].st == 0x90 && t0 < 0) t0 = s_ev[i].t;
            else if (s_ev[i].st == 0x90 && t1 < 0) t1 = s_ev[i].t;
            if (s_ev[i].st == 0x80 && off < 0) off = s_ev[i].t;
        }
        printf("step %ld samples, note %ld\n", t1 - t0, off - t0);
        CHECK(labs((t1 - t0) - 6000) <= 64 && labs((off - t0) - 3000) <= 64);
        CHECK(s_ev[0].st == 0x90 && s_ev[0].d2 == 90);  /* the bottom note at its own velocity */
    }
    /* keys up, no latch: it stops, and nothing is left sounding */
    key(0x80, 60, 0); key(0x80, 64, 0); key(0x80, 67, 0);
    run(20000);
    {
        int on = 0;
        for (int i = 0; i < s_nev; i++) on += s_ev[i].st == 0x90 ? 1 : s_ev[i].st == 0x80 ? -1 : 0;
        CHECK(on == 0 && arp_length() == 0);
    }

    /* ---- down, and up and down */
    fresh();
    setp(ARP_DOWN, ARP_DIV_16, 1, 50, false);
    key(0x90, 60, 100); key(0x90, 64, 100); key(0x90, 67, 100);
    run(6000 * 4 + 1000);
    n = ons(got, 64);
    CHECK(n >= 4 && got[0] == 67 && got[1] == 64 && got[2] == 60 && got[3] == 67);
    fresh();
    setp(ARP_UPDOWN, ARP_DIV_16, 1, 50, false);
    key(0x90, 60, 100); key(0x90, 64, 100); key(0x90, 67, 100);
    run(6000 * 6 + 1000);
    n = ons(got, 64);
    CHECK(n >= 6 && got[0] == 60 && got[1] == 64 && got[2] == 67 && got[3] == 64 && got[4] == 60 && got[5] == 64);
    fresh();
    setp(ARP_PLAYED, ARP_DIV_16, 1, 50, false);
    key(0x90, 67, 100); key(0x90, 60, 100); key(0x90, 64, 100);
    run(6000 * 3 + 1000);
    n = ons(got, 64);
    CHECK(n >= 3 && got[0] == 67 && got[1] == 60 && got[2] == 64);

    /* ---- latch: let go and it plays on; a new chord replaces it */
    fresh();
    setp(ARP_UP, ARP_DIV_8, 1, 50, true);
    key(0x90, 60, 100); key(0x90, 63, 100);
    run(1000);
    key(0x80, 60, 0); key(0x80, 63, 0);
    s_nev = 0;
    run(12000 * 3);
    n = ons(got, 64);
    CHECK(n >= 3 && got[0] != got[1] && (got[0] == 60 || got[0] == 63) && (got[1] == 60 || got[1] == 63));   /* (both, in turn) */
    key(0x90, 70, 100);
    key(0x80, 70, 0);
    s_nev = 0;
    run(12000 * 3);
    n = ons(got, 64);
    printf("latched, then a new key: %d steps, all %d\n", n, got[0]);
    CHECK(n >= 2 && got[0] == 70 && got[1] == 70);

    /* ---- the pedal holds the chord while it's down */
    fresh();
    setp(ARP_UP, ARP_DIV_16, 1, 50, false);
    key(0xB0, 64, 127);
    key(0x90, 60, 100); key(0x90, 64, 100);
    run(1000);
    key(0x80, 60, 0); key(0x80, 64, 0);
    s_nev = 0;
    run(6000 * 3);
    CHECK(ons(got, 64) >= 2);
    key(0xB0, 64, 0);
    s_nev = 0;
    run(6000 * 3);
    CHECK(ons(got, 64) == 0);
    {
        bool pedal_passed = false;                      /* (the pedal isn't passed on while it runs) */
        for (int i = 0; i < s_nev; i++) pedal_passed |= s_ev[i].st == 0xB0 && s_ev[i].d1 == 64;
        CHECK(!pedal_passed);
    }

    /* ---- off: everything passes straight through */
    fresh();
    setp(ARP_OFF, ARP_DIV_16, 1, 50, false);
    key(0x90, 60, 100); key(0xB0, 64, 127); key(0x80, 60, 0);
    run(6000);
    CHECK(s_nev == 3 && s_ev[0].st == 0x90 && s_ev[1].st == 0xB0 && s_ev[2].st == 0x80);

    /* ---- turned on with keys held: they stop, and become the chord; off again: they sound again */
    fresh();
    setp(ARP_OFF, ARP_DIV_16, 1, 50, false);
    key(0x90, 60, 100); key(0x90, 67, 100);
    run(640);
    setp(ARP_UP, ARP_DIV_16, 1, 50, false);
    s_nev = 0;
    run(6000 * 2 + 1000);
    CHECK(s_nev >= 4 && s_ev[0].st == 0x80 && s_ev[1].st == 0x80);
    n = ons(got, 64);
    CHECK(n >= 2 && got[0] == 60 && got[1] == 67);
    setp(ARP_OFF, ARP_DIV_16, 1, 50, false);
    s_nev = 0;
    run(640);
    n = ons(got, 64);
    CHECK(n == 2 && got[0] == 60 && got[1] == 67);

    /* ---- the transport's grid: with it running, the steps fall on its 1/8s (240 ticks) */
    fresh();
    setp(ARP_UP, ARP_DIV_8, 1, 50, false);
    key(0x90, 60, 100);
    {
        double tick = 100.0;                            /* the transport's place, ticks; 120 BPM: 64 samples = 1.28 ticks */
        int on_grid = 0, steps = 0;
        for (int b = 0; b < 2000; b++) {
            const double from = tick, to = tick + 1.28;
            const int before = s_nev;
            arp_block(64, 120.0f, true, from, to, 480, emit);
            s_now += 64;
            for (int i = before; i < s_nev; i++)
                if (s_ev[i].st == 0x90) {
                    steps++;
                    const double k = to / 240.0;
                    on_grid += (k - (double)(long)k) * 240.0 < 1.28 + 1e-9;   /* the block holding a multiple of 240 */
                }
            tick = to;
        }
        printf("on the transport: %d steps, %d on its 1/8s\n", steps, on_grid);
        CHECK(steps >= 10 && on_grid == steps);
    }

    /* ---- in the synth: the arpeggiator's notes sound, and the loop records them */
    synth_init(48000);
    synth_set(SET_ARP_MODE, ARP_UP);
    synth_set(SET_ARP_DIV, ARP_DIV_16);
    synth_set(SET_ARP_OCT, 2);
    {
        float L[64], R[64];
        midi_msg_t m = { 0, 0x90, 60, 100 };
        synth_midi(&m);
        m.d1 = 64;
        synth_midi(&m);
        int most = 0;
        for (int b = 0; b < 2000; b++) { synth_render(L, R, 64); if (synth_active_voices() > most) most = synth_active_voices(); }
        printf("in the synth: up to %d voices at once (one step at a time, with releases)\n", most);
        CHECK(most >= 1 && most <= 6);
        CHECK(arp_length() == 4);                       /* C E C' E' */
    }

    /* ... and the loop records the arpeggio, not the key held */
    synth_init(48000);
    synth_set(SET_ARP_MODE, ARP_UP);
    synth_set(SET_ARP_DIV, ARP_DIV_8);
    synth_set(SET_ARP_OCT, 1);
    {
        float L[64], R[64];
        looper_set_bars(1);
        looper_record();                                /* a bar's count-in, then a bar recorded */
        midi_msg_t m = { 0, 0x90, 60, 100 };
        synth_midi(&m);
        m.d1 = 67;
        synth_midi(&m);
        for (int b = 0; b < 3200; b++) synth_render(L, R, 64);   /* ~4.3 s: count-in and the bar */
        static loop_event_t ev[256];
        const int ne = looper_copy(ev, 256);
        int on = 0;
        for (int i = 0; i < ne; i++) on += (ev[i].status & 0xF0) == 0x90 && ev[i].d2;
        printf("the loop recorded %d notes from the arpeggiator in a bar of 1/8s\n", on);
        CHECK(on >= 7 && on <= 9);
    }

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
