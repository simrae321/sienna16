/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The step sequencer: see steps.h. After Amber 16's steps.c, on the loop recorder's clock. */
#include "steps.h"
#include <math.h>
#include <string.h>

static pattern_t s_pat[STEPS_PATTERNS];
static volatile int s_sel, s_next = -1;         /* the pattern, and one waiting for its turn */
static volatile bool s_enabled, s_rec, s_trans_mode;
static volatile int s_pos = -1, s_cursor;
static volatile int s_transpose;
static volatile uint32_t s_dirty;
static volatile unsigned s_changes;

/* the audio task's */
static bool s_was_running;
static long s_g;                                /* the next 16th to start, counted from the transport's start */
static int s_sounding = -1;                     /* the note we've started */
static bool s_tied;                             /* it's being held into the next step */
static double s_off_at = -1;                    /* when its note length ends (ticks); -1 none */
static double s_now;                            /* the transport's position at the last block's end */

#define SIXTEENTH (LOOP_PPQ / 4)

/* note names to numbers, for writing the starting patterns */
static uint8_t nn(const char *s)
{
    static const int base[7] = { 9, 11, 0, 2, 4, 5, 7 };   /* A B C D E F G */
    int n = base[s[0] - 'A'], i = 1;
    if (s[i] == '#') { n++; i++; }
    else if (s[i] == 'b') { n--; i++; }
    return (uint8_t)(n + 12 * (s[i] - '0' + 1));
}
static void fill(pattern_t *p, int swing, const char *const notes[16], const char *flags)
{
    p->len = 16; p->gate = 50; p->swing = (uint8_t)swing; p->spare = 0;
    for (int i = 0; i < 16; i++) {
        if (!notes[i]) { p->s[i] = (step_t){ 48, 0 }; continue; }
        uint8_t f = ST_ON;
        if (flags[i] == 'a' || flags[i] == 'b') f |= ST_ACCENT;
        if (flags[i] == 't' || flags[i] == 'b') f |= ST_TIE;
        p->s[i] = (step_t){ nn(notes[i]), f };
    }
}
void steps_defaults(void)
{
    /* 1: a driving line (try Round Bass); 2: a swung bass line */
    static const char *const drive[16] = { "A1", "A1", "A2", 0, "G1", "A1", "C2", "A1", "A1", "E2", 0, "D2", "A1", "G1", "A2", "C2" };
    fill(&s_pat[0], 50, drive, "a.a..t.aa..a.ta.");
    static const char *const bass[16] = { "E1", 0, "E2", "E1", 0, "G1", "A1", 0, "E1", 0, "B1", "D2", 0, "B1", "A1", "G1" };
    fill(&s_pat[1], 58, bass, "a..t.a.....at..t");
    static const char *const none[16] = { 0 };
    for (int i = 2; i < STEPS_PATTERNS; i++) fill(&s_pat[i], 50, none, "................");
    s_changes++;
}

void steps_init(void)
{
    s_enabled = s_rec = s_trans_mode = false;
    s_pos = -1;
    s_sounding = -1;
    s_tied = false;
    s_off_at = -1;
    s_was_running = false;
    s_sel = 0;
    s_next = -1;
    s_transpose = 0;
    steps_defaults();
}

pattern_t *steps_pattern(int i) { return &s_pat[i < 0 ? 0 : i >= STEPS_PATTERNS ? STEPS_PATTERNS - 1 : i]; }
void steps_edited(int i) { s_dirty |= 1u << i; s_changes++; }
int steps_selected(void) { return s_sel; }
bool steps_enabled(void) { return s_enabled; }
int steps_pos(void) { return s_pos; }
bool steps_recording(void) { return s_rec; }
int steps_cursor(void) { return s_cursor; }
bool steps_transposing(void) { return s_trans_mode; }
int steps_transpose(void) { return s_transpose; }
uint32_t steps_dirty(void) { return s_dirty; }
void steps_clean(uint32_t bits) { s_dirty &= ~bits; }
unsigned steps_changes(void) { return s_changes; }

void steps_select(int i)
{
    if (i < 0 || i >= STEPS_PATTERNS) return;
    if (s_pos >= 0) s_next = i;
    else { s_sel = i; s_cursor = 0; }
    s_changes++;
}
void steps_enable(bool on) { s_enabled = on; s_changes++; }
void steps_record(bool on) { s_rec = on; s_changes++; }
void steps_set_cursor(int i) { s_cursor = i < 0 ? 0 : i >= STEPS_MAX ? STEPS_MAX - 1 : i; s_changes++; }
void steps_transpose_mode(bool on) { s_trans_mode = on; if (!on) s_transpose = 0; s_changes++; }

