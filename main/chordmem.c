/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* Chord memory: see chordmem.h. */
#include "chordmem.h"
#include <string.h>

/* what the screen asked for, taken up by the audio task at its next key */
static int8_t s_req_iv[CHORDMEM_MAX];
static int s_req_n;
static bool s_req_on;
static volatile unsigned s_req_seq, s_taken_seq;

/* the audio task's */
static int8_t s_iv[CHORDMEM_MAX];
static int s_n;
static bool s_on;
static uint8_t s_key_n[128];                    /* what each key held plays: how many notes ... */
static int8_t s_key_iv[128][CHORDMEM_MAX];      /* ... and which */

void chordmem_init(void)
{
    s_n = 0;
    s_on = false;
    memset(s_key_n, 0, sizeof(s_key_n));
    s_req_n = 0;
    s_req_on = false;
    s_taken_seq = s_req_seq;
}

void chordmem_set(const int8_t *iv, int n, bool on)
{
    if (n > CHORDMEM_MAX) n = CHORDMEM_MAX;
    if (iv && n > 0) {
        memset(s_req_iv, 0, sizeof(s_req_iv));
        memcpy(s_req_iv, iv, (size_t)n);
        s_req_n = n;
    }
    s_req_on = on && s_req_n > 1;
    __atomic_store_n(&s_req_seq, s_req_seq + 1, __ATOMIC_RELEASE);
}

int chordmem_get(int8_t *iv, bool *on)
{
    if (iv) memcpy(iv, s_req_iv, CHORDMEM_MAX);
    if (on) *on = s_req_on;
    return s_req_n;
}

bool chordmem_learn(const uint8_t vel[128])
{
    int8_t iv[CHORDMEM_MAX];
    int n = 0, low = -1;
    for (int k = 0; k < 128 && n < CHORDMEM_MAX; k++)
        if (vel[k]) { if (low < 0) low = k; iv[n++] = (int8_t)(k - low); }
    if (n < 2) return false;
    chordmem_set(iv, n, true);
    return true;
}

const char *chordmem_name(const int8_t *iv, int n)
{
    static const struct { uint16_t mask; const char *name; } k[] = {
        { 0x091, "maj" }, { 0x089, "m" }, { 0x049, "dim" }, { 0x111, "aug" }, { 0x085, "sus2" }, { 0x0A1, "sus4" },
        { 0x081, "5" }, { 0x491, "7" }, { 0x891, "maj7" }, { 0x489, "m7" }, { 0x449, "m7b5" }, { 0x249, "dim7" },
        { 0x291, "6" }, { 0x289, "m6" }, { 0x095, "add9" }, { 0x495, "9" }, { 0x48D, "m9" }, { 0x895, "maj9" },
        { 0x4A1, "7sus4" }, { 0x889, "m(maj7)" },
    };
    uint16_t m = 0;
    bool octave = n == 2 && iv[1] == 12;
    for (int i = 0; i < n; i++) m |= (uint16_t)(1u << (((iv[i] % 12) + 12) % 12));
    if (octave) return "octave";
    for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (k[i].mask == m) return k[i].name;
    return "";
}

static void take(void)
{
    const unsigned q = __atomic_load_n(&s_req_seq, __ATOMIC_ACQUIRE);
    if (q == s_taken_seq) return;
    s_taken_seq = q;
    memcpy(s_iv, s_req_iv, sizeof(s_iv));
    s_n = s_req_n;
    s_on = s_req_on;
}

void chordmem_input(const midi_msg_t *m, chordmem_emit_t emit)
{
    take();
    const int t = MIDI_TYPE(m);
    if (t != MIDI_NOTE_ON && t != MIDI_NOTE_OFF) { emit(m); return; }
    const int key = m->d1 & 127;
    const bool on = t == MIDI_NOTE_ON && m->d2;
    if (on) {                                   /* the chord this key plays: as it is now */
        if (s_on && s_n > 1) { s_key_n[key] = (uint8_t)s_n; memcpy(s_key_iv[key], s_iv, sizeof(s_iv)); }
        else s_key_n[key] = 0;
    }
    const int n = s_key_n[key];
    if (!on) s_key_n[key] = 0;
    if (n < 2) { emit(m); return; }
    for (int c = 0; c < n; c++) {
        const int note = key + s_key_iv[key][c];
        if (note < 0 || note > 127) continue;
        midi_msg_t x = *m;
        x.d1 = (uint8_t)note;
        emit(&x);
    }
}
