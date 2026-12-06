/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the step sequencer on the loop recorder's clock, driven as synth_render() drives them:
 *   cc -O2 -I../main steps_test.c ../main/steps.c ../main/looper.c -lm -o steps_test && ./steps_test */
#include "steps.h"
#include "looper.h"
#include "drums.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FS 48000
#define BLK 64
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

static long s_now;
typedef struct { long at; midi_msg_t m; } heard_t;
static heard_t s_heard[8192];
static int s_nheard;
static void emit(const midi_msg_t *m) { if (s_nheard < 8192) s_heard[s_nheard++] = (heard_t){ s_now, *m }; }
static float L[BLK], R[BLK];
typedef struct { long at; int drum, vel; } hit_t;
static hit_t s_hits[1024];
static int s_nhits;
static void drum_out(int drum, uint8_t vel) { if (s_nhits < 1024) s_hits[s_nhits++] = (hit_t){ s_now, drum, vel }; }
/* the hits of one drum from t0: their steps (16ths at 120 BPM, straight) and velocities */
static int hits_of(int drum, long t0, int *stepn, int *vel, int max)
{
    int k = 0;
    for (int i = 0; i < s_nhits && k < max; i++)
        if (s_hits[i].drum == drum && s_hits[i].at >= t0) {
            stepn[k] = (int)lround((double)(s_hits[i].at - t0) / FS / 0.125);
            vel[k++] = s_hits[i].vel;
        }
    return k;
}

static void block(void)
{
    looper_block(BLK, emit);
    double from, to;
    bool run = looper_transport(&from, &to);
    steps_block(from, to, run, emit);
    looper_click(L, R, BLK);
    s_now += BLK;
}
static void run_for(double secs) { long end = s_now + (long)(secs * FS); while (s_now < end) block(); }
static bool key(int st, int n, int v) { midi_msg_t m = { 0, (uint8_t)st, (uint8_t)n, (uint8_t)v }; bool used = steps_input(&m); if (!used) { looper_input(&m); emit(&m); } return used; }

/* the note ons heard, in order: their times (s, from t0) and notes */
static int ons(long t0, double *at, int *note, int max)
{
    int k = 0;
    for (int i = 0; i < s_nheard && k < max; i++)
        if (MIDI_TYPE(&s_heard[i].m) == MIDI_NOTE_ON && s_heard[i].m.d2 && s_heard[i].at >= t0) {
            at[k] = (double)(s_heard[i].at - t0) / FS;
            note[k++] = s_heard[i].m.d1;
        }
    return k;
}
static double off_of(int n, long after)       /* the first note off of n after a time */
{
    for (int i = 0; i < s_nheard; i++)
        if (s_heard[i].at >= after && s_heard[i].m.d1 == n &&
            (MIDI_TYPE(&s_heard[i].m) == MIDI_NOTE_OFF || (MIDI_TYPE(&s_heard[i].m) == MIDI_NOTE_ON && !s_heard[i].m.d2)))
            return (double)s_heard[i].at / FS;
    return -1;
}

