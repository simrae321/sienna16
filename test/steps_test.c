/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the step sequencer on the loop recorder's clock, driven as synth_render() drives them:
 *   cc -O2 -I../main steps_test.c ../main/steps.c ../main/looper.c -lm -o steps_test && ./steps_test */
#include "steps.h"
#include "looper.h"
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

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
