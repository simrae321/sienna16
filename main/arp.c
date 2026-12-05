/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The arpeggiator: see arp.h. Amber 16's, with Sienna's tempo and transport in place of its own
 * tempo and the MIDI clock. */
#include "arp.h"
#include <string.h>
#include <math.h>

static const char *const s_modes[ARP_MODES] = { "Off", "Up", "Down", "Up & down", "Random", "As played" };
static const char *const s_divs[ARP_DIVS] = { "1/4", "1/8", "1/8 triplet", "1/16", "1/16 triplet", "1/32" };
static const float s_div_beats[ARP_DIVS] = { 1.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f };
const char *arp_mode_name(int m) { return m >= 0 && m < ARP_MODES ? s_modes[m] : "?"; }
const char *arp_div_name(int d) { return d >= 0 && d < ARP_DIVS ? s_divs[d] : "?"; }
float arp_div_beats(int d) { return d >= 0 && d < ARP_DIVS ? s_div_beats[d] : 0.25f; }

static float s_fs = 48000.0f;
static arp_params_t s_p = { ARP_OFF, ARP_DIV_16, 1, 50, false };

/* the chord, in the order its notes were pressed */
#define MAXN 32
static uint8_t s_note[MAXN], s_vel[MAXN], s_down[MAXN];   /* s_down: its key is still held */
static int s_n;
static uint8_t s_key[128];                      /* every key held now, its velocity (kept with it off too) */
static int s_keys_down;
static bool s_pedal, s_was_on, s_latched_chord;

static float s_until_next;                      /* samples to the next step (free-running) */
static float s_gate_left;                       /* samples until the note sounding ends */
static int s_playing = -1;                      /* the note started, -1 none */
static unsigned s_count;                        /* steps since the pattern started */
static uint32_t s_rand = 1234567u;
static volatile int s_shown_note = -1, s_shown_step, s_shown_len;

void arp_init(float fs)
{
    s_fs = fs;
    s_n = 0;
    memset(s_key, 0, sizeof(s_key));
    s_keys_down = 0;
    s_pedal = s_was_on = s_latched_chord = false;
    s_playing = -1;
    s_count = 0;
    s_until_next = s_gate_left = 0.0f;
    s_shown_note = -1;
    s_shown_step = s_shown_len = 0;
    s_p = (arp_params_t){ ARP_OFF, ARP_DIV_16, 1, 50, false };
}

void arp_set(const arp_params_t *p)
{
    s_p = *p;
    if (s_p.mode < 0 || s_p.mode >= ARP_MODES) s_p.mode = ARP_OFF;
    if (s_p.div < 0 || s_p.div >= ARP_DIVS) s_p.div = ARP_DIV_16;
    s_p.octaves = s_p.octaves < 1 ? 1 : s_p.octaves > 4 ? 4 : s_p.octaves;
    s_p.gate = s_p.gate < 10 ? 10 : s_p.gate > 100 ? 100 : s_p.gate;
}

static bool on(void) { return s_p.mode != ARP_OFF; }

static void send(arp_emit_t emit, uint8_t status, int d1, int d2)
{
    const midi_msg_t m = { 0, status, (uint8_t)(d1 & 0x7F), (uint8_t)(d2 & 0x7F) };
    emit(&m);
}

static void stop_note(arp_emit_t emit)
{
    if (s_playing >= 0) { send(emit, 0x80, s_playing, 0); s_playing = -1; }
}

static int find(int note)
{
    for (int i = 0; i < s_n; i++) if (s_note[i] == note) return i;
    return -1;
}
static void drop(int i)
{
    memmove(&s_note[i], &s_note[i + 1], (size_t)(s_n - i - 1));
    memmove(&s_vel[i], &s_vel[i + 1], (size_t)(s_n - i - 1));
    memmove(&s_down[i], &s_down[i + 1], (size_t)(s_n - i - 1));
    s_n--;
}
/* let go of the notes no key, pedal or latch is holding any more */
static void tidy(void)
{
    if (s_pedal || s_p.latch) return;
    for (int i = s_n - 1; i >= 0; i--) if (!s_down[i]) drop(i);
}

static void key_down(uint8_t note, uint8_t vel)
{
    if (s_latched_chord) s_n = 0;                   /* a new chord after one held by the latch or pedal */
    s_latched_chord = false;
    const bool was_empty = s_n == 0;
    int i = find(note);
    if (i < 0 && s_n < MAXN) { i = s_n++; s_note[i] = note; }
    if (i >= 0) { s_vel[i] = vel; s_down[i] = 1; }
    /* the first step 15 ms after the first key, so all of a chord's keys are in (they never land at
     * quite the same moment) and "up" really starts from the bottom */
    if (was_empty && s_n) { s_until_next = 0.015f * s_fs; s_count = 0; }
}

static void key_up(uint8_t note)
{
    const int i = find(note);
    if (i >= 0) s_down[i] = 0;
    tidy();
    if (s_keys_down == 0 && s_n) s_latched_chord = true;   /* held by the latch or pedal */
}