int main(void)
{
    looper_init(FS);
    steps_init();
    looper_set_tempo(120);                      /* a 16th is 125 ms */
    looper_set_beats(4);
    looper_set_bars(1);
    looper_set_metronome(false);

    /* ---- pattern 1 plays on Play, a step every 16th, rests silent, ties legato */
    steps_enable(true);
    pattern_t *p = steps_pattern(0);
    CHECK(p->len == 16 && (p->s[3].flags & ST_ON) == 0 && (p->s[5].flags & ST_TIE));
    looper_play_stop();
    long t0 = s_now;
    run_for(2.05);
    double at[64];
    int note[64];
    int n = ons(t0, at, note, 64);
    printf("pattern 1: %d notes in the first bar (expected 14: 16 steps less 2 rests)\n", n > 14 ? 14 : n);
    CHECK(n >= 14);
    int k = 0;
    for (int i = 0; i < 16; i++) {              /* each step's note, at its 16th */
        if (!(p->s[i].flags & ST_ON)) continue;
        if (fabs(at[k] - i * 0.125) > 0.0014 || note[k] != p->s[i].note) {
            printf("  step %d: note %d at %.4f s (expected %d at %.3f)\n", i + 1, note[k], at[k], p->s[i].note, i * 0.125);
            fails++;
        }
        k++;
    }
    /* step 1's note ends half way (note length 50 %); step 6 (tied) is held until step 7's note starts */
    double o = off_of(p->s[0].note, t0 + 1) - t0 / (double)FS;
    printf("step 1 off after %.4f s (expected 0.0625); ", o);
    CHECK(fabs(o - 0.0625) < 0.0014);
    double o6 = off_of(p->s[5].note, t0 + (long)(5 * 0.125 * FS) + 1) - t0 / (double)FS;
    printf("tied step 6 off at %.4f s (expected 0.75, as step 7 starts)\n", o6);
    CHECK(fabs(o6 - 0.75) < 0.0014);

    /* ---- transpose: a key while it plays moves the pattern, and isn't played */
    steps_transpose_mode(true);
    s_nheard = 0;
    CHECK(key(0x90, 72, 100) == true);          /* C5: up an octave */
    CHECK(key(0x80, 72, 0) == true);
    t0 = s_now;
    run_for(2.0);
    n = ons(t0, at, note, 64);
    bool up = n > 0;
    for (int i = 0; i < n; i++) if (note[i] == 72) up = false;          /* the key itself never sounded */
    for (int i = 0; i < n; i++) { bool ok = false; for (int s = 0; s < 16; s++) if ((p->s[s].flags & ST_ON) && p->s[s].note + 12 == note[i]) ok = true; if (!ok) up = false; }
    printf("transposed +%d: %s\n", steps_transpose(), up ? "every note an octave up" : "WRONG");
    CHECK(steps_transpose() == 12 && up);
    steps_transpose_mode(false);

    /* ---- choosing pattern 2 while it plays: it starts at the top of the pattern */
    steps_select(1);
    CHECK(steps_selected() == 0);
    while (steps_pos() != 15) block();
    s_nheard = 0;
    while (steps_pos() == 15) block();
    CHECK(steps_selected() == 1 && steps_pos() == 0);

    /* ---- pattern 2's swing (58 %): the second 16th of each pair comes late */
    long top = s_now - BLK;
    run_for(2.0);
    pattern_t *q = steps_pattern(1);
    n = ons(top, at, note, 64);
    int odd = -1;
    for (int s = 1; s < 16 && odd < 0; s++) if ((s & 1) && (q->s[s].flags & ST_ON)) odd = s;   /* the first sounding odd step */
    k = 0;
    for (int i = 0; i < odd; i++) if (q->s[i].flags & ST_ON) k++;                             /* its note's place in what's heard */
    double want = (odd / 2) * 0.25 + 0.25 * 0.58;
    printf("swing 58 %%: step %d at %.4f s (expected %.4f; straight would be %.4f)\n", odd + 1, at[k], want, odd * 0.125);
    CHECK(fabs(at[k] - want) < 0.0014);

    /* ---- stop: the note sounding ends; nothing more */
    looper_play_stop();
    block();
    block();
    int last = s_nheard;
    run_for(0.5);
    CHECK(s_nheard == last);
    CHECK(steps_pos() == -1);

    /* ---- recording with the transport stopped: keys go into the steps at the cursor */
    steps_select(2);
    CHECK(steps_selected() == 2);
    steps_record(true);
    steps_set_cursor(0);
    key(0x90, 60, 100); key(0x80, 60, 0);
    key(0x90, 64, 120); key(0x80, 64, 0);       /* hard: accented */
    key(0x90, 67, 90); key(0x80, 67, 0);
    pattern_t *r = steps_pattern(2);
    CHECK(r->s[0].note == 60 && r->s[1].note == 64 && (r->s[1].flags & ST_ACCENT) && r->s[2].note == 67 && steps_cursor() == 3);
    CHECK(steps_dirty() & (1u << 2));
    steps_record(false);

    /* ---- with a loop: Record's count-in, then steps and loop start together, a 16th apart exactly */
    s_nheard = 0;
    looper_record();
    run_for(2.0 + 0.002);                       /* the count-in */
    loop_status_t st;
    looper_status(&st);
    CHECK(st.state == LOOP_RECORDING);
    long rec0 = s_now - BLK;
    run_for(4.05);
    n = ons(rec0 - BLK, at, note, 64);
    printf("steps with a loop recording: first note %.4f s after the count-in ended, then every %.3f s\n", n ? at[0] : -1, n > 1 ? at[1] - at[0] : -1);
    CHECK(n >= 3 && at[0] < 0.003 && fabs(at[1] - at[0] - 0.125) < 0.0014);
    looper_play_stop();
    block();

    /* ---- switched off while playing: the note ends, nothing more */
    looper_play_stop();
    run_for(0.3);
    steps_enable(false);
    block();
    last = s_nheard;
    run_for(0.5);
    CHECK(s_nheard == last);
    looper_play_stop();
    block();

    /* ---- the drums: pattern 1's beat plays with its notes, on the steps, accents harder */
    steps_set_drum_out(drum_out);
    steps_select(0);
    steps_enable(true);
    CHECK(steps_default_notes(0, steps_pattern(0)) && !steps_default_notes(1, steps_pattern(0)));
    s_nhits = 0;
    looper_play_stop();
    t0 = s_now;
    run_for(2.0 - 0.01);                        /* one time round */
    int sn[64], vl[64];
    n = hits_of(DRUM_KICK, t0, sn, vl, 64);
    printf("drums: %d hits in a bar (expected 15); kicks on", s_nhits);
    for (int i = 0; i < n; i++) printf(" %d(%d)", sn[i] + 1, vl[i]);
    printf("\n");
    CHECK(s_nhits == 15);
    CHECK(n == 4 && sn[0] == 0 && sn[1] == 4 && sn[2] == 8 && sn[3] == 12 && vl[0] == 127 && vl[1] == 90);
    n = hits_of(DRUM_HAT_CLOSED, t0, sn, vl, 64);
    CHECK(n == 8 && sn[7] == 14);
    n = hits_of(DRUM_CLAP, t0, sn, vl, 64);
    CHECK(n == 2 && sn[0] == 4 && sn[1] == 12);
    looper_play_stop();
    block();

    /* ---- recording the pads while it plays: into the nearest step; one hit just before its step
     *      isn't played again by the step this time round (it's sounding already), but is next time */
    steps_select(3);
    pattern_t *dp = steps_pattern(3);
    CHECK(dp->drums[2] == 0 && dp->drums[6] == 0);
    steps_record(true);
    s_nhits = 0;
    looper_play_stop();
    t0 = s_now;
    while (steps_pos() != 2) block();
    run_for(0.01);
    steps_drum_rec(DRUM_SNARE, 100);            /* 10 ms after step 3 started: step 3 */
    while (steps_pos() != 5) block();
    run_for(0.105);
    steps_drum_rec(DRUM_CLAP, 120);             /* 20 ms before step 7: step 7, accented */
    long hit_at = s_now;
    run_for(0.1);
    int seen = 0;
    for (int i = 0; i < s_nhits; i++) if (s_hits[i].drum == DRUM_CLAP && s_hits[i].at >= hit_at) seen++;
    printf("recorded live: snare %s step 3, clap %s step 7 (accented %s), clap not played twice: %s\n",
           dp->drums[2] == (1u << DRUM_SNARE) ? "on" : "NOT on", dp->drums[6] == (1u << DRUM_CLAP) ? "on" : "NOT on",
           dp->drum_acc[6] == (1u << DRUM_CLAP) ? "yes" : "NO", seen == 0 ? "yes" : "NO");
    CHECK(dp->drums[2] == (1u << DRUM_SNARE) && dp->drum_acc[2] == 0);
    CHECK(dp->drums[6] == (1u << DRUM_CLAP) && dp->drum_acc[6] == (1u << DRUM_CLAP));
    CHECK(seen == 0);
    s_nhits = 0;
    while (steps_pos() != 0) block();           /* the next time round: both play from the pattern */
    long top2 = s_now - BLK;
    run_for(1.0);
    n = hits_of(DRUM_CLAP, top2, sn, vl, 64);
    CHECK(n == 1 && sn[0] == 6 && vl[0] == 127);
    n = hits_of(DRUM_SNARE, top2, sn, vl, 64);
    CHECK(n == 1 && sn[0] == 2 && vl[0] == 90);
    looper_play_stop();
    block();

    /* ---- recording stopped: into the cursor's step, which stays put, so several drums go on it */
    unsigned h0 = steps_pad_hits(NULL);
    steps_set_cursor(9);
    steps_drum_rec(DRUM_KICK, 100);
    steps_drum_rec(DRUM_HAT_OPEN, 100);
    int last_pad;
    CHECK(steps_pad_hits(&last_pad) == h0 + 2 && last_pad == DRUM_HAT_OPEN);
    CHECK(dp->drums[9] == ((1u << DRUM_KICK) | (1u << DRUM_HAT_OPEN)) && steps_cursor() == 9);
    steps_record(false);
    steps_drum_rec(DRUM_SNARE, 100);            /* Rec off: not recorded (but counted, for the screen) */
    CHECK(dp->drums[9] == ((1u << DRUM_KICK) | (1u << DRUM_HAT_OPEN)) && steps_pad_hits(NULL) == h0 + 3);

    /* ---- no drum output: the notes play as before (the screen's harness and older tests) */
    steps_set_drum_out(NULL);
    s_nhits = 0;
    looper_play_stop();
    run_for(0.5);
    CHECK(s_nhits == 0);
    looper_play_stop();
    block();

    /* ---- 32 steps: the second bar plays after the first, then round to step 1 */
    steps_set_drum_out(drum_out);
    steps_select(4);
    pattern_t *lp = steps_pattern(4);
    CHECK(lp->len == 16 && !(lp->s[24].flags & ST_ON));          /* (the second bar starts empty) */
    lp->len = 32;
    lp->s[0] = (step_t){ 50, ST_ON };
    lp->s[24] = (step_t){ 74, ST_ON | ST_ACCENT };
    lp->drums[31] = 1u << DRUM_SNARE;
    steps_edited(4);
    s_nheard = 0; s_nhits = 0;
    looper_play_stop();
    long t32 = s_now;
    run_for(4.05);                              /* two bars at 120 BPM, and the start of the next */
    looper_play_stop();
    block();
    n = ons(t32, at, note, 64);
    printf("32 steps: %d notes (%.3f s, %.3f s, %.3f s)\n", n, n > 0 ? at[0] : -1, n > 1 ? at[1] : -1, n > 2 ? at[2] : -1);
    CHECK(n == 3 && note[0] == 50 && note[1] == 74 && note[2] == 50);
    CHECK(n == 3 && fabs(at[1] - at[0] - 24 * 0.125) < 0.003 && fabs(at[2] - at[0] - 32 * 0.125) < 0.003);
    n = hits_of(DRUM_SNARE, t32, sn, vl, 64);
    CHECK(n == 1 && sn[0] == 31);

    /* ---- a pattern kept with 16 steps (before 32): its steps and drums, the second bar empty */
    {
        uint8_t v2[STEPS_PATTERN_V2_SIZE];
        memset(v2, 0, sizeof(v2));
        v2[0] = 12; v2[1] = 70; v2[2] = 60;     /* length, note length, swing */
        v2[4 + 2 * 3] = 64; v2[4 + 2 * 3 + 1] = ST_ON | ST_TIE;   /* step 4 */
        v2[STEPS_PATTERN_V1_SIZE + 2 * 5] = 0x01; v2[STEPS_PATTERN_V1_SIZE + 2 * 5 + 1] = 0x20;   /* step 6's drums */
        v2[STEPS_PATTERN_V1_SIZE + 32 + 2 * 5] = 0x01;                                            /* ... one accented */
        pattern_t c;
        memset(&c, 0x55, sizeof(c));
        steps_from_v2(&c, v2, true);
        CHECK(c.len == 12 && c.gate == 70 && c.swing == 60 && c.s[3].note == 64 && c.s[3].flags == (ST_ON | ST_TIE));
        CHECK(c.drums[5] == 0x2001 && c.drum_acc[5] == 0x0001 && c.drums[4] == 0);
        bool empty = true;
        for (int i = 16; i < STEPS_MAX; i++) if (c.s[i].flags || c.drums[i] || c.drum_acc[i]) empty = false;
        CHECK(empty && c.s[20].note == 48);
        steps_from_v2(&c, v2, false);           /* (from before the drums: none) */
        CHECK(c.drums[5] == 0 && c.s[3].note == 64);
    }

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
