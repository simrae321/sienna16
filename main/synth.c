/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The synth: see synth.h. Step 1's stand-in: sine voices with a short attack and a gentle release. */
#include "synth.h"
#include <string.h>
#include <math.h>

#define QLEN 256                                        /* a power of two */
#define SINE_BITS 11
#define SINE_N (1 << SINE_BITS)

static midi_msg_t s_q[QLEN];
static volatile uint32_t s_qw, s_qr;

static float s_sine[SINE_N + 1];                        /* one cycle, and the first point again */

typedef struct {
    bool on;                                            /* sounding (attack, held or releasing) */
    bool held;                                          /* the key is down */
    bool sus;                                           /* the key is up, but the pedal holds it */
    uint8_t note;
    uint32_t phase, inc;                                /* a 32-bit phase: the top SINE_BITS index the table */
    float level, gain;                                  /* the envelope now; the note's loudness */
    uint32_t age;                                       /* when it started, or was let go (to choose one to take) */
} voice_t;

static voice_t s_v[SYNTH_VOICES];
static float s_fs, s_att, s_rel;                        /* the attack's step a sample; the release's factor */
static float s_bend = 1.0f;                             /* the pitch bend, as a ratio */
static bool s_pedal;
static volatile int s_master = 100;
static float s_gain, s_gain_to;                         /* the master volume, smoothed */
static uint32_t s_clock;
static volatile int s_active;

static float master_gain(int v)
{
    float x = v / 127.0f;
    return x * x;                                       /* 127: 0 dB; 100: -4 dB; 64: -12 dB */
}

static uint32_t note_inc(int note)
{
    double hz = 440.0 * pow(2.0, (note - 69) / 12.0) * s_bend;
    return (uint32_t)(hz / s_fs * 4294967296.0);
}

void synth_init(float fs)
{
    s_fs = fs;
    for (int i = 0; i <= SINE_N; i++) s_sine[i] = sinf(2.0f * (float)M_PI * i / SINE_N);
    memset(s_v, 0, sizeof(s_v));
    s_qw = s_qr = 0;
    s_att = 1.0f / (0.005f * fs);                       /* 5 ms up */
    s_rel = expf(-1.0f / (0.12f * fs));                 /* down by 60 dB in about 0.8 s */
    s_bend = 1.0f;
    s_pedal = false;
    s_gain = s_gain_to = master_gain(s_master);
    s_clock = 0;
    s_active = 0;
}

void synth_midi(const midi_msg_t *m)
{
    uint32_t w = s_qw;
    if (w - __atomic_load_n(&s_qr, __ATOMIC_ACQUIRE) >= QLEN) return;   /* full: drop (can't happen in practice) */
    s_q[w & (QLEN - 1)] = *m;
    __atomic_store_n(&s_qw, w + 1, __ATOMIC_RELEASE);
}

void synth_set_master(int v) { s_master = v < 0 ? 0 : v > 127 ? 127 : v; }
int synth_master(void) { return s_master; }
int synth_active_voices(void) { return s_active; }

static voice_t *pick_voice(int note)
{
    for (int i = 0; i < SYNTH_VOICES; i++)              /* the same note again: its own voice */
        if (s_v[i].on && s_v[i].note == note) return &s_v[i];
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (!s_v[i].on) return &s_v[i];
    voice_t *best = NULL;                               /* all busy: the one released longest ago ... */
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (!s_v[i].held && !s_v[i].sus && (!best || s_clock - s_v[i].age > s_clock - best->age)) best = &s_v[i];
    if (best) return best;
    best = &s_v[0];                                     /* ... or the oldest */
    for (int i = 1; i < SYNTH_VOICES; i++)
        if (s_clock - s_v[i].age > s_clock - best->age) best = &s_v[i];
    return best;
}

static void note_on(int note, int vel)
{
    voice_t *v = pick_voice(note);
    float x = vel / 127.0f;
    v->on = v->held = true;
    v->sus = false;
    v->note = (uint8_t)note;
    v->inc = note_inc(note);
    v->gain = 0.18f * (0.15f + 0.85f * x * x);          /* 16 loud notes at once stay about full scale */
    v->age = s_clock;                                   /* the phase and level carry on: no click on a retrigger */
}

static void note_off(int note)
{
    for (int i = 0; i < SYNTH_VOICES; i++) {
        voice_t *v = &s_v[i];
        if (!v->on || !v->held || v->note != note) continue;
        v->held = false;
        v->sus = s_pedal;
        if (!v->sus) v->age = s_clock;
    }
}

static void all_off(void)
{
    for (int i = 0; i < SYNTH_VOICES; i++) { s_v[i].held = s_v[i].sus = false; s_v[i].age = s_clock; }
}

static void handle(const midi_msg_t *m)
{
    switch (MIDI_TYPE(m)) {
    case MIDI_NOTE_ON:
        if (m->d2) { note_on(m->d1, m->d2); break; }
        __attribute__((fallthrough));      /* velocity 0 is a note off */
    case MIDI_NOTE_OFF:
        note_off(m->d1);
        break;
    case MIDI_CC:
        if (m->d1 == 64) {
            s_pedal = m->d2 >= 64;
            if (!s_pedal)
                for (int i = 0; i < SYNTH_VOICES; i++)
                    if (s_v[i].sus) { s_v[i].sus = false; s_v[i].age = s_clock; }
        } else if (m->d1 == 7 || m->d1 == 85) synth_set_master(m->d2);
        else if (m->d1 == 120 || m->d1 == 123) all_off();
        break;
    case MIDI_BEND: {
        int b = ((m->d2 << 7) | m->d1) - 8192;
        s_bend = powf(2.0f, 2.0f * b / 8192.0f / 12.0f);
        for (int i = 0; i < SYNTH_VOICES; i++)
            if (s_v[i].on) s_v[i].inc = note_inc(s_v[i].note);
        break;
    }
    default:
        break;
    }
}

void synth_render(float *L, float *R, int n)
{
    while (s_qr != __atomic_load_n(&s_qw, __ATOMIC_ACQUIRE)) {
        if (s_q[s_qr & (QLEN - 1)].cable == 0) handle(&s_q[s_qr & (QLEN - 1)]);   /* not the KeyLab's DAW port */
        __atomic_store_n(&s_qr, s_qr + 1, __ATOMIC_RELEASE);
    }
    s_gain_to = master_gain(s_master);
    memset(L, 0, sizeof(float) * (size_t)n);
    int active = 0;
    for (int k = 0; k < SYNTH_VOICES; k++) {
        voice_t *v = &s_v[k];
        if (!v->on) continue;
        active++;
        const bool up = v->held || v->sus;
        float lv = v->level;
        for (int i = 0; i < n; i++) {
            if (up) { lv += s_att; if (lv > 1.0f) lv = 1.0f; }
            else lv *= s_rel;
            uint32_t idx = v->phase >> (32 - SINE_BITS);
            float fr = (float)(v->phase & ((1u << (32 - SINE_BITS)) - 1)) * (1.0f / (1u << (32 - SINE_BITS)));
            float s = s_sine[idx] + (s_sine[idx + 1] - s_sine[idx]) * fr;
            L[i] += s * lv * v->gain;
            v->phase += v->inc;
        }
        v->level = lv;
        if (!up && lv < 0.001f) { v->on = false; v->level = 0; }
    }
    for (int i = 0; i < n; i++) {
        s_gain += (s_gain_to - s_gain) * 0.002f;        /* about 10 ms */
        L[i] *= s_gain;
        R[i] = L[i];
    }
    s_active = active;
    s_clock += (uint32_t)n;
}
