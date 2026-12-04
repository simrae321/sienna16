/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the loop recorder and metronome, driven as synth_render() drives it:
 *   cc -O2 -I../main looper_test.c ../main/looper.c -lm -o looper_test && ./looper_test */
#include "looper.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FS 48000
#define BLK 64
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

static long s_now;                              /* samples since the test began */
typedef struct { long at; midi_msg_t m; } heard_t;
static heard_t s_heard[4096];
static int s_nheard;
static void emit(const midi_msg_t *m) { if (s_nheard < 4096) s_heard[s_nheard++] = (heard_t){ s_now, *m }; }

static float L[BLK], R[BLK];
static long s_clicks[512];
static int s_nclicks;
static void block(void)
{
    looper_block(BLK, emit);
    memset(L, 0, sizeof(L)); memset(R, 0, sizeof(R));
    looper_click(L, R, BLK);
    static float last;                          /* the previous block's last sample */
    for (int i = 0; i < BLK; i++)               /* a click starts where the output leaves zero */
        if (L[i] != 0 && (i == 0 ? last == 0 : L[i - 1] == 0) && (s_nclicks == 0 || s_now + i - s_clicks[s_nclicks - 1] > 4800))
            if (s_nclicks < 512) s_clicks[s_nclicks++] = s_now + i;
    last = L[BLK - 1];
    s_now += BLK;
}
static void run_to(double secs) { while (s_now < (long)(secs * FS)) block(); }
static void play(int st, int d1, int d2) { midi_msg_t m = { 0, (uint8_t)st, (uint8_t)d1, (uint8_t)d2 }; looper_input(&m); }
static loop_state_t state(void) { loop_status_t s; looper_status(&s); return s.state; }

/* when (in seconds) a note on or off of note n was heard between a and b; -1 if not */
static double heard(int on, int n, double a, double b)
{
    for (int i = 0; i < s_nheard; i++) {
        const midi_msg_t *m = &s_heard[i].m;
        const bool is_on = MIDI_TYPE(m) == MIDI_NOTE_ON && m->d2;
        const bool is_off = MIDI_TYPE(m) == MIDI_NOTE_OFF || (MIDI_TYPE(m) == MIDI_NOTE_ON && !m->d2);
        if (m->d1 == n && ((on && is_on) || (!on && is_off)) && s_heard[i].at >= a * FS && s_heard[i].at < b * FS)
            return (double)s_heard[i].at / FS;
    }
    return -1;
}
static bool near(double t, double want) { return t >= 0 && fabs(t - want) <= 1.5 * BLK / (double)FS; }