bool steps_input(const midi_msg_t *m)
{
    const int t = MIDI_TYPE(m);
    const bool on = t == MIDI_NOTE_ON && m->d2;
    const bool off = t == MIDI_NOTE_OFF || (t == MIDI_NOTE_ON && !m->d2);
    if (s_pos >= 0 && s_trans_mode && (on || off)) {          /* the keys move the pattern instead */
        if (on) { s_transpose = (int)m->d1 - 60; s_changes++; }
        return true;
    }
    if (s_rec && on) {
        pattern_t *p = &s_pat[s_sel];
        const int len = p->len ? p->len : 1;
        int i = s_cursor % len;
        if (s_pos >= 0) i = (int)(lround(s_now / SIXTEENTH) % len);  /* live: the nearest step */
        p->s[i].note = m->d1;
        p->s[i].flags = (uint8_t)(ST_ON | (m->d2 >= 110 ? ST_ACCENT : 0));   /* a hard press: accented */
        if (s_pos < 0) s_cursor = (i + 1) % len;
        steps_edited(s_sel);
    }
    return false;
}

static void note_off(looper_emit_t emit)
{
    if (s_sounding >= 0) emit(&(midi_msg_t){ 0, MIDI_NOTE_OFF, (uint8_t)s_sounding, 0 });
    s_sounding = -1;
    s_tied = false;
    s_off_at = -1;
}

/* where the 16th g starts, with the pattern's swing: the first of each pair gets swing % of the pair */
static double step_start(long g, int swing)
{
    const double pair = 2.0 * SIXTEENTH;
    const double sw = (swing < 50 ? 50 : swing > 75 ? 75 : swing) / 100.0;
    return (double)(g / 2) * pair + ((g & 1) ? pair * sw : 0.0);
}

void steps_block(double from, double to, bool running, looper_emit_t emit)
{
    if (!running || !s_enabled) {
        if (s_sounding >= 0) note_off(emit);
        if (s_pos != -1) { s_pos = -1; s_changes++; }
        if (s_next >= 0) { s_sel = s_next; s_next = -1; }
        s_was_running = false;
        s_now = 0;
        return;
    }
    if (!s_was_running) {                       /* (re)started, or switched on while running: the next 16th */
        s_was_running = true;
        s_g = (long)ceil(from / SIXTEENTH - 1e-9);
    }
    for (;;) {
        pattern_t *p = &s_pat[s_sel];
        const double t = step_start(s_g, p->swing);
        if (s_off_at >= 0 && s_off_at < to && (s_off_at <= t || t >= to)) note_off(emit);   /* a note's length ends */
        if (t >= to) break;
        const int len = p->len ? p->len : 1;
        int pos = (int)(s_g % len);
        if (pos == 0 && s_next >= 0) { s_sel = s_next; s_next = -1; p = &s_pat[s_sel]; }
        s_pos = pos;
        const step_t *st = &p->s[pos];
        const double step_len = step_start(s_g + 1, p->swing) - t;
        const int prev = s_sounding;
        const bool tied = s_tied;
        if (st->flags & ST_ON) {
            int n = st->note + s_transpose;
            n = n < 0 ? 0 : n > 127 ? 127 : n;
            const uint8_t vel = (st->flags & ST_ACCENT) ? 127 : 90;
            if (prev >= 0 && !tied) { note_off(emit); }
            if (!(tied && prev == n)) {         /* (tied into the same note: it just carries on) */
                emit(&(midi_msg_t){ 0, MIDI_NOTE_ON, (uint8_t)n, vel });   /* the new note first: legato */
                if (tied && prev >= 0) emit(&(midi_msg_t){ 0, MIDI_NOTE_OFF, (uint8_t)prev, 0 });
            }
            s_sounding = n;
            s_tied = (st->flags & ST_TIE) != 0;
            const int gate = p->gate < 10 ? 10 : p->gate > 100 ? 100 : p->gate;
            double gate_len = step_len * gate / 100.0;
            if (gate_len > step_len - 8 && !s_tied) gate_len = step_len - 8;   /* a gap before the next */
            s_off_at = s_tied ? -1 : t + gate_len;
        } else if (prev >= 0) note_off(emit);   /* a rest ends a tie too */
        s_g++;
        s_changes++;
    }
    s_now = to;
}
