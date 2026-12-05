/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of chord memory (chordmem.c), on its own and in the synth: learning, naming, each key its
 * chord, no note left sounding when the chord changes under held keys, the loop recording the chord's
 * notes, and the steps' Rec seeing the key itself (see the README for the build line). */
#include "chordmem.h"
#include "synth.h"
#include "looper.h"
#include "steps.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

static midi_msg_t s_out[64];
static int s_nout;
static void emit(const midi_msg_t *m) { if (s_nout < 64) s_out[s_nout++] = *m; }
static void key(int st, int n, int v) { midi_msg_t m = { 0, (uint8_t)st, (uint8_t)n, (uint8_t)v }; chordmem_input(&m, emit); }

static float L[64], R[64];
static void run(int blocks) { for (int b = 0; b < blocks; b++) synth_render(L, R, 64); }
static void play(int st, int n, int v) { midi_msg_t m = { 0, (uint8_t)st, (uint8_t)n, (uint8_t)v }; synth_midi(&m); }

int main(void)
{
    /* ---- names */
    const int8_t maj[3] = { 0, 4, 7 }, m7[4] = { 0, 3, 7, 10 }, oct[2] = { 0, 12 }, odd[3] = { 0, 1, 2 }, inv[3] = { 0, 5, 9 };
    printf("names: %s %s %s \"%s\" %s\n", chordmem_name(maj, 3), chordmem_name(m7, 4), chordmem_name(oct, 2), chordmem_name(odd, 3), chordmem_name(inv, 3));
    CHECK(!strcmp(chordmem_name(maj, 3), "maj") && !strcmp(chordmem_name(m7, 4), "m7") && !strcmp(chordmem_name(oct, 2), "octave"));
    CHECK(!strcmp(chordmem_name(odd, 3), ""));

    /* ---- learning from the keys held: steps above the lowest */
    chordmem_init();
    uint8_t vel[128] = { 0 };
    vel[60] = 100;
    CHECK(!chordmem_learn(vel));                /* one key: nothing */
    vel[64] = vel[67] = vel[71] = 90;
    CHECK(chordmem_learn(vel));
    int8_t iv[CHORDMEM_MAX];
    bool on;
    CHECK(chordmem_get(iv, &on) == 4 && on && iv[0] == 0 && iv[1] == 4 && iv[2] == 7 && iv[3] == 11);
    printf("learned C E G B: \"%s\", on\n", chordmem_name(iv, 4));

    /* ---- each key its chord; a change while held leaves nothing stuck */
    s_nout = 0;
    key(0x90, 50, 100);
    CHECK(s_nout == 4 && s_out[0].d1 == 50 && s_out[1].d1 == 54 && s_out[2].d1 == 57 && s_out[3].d1 == 61 && s_out[3].d2 == 100);
    chordmem_set(maj, 3, true);                 /* learned anew under the held key ... */
    s_nout = 0;
    key(0x80, 50, 0);                           /* ... its own four notes go off */
    CHECK(s_nout == 4 && s_out[3].d1 == 61 && MIDI_TYPE(&s_out[3]) == MIDI_NOTE_OFF);
    s_nout = 0;
    key(0x90, 120, 100);                        /* near the top: what's past 127 is left out */
    CHECK(s_nout == 3);
    key(0x80, 120, 0);
    chordmem_set(NULL, 0, false);               /* off: a key is itself */
    s_nout = 0;
    key(0x90, 60, 100); key(0x80, 60, 0);
    CHECK(s_nout == 2 && s_out[0].d1 == 60);
    chordmem_get(iv, &on);
    CHECK(!on && chordmem_get(NULL, NULL) == 3);   /* (the chord kept, for switching on again) */
    s_nout = 0;
    midi_msg_t cc = { 0, 0xB0, 64, 127 };       /* anything else straight through */
    chordmem_input(&cc, emit);
    CHECK(s_nout == 1 && s_out[0].status == 0xB0);

    /* ---- in the synth: a key plays the chord's voices, all let go together */
    synth_init(48000);
    synth_set(SET_CHORUS, 0); synth_set(SET_DLY_LEVEL, 0); synth_set(SET_REV_LEVEL, 0);
    looper_set_metronome(false);
    run(10);
    chordmem_set(m7, 4, true);
    play(0x90, 57, 100); run(20);
    printf("synth: one key, an m7: %d voices\n", synth_active_voices());
    CHECK(synth_active_voices() == 4);
    play(0x80, 57, 0); run(3000);
    CHECK(synth_active_voices() == 0);

    /* ---- the loop records the chord's notes */
    looper_set_tempo(120); looper_set_bars(1);
    looper_record(); run(2);
    loop_status_t st;
    do { run(1); looper_status(&st); } while (st.state == LOOP_COUNT_IN);
    run(100);
    play(0x90, 60, 100); run(200); play(0x80, 60, 0); run(50);
    looper_status(&st);
    printf("the loop: %d events recorded from one key\n", st.events);
    CHECK(st.events == 8);                      /* four ons, four offs */
    looper_play_stop(); run(10);
    looper_clear(); run(10);

    /* ---- the steps' Rec: the key itself goes in, its chord sounds */
    steps_record(true);
    steps_set_cursor(0);
    play(0x90, 48, 100); run(20);
    CHECK(steps_pattern(steps_selected())->s[0].note == 48 && synth_active_voices() == 4);
    play(0x80, 48, 0); run(20);
    steps_record(false);

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
