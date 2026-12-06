/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The step sequencer: see steps.h. After Amber 16's steps.c, on the loop recorder's clock. */
#include "steps.h"
#include "drums.h"                              /* the drums' numbers, for the starting patterns */
#include <math.h>
#include <stddef.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define STEPS_RAM EXT_RAM_BSS_ATTR              /* in PSRAM: read a step at a time, and internal RAM is scarce */
#else
#define STEPS_RAM
#endif

/* the steps follow the header, so a pattern's header and first 16 steps are as they were kept before */
_Static_assert(offsetof(pattern_t, s) == 4 && sizeof(step_t) == 2, "the header, then the steps");
_Static_assert(DRUM_COUNT <= 16, "a bit a drum");

static STEPS_RAM pattern_t s_pat[STEPS_PATTERNS];
static volatile int s_sel, s_next = -1;         /* the pattern, and one waiting for its turn */
static volatile bool s_enabled, s_rec, s_trans_mode;
static volatile int s_pos = -1, s_cursor;
static volatile int s_transpose;
static volatile uint32_t s_dirty;
static volatile unsigned s_changes;
static steps_drum_out_t s_drum_out;
static volatile unsigned s_pad_hits;
static volatile int s_pad_drum = -1;

/* the audio task's */
static bool s_was_running;
static long s_g;                                /* the next 16th to start, counted from the transport's start */
static int s_sounding = -1;                     /* the note we've started */
static bool s_tied;                             /* it's being held into the next step */
static double s_off_at = -1;                    /* when its note length ends (ticks); -1 none */
static double s_now;                            /* the transport's position at the last block's end */
static uint16_t s_drum_skip;                    /* drums just recorded into the coming step: heard already */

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
    for (int i = 16; i < STEPS_MAX; i++) p->s[i] = (step_t){ 48, 0 };   /* (the second bar: empty) */
    for (int i = 0; i < 16; i++) {
        if (!notes[i]) { p->s[i] = (step_t){ 48, 0 }; continue; }
        uint8_t f = ST_ON;
        if (flags[i] == 'a' || flags[i] == 'b') f |= ST_ACCENT;
        if (flags[i] == 't' || flags[i] == 'b') f |= ST_TIE;
        p->s[i] = (step_t){ nn(notes[i]), f };
    }
    memset(p->drums, 0, sizeof(p->drums));
    memset(p->drum_acc, 0, sizeof(p->drum_acc));
}
/* a drum part for a starting pattern, a string a drum: x a hit, X accented, anything else a rest */
static void drums_fill(pattern_t *p, int drum, const char *hits)
{
    for (int i = 0; i < 16; i++) {
        const uint16_t bit = (uint16_t)(1u << drum);
        if (hits[i] == 'x' || hits[i] == 'X') p->drums[i] |= bit;
        if (hits[i] == 'X') p->drum_acc[i] |= bit;
    }
}
static void make_default(int i, pattern_t *p)
{
    if (i == 0) {                               /* a driving line (try Round Bass), four on the floor */
        static const char *const drive[16] = { "A1", "A1", "A2", 0, "G1", "A1", "C2", "A1", "A1", "E2", 0, "D2", "A1", "G1", "A2", "C2" };
        fill(p, 50, drive, "a.a..t.aa..a.ta.");
        drums_fill(p, DRUM_KICK, "X...x...X...x...");
        drums_fill(p, DRUM_CLAP, "....X.......X...");
        drums_fill(p, DRUM_HAT_CLOSED, "x.x.x.x.x.x.x.x.");
        drums_fill(p, DRUM_HAT_OPEN, "..............x.");
    } else if (i == 1) {                        /* a swung bass line, with rimshot and cowbell */
        static const char *const bass[16] = { "E1", 0, "E2", "E1", 0, "G1", "A1", 0, "E1", 0, "B1", "D2", 0, "B1", "A1", "G1" };
        fill(p, 58, bass, "a..t.a.....at..t");
        drums_fill(p, DRUM_KICK, "X......x..X.....");
        drums_fill(p, DRUM_SNARE, "....X.......X...");
        drums_fill(p, DRUM_HAT_CLOSED, "x.x.x.x.x.x.x.xx");
        drums_fill(p, DRUM_RIM, "...x......x....x");
        drums_fill(p, DRUM_COWBELL, "..x...x...x...x.");
    } else {
        static const char *const none[16] = { 0 };
        fill(p, 50, none, "................");
    }
}
void steps_defaults(void)
{
    for (int i = 0; i < STEPS_PATTERNS; i++) make_default(i, &s_pat[i]);
    s_changes++;
}
bool steps_default_notes(int i, const pattern_t *p)
{
    pattern_t d;
    make_default(i, &d);
    return memcmp(&d, p, STEPS_PATTERN_V1_SIZE) == 0;
}