static void follow_on(arp_emit_t emit);
void arp_input(const midi_msg_t *m, arp_emit_t emit)
{
    follow_on(emit);                                    /* (settings change before the keys are looked at) */
    const uint8_t type = m->status & 0xF0, d1 = m->d1 & 0x7F, d2 = m->d2 & 0x7F;
    const bool note_on = type == 0x90 && d2, note_off = type == 0x80 || (type == 0x90 && !d2);
    /* the keys, whatever the mode, so turning it on mid-chord just works */
    if (note_on) { if (!s_key[d1]) s_keys_down++; s_key[d1] = d2; }
    if (note_off && s_key[d1]) { s_key[d1] = 0; s_keys_down--; }
    if (type == 0xB0 && (d1 == 120 || d1 == 123)) {     /* all notes off: the keys forgotten too */
        memset(s_key, 0, sizeof(s_key));
        s_keys_down = 0;
    }
    if (!on()) {
        if (type == 0xB0 && d1 == 64) s_pedal = d2 >= 64;
        emit(m);
        return;
    }
    if (note_on) { key_down(d1, d2); return; }
    if (note_off) { key_up(d1); return; }
    if (type == 0xB0 && d1 == 64) {                     /* the pedal holds the chord (not the notes) */
        s_pedal = d2 >= 64;
        tidy();
        return;
    }
    if (type == 0xB0 && (d1 == 120 || d1 == 123)) {     /* all off: the chord too */
        s_n = 0;
        s_latched_chord = false;
        stop_note(emit);
    }
    emit(m);
}

/* the pattern's notes, in "up" order (by pitch, or as played), over the octaves */
static int build(uint8_t *seq, uint8_t *vel)
{
    uint8_t n[MAXN], v[MAXN];
    const int k = s_n;
    memcpy(n, s_note, (size_t)k);
    memcpy(v, s_vel, (size_t)k);
    if (s_p.mode != ARP_PLAYED)
        for (int i = 1; i < k; i++)
            for (int j = i; j > 0 && n[j - 1] > n[j]; j--) {
                uint8_t t = n[j]; n[j] = n[j - 1]; n[j - 1] = t;
                t = v[j]; v[j] = v[j - 1]; v[j - 1] = t;
            }
    int len = 0;
    for (int o = 0; o < s_p.octaves; o++)
        for (int i = 0; i < k; i++) {
            const int note = n[i] + 12 * o;
            if (note > 127) continue;
            seq[len] = (uint8_t)note;
            vel[len++] = v[i];
        }
    return len;
}

static void step(arp_emit_t emit)
{
    uint8_t seq[MAXN * 4], vel[MAXN * 4];
    const int len = build(seq, vel);
    stop_note(emit);
    if (!len) { s_shown_len = 0; return; }
    int i;
    const unsigned c = s_count++;
    switch (s_p.mode) {
    case ARP_DOWN: i = len - 1 - (int)(c % (unsigned)len); break;
    case ARP_UPDOWN:
        if (len < 2) i = 0;
        else { const int p = (int)(c % (unsigned)(2 * len - 2)); i = p < len ? p : 2 * len - 2 - p; }
        break;
    case ARP_RANDOM:
        s_rand = s_rand * 1664525u + 1013904223u;
        i = (int)((s_rand >> 8) % (unsigned)len);
        break;
    default: i = (int)(c % (unsigned)len); break;       /* up, as played */
    }
    s_playing = seq[i];
    send(emit, 0x90, seq[i], vel[i] ? vel[i] : 1);
    s_shown_note = seq[i];
    s_shown_step = i + 1;
    s_shown_len = len;
}

/* turned on or off since last time: the keys held change hands (at the first message or block after) */
static void follow_on(arp_emit_t emit)
{
    const bool now_on = on();
    if (now_on == s_was_on) return;
    if (now_on) {                                       /* the keys held were sounding: they become the chord */
        for (int n = 0; n < 128; n++) if (s_key[n]) send(emit, 0x80, n, 0);
        if (s_pedal) send(emit, 0xB0, 64, 0);
        s_n = 0;
        s_latched_chord = false;
        for (int n = 0; n < 128; n++) if (s_key[n]) key_down((uint8_t)n, s_key[n]);
    } else {                                            /* back to playing directly: the keys held sound again */
        stop_note(emit);
        s_n = 0;
        s_shown_len = 0;
        s_shown_note = -1;
        for (int n = 0; n < 128; n++) if (s_key[n]) send(emit, 0x90, n, s_key[n]);
        if (s_pedal) send(emit, 0xB0, 64, 127);
    }
    s_was_on = now_on;
}

void arp_block(int frames, float tempo, bool running, double from, double to, int ppq, arp_emit_t emit)
{
    follow_on(emit);
    const bool now_on = on();
    if (!now_on) return;
    if (!s_p.latch && !s_pedal) tidy();                 /* latch turned off: let go */
    if (s_n == 0) {
        stop_note(emit);
        s_shown_len = 0;
        s_shown_note = -1;
        return;
    }
    if (tempo < 20.0f) tempo = 20.0f;
    const float step_len = s_fs * 60.0f / tempo * arp_div_beats(s_p.div);   /* samples */
    if (s_playing >= 0) {
        s_gate_left -= (float)frames;
        if (s_gate_left <= 0.0f) stop_note(emit);
    }
    if (running && ppq > 0 && to > from) {              /* on the transport's grid */
        const double tps = (double)arp_div_beats(s_p.div) * (double)ppq;
        const double k0 = floor(from / tps), k1 = floor(to / tps);
        if (k1 > k0 || from == 0.0) {                   /* a step falls in this block */
            step(emit);
            s_gate_left = step_len * (float)s_p.gate / 100.0f;
        }
        s_until_next = step_len;                        /* (if it stops, carry on a step later) */
        return;
    }
    s_until_next -= (float)frames;
    if (s_until_next <= 0.0f) {
        step(emit);
        s_gate_left = step_len * (float)s_p.gate / 100.0f + s_until_next;
        s_until_next += step_len;
        if (s_until_next < 0.0f) s_until_next = step_len;   /* a tempo jump: don't run to catch up */
    }
}

int arp_note(void) { return s_shown_note; }
int arp_step(void) { return s_shown_step; }
int arp_length(void) { return s_shown_len; }