int main(void)
{
    /* 120 BPM, 4 beats, 1 bar: the loop is 2 s; the count-in is 2 s too */
    looper_init(FS);
    looper_set_tempo(120);
    looper_set_beats(4);
    looper_set_bars(1);
    looper_set_metronome(true);

    /* ---- record: count-in, then the first time round */
    looper_record();
    block();
    CHECK(state() == LOOP_COUNT_IN);
    run_to(1.99);
    CHECK(state() == LOOP_COUNT_IN);
    run_to(2.01);
    CHECK(state() == LOOP_RECORDING);
    printf("count-in clicks at %.3f %.3f %.3f %.3f s (expected 0, 0.5, 1, 1.5)\n",
           s_clicks[0] / (double)FS, s_clicks[1] / (double)FS, s_clicks[2] / (double)FS, s_clicks[3] / (double)FS);
    CHECK(s_nclicks >= 4 && near(s_clicks[1] / (double)FS, 0.5) && near(s_clicks[3] / (double)FS, 1.5));
    run_to(2.5); play(0x90, 60, 100);           /* C4 at 0.5 s into the loop, for half a second */
    run_to(3.0); play(0x80, 60, 0);
    run_to(3.75); play(0x90, 67, 90);           /* G4 held over the loop's end */
    run_to(4.02);
    CHECK(state() == LOOP_PLAYING);
    CHECK(heard(1, 60, 2.0, 4.0) < 0);          /* not played back while it was being recorded */
    run_to(6.02);
    play(0x80, 67, 0);                          /* (let go in the second time round: ignored) */
    double on = heard(1, 60, 4.0, 6.0), off = heard(0, 60, 4.0, 6.0);
    printf("second time round: C4 on at %.4f s, off at %.4f s (expected 4.5, 5.0)\n", on, off);
    CHECK(near(on, 4.5) && near(off, 5.0));
    CHECK(near(heard(1, 67, 4.0, 6.0), 5.75) && near(heard(0, 67, 4.0, 6.0), 6.0));   /* the held note ends at the loop's end */

    /* ---- overdub: E4 at 1.25 s, then undo it */
    run_to(6.9);
    looper_record();
    block();
    CHECK(state() == LOOP_OVERDUB);
    run_to(7.25); play(0x90, 64, 80);
    run_to(7.5); play(0x80, 64, 0);
    run_to(7.6);
    looper_record();                            /* overdub off */
    block();
    CHECK(state() == LOOP_PLAYING);
    run_to(10.02);
    CHECK(near(heard(1, 64, 8.0, 10.0), 9.25) && near(heard(1, 60, 8.0, 10.0), 8.5));
    loop_status_t st;
    looper_status(&st);
    CHECK(st.passes == 2);
    looper_undo();
    run_to(12.02);
    CHECK(heard(1, 64, 10.03, 12.0) < 0 && near(heard(1, 60, 10.0, 12.0), 10.5));
    looper_status(&st);
    CHECK(st.passes == 1);

    /* ---- the tempo halved: the same notes, at twice the time */
    looper_set_tempo(60);
    s_nheard = 0;
    long top = 0;
    uint32_t was = 0;
    while (1) { looper_status(&st); was = st.tick; block(); looper_status(&st); if (st.tick < was) { top = s_now; break; } }   /* round to the top */
    double t0 = (double)(top - BLK) / FS;
    run_to(t0 + 4.05);
    on = heard(1, 60, t0, t0 + 4.0);
    printf("at 60 BPM: C4 at %.3f s into the loop (expected 1.0)\n", on - t0);
    CHECK(fabs(on - t0 - 1.0) < 0.004);
    looper_set_tempo(120);

    /* ---- stop: the loop's notes are let go */
    looper_play_stop();
    block();
    CHECK(state() == LOOP_STOPPED);

    /* ---- quantise to sixteenths: a note 20 ms late lands on the beat */
    looper_clear();
    looper_set_quantise(2);
    looper_record();
    long start = s_now;
    run_to((start + 2 * FS) / (double)FS + 0.002);  /* through the count-in */
    CHECK(state() == LOOP_RECORDING);
    long loop0 = s_now - BLK;
    run_to((loop0 + 0.52 * FS) / (double)FS); play(0x90, 62, 100);    /* 0.52 s: the nearest sixteenth is 0.5 */
    run_to((loop0 + 0.80 * FS) / (double)FS); play(0x80, 62, 0);
    s_nheard = 0;
    run_to((loop0 + 4.02 * FS) / (double)FS);
    on = heard(1, 62, (loop0 + 2.0 * FS) / (double)FS, (loop0 + 4.0 * FS) / (double)FS);
    off = heard(0, 62, (loop0 + 2.0 * FS) / (double)FS, (loop0 + 4.0 * FS) / (double)FS);
    printf("quantised: D4 on %.3f s, off %.3f s into the loop (expected 0.50 and 0.78: the length kept)\n",
           on - (loop0 + 2.0 * FS) / FS, off - (loop0 + 2.0 * FS) / FS);
    CHECK(fabs(on - (loop0 + 2.0 * FS) / FS - 0.5) < 0.003 && fabs(off - (loop0 + 2.0 * FS) / FS - 0.78) < 0.003);

    /* ---- the metronome while playing: a click on each beat, louder on the bar */
    s_nclicks = 0;
    long c0 = s_now;
    run_to((c0 + 2.2 * FS) / (double)FS);
    printf("clicks while playing: %d in 2.2 s (expected 4 or 5)\n", s_nclicks);
    CHECK(s_nclicks >= 4 && s_nclicks <= 5);
    for (int i = 1; i < s_nclicks; i++) {
        if (labs(s_clicks[i] - s_clicks[i - 1] - FS / 2) > 1) printf("  click %d: %ld samples after the last\n", i, s_clicks[i] - s_clicks[i - 1]);
        CHECK(labs(s_clicks[i] - s_clicks[i - 1] - FS / 2) <= 1);
    }
    looper_set_metronome(false);
    s_nclicks = 0;
    run_to((s_now + 1.1 * FS) / (double)FS);
    CHECK(s_nclicks == 0);

    /* ---- clear while playing: silence */
    looper_clear();
    block();
    s_nheard = 0;
    run_to((s_now + 4.0 * FS) / (double)FS);
    int notes = 0;
    for (int i = 0; i < s_nheard; i++) if (MIDI_TYPE(&s_heard[i].m) == MIDI_NOTE_ON) notes++;
    CHECK(notes == 0);
    looper_status(&st);
    CHECK(st.events == 0 && st.state == LOOP_PLAYING);

    /* ---- a full recording: it stops taking more, and nothing breaks */
    looper_play_stop(); block();
    looper_set_quantise(0);
    looper_set_bars(8);                         /* (16 s: room for it all in the first time round) */
    looper_record();
    run_to((s_now + 2.01 * FS) / (double)FS);
    for (int k = 0; k < 3000; k++) { play(0x90, 40 + k % 40, 90); play(0x80, 40 + k % 40, 0); block(); }
    looper_status(&st);
    printf("a full recording: %d events (the most is %d)\n", st.events, LOOP_EVENTS);
    CHECK(st.events == LOOP_EVENTS);

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