void steps_from_v2(pattern_t *p, const uint8_t *v2, bool drums)
{
    memset(p, 0, sizeof(*p));
    for (int i = 0; i < STEPS_MAX; i++) p->s[i].note = 48;
    memcpy(p, v2, STEPS_PATTERN_V1_SIZE);       /* the header and the 16 steps */
    if (p->len < 1 || p->len > STEPS_V2_MAX) p->len = STEPS_V2_MAX;
    if (!drums) return;
    for (int i = 0; i < STEPS_V2_MAX; i++) {    /* then 16 drum words and 16 accent words (little-endian, as kept) */
        p->drums[i] = (uint16_t)(v2[STEPS_PATTERN_V1_SIZE + 2 * i] | v2[STEPS_PATTERN_V1_SIZE + 2 * i + 1] << 8);
        p->drum_acc[i] = (uint16_t)(v2[STEPS_PATTERN_V1_SIZE + 32 + 2 * i] | v2[STEPS_PATTERN_V1_SIZE + 32 + 2 * i + 1] << 8);
    }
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
    s_drum_skip = 0;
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
void steps_set_drum_out(steps_drum_out_t out) { s_drum_out = out; }
unsigned steps_pad_hits(int *drum) { if (drum) *drum = s_pad_drum; return s_pad_hits; }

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

void steps_drum_rec(int drum, uint8_t vel)
{
    if (drum < 0 || drum >= 16 || !vel) return;
    s_pad_drum = drum;                          /* (the screen shows the drum last hit) */
    s_pad_hits++;
    if (!s_rec) return;
    pattern_t *p = &s_pat[s_sel];
    const int len = p->len ? p->len : 1;
    const uint16_t bit = (uint16_t)(1u << drum);
    int i = s_cursor % len;                     /* stopped: the cursor's step, which stays put */
    if (s_pos >= 0) {                           /* playing: the nearest step, the one played or the one coming */
        const double prev = step_start(s_g - 1, p->swing), next = step_start(s_g, p->swing);
        if (next - s_now < s_now - prev) {
            i = (int)(s_g % len);
            s_drum_skip |= bit;                 /* it's sounding now: not again when its step comes */
        } else i = (int)((s_g - 1) % len);
    }
    p->drums[i] |= bit;
    if (vel >= 110) p->drum_acc[i] |= bit; else p->drum_acc[i] &= (uint16_t)~bit;   /* a hard hit: accented */
    steps_edited(s_sel);
}

void steps_block(double from, double to, bool running, looper_emit_t emit)
{
    if (!running || !s_enabled) {
        if (s_sounding >= 0) note_off(emit);
        if (s_pos != -1) { s_pos = -1; s_changes++; }
        if (s_next >= 0) { s_sel = s_next; s_next = -1; }
        s_was_running = false;
        s_drum_skip = 0;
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
        if (s_drum_out) {                       /* the drums first */
            uint16_t d = p->drums[pos] & (uint16_t)~s_drum_skip;
            for (int k = 0; d; k++, d >>= 1)
                if (d & 1) s_drum_out(k, (p->drum_acc[pos] >> k) & 1 ? 127 : 90);
        }
        s_drum_skip = 0;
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
