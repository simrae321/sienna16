/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
#include "kbmap.h"
#include <ctype.h>
#include <string.h>

/* the MPK Mini Play mk3's CC 70..77 -> the KeyLab CCs (synth.c s_def; analog_ui.c KNOB_CC, FADER_CC) */
static const uint8_t MPK_MAIN[8] = { 74, 71, 18, 76,        /* Brightness, Attack, Decay, Release */
                                     77, 73, 79, 81 };      /* Vibrato, Chorus, Delay level, Reverb level */
static const uint8_t MPK_ANALOG[8] = { 74, 71, 76, 16,      /* Cutoff, Resonance, Filter env, LFO > filter */
                                       73, 75, 79, 72 };    /* the amp envelope: attack, decay, sustain, release */

static volatile bool s_mpk;
static volatile int s_layout;

static bool has(const char *s, const char *w)   /* s contains w, any case */
{
    const size_t n = strlen(w);
    for (; *s; s++) {
        size_t i = 0;
        while (i < n && s[i] && tolower((unsigned char)s[i]) == w[i]) i++;
        if (i == n) return true;
    }
    return false;
}

bool kbmap_select(const char *product)
{
    s_mpk = product && has(product, "mpk") && has(product, "play");
    return s_mpk;
}

void kbmap_layout(int layout) { s_layout = layout == KB_ANALOG ? KB_ANALOG : KB_MAIN; }

void kbmap_msg(midi_msg_t *m)
{
    if (!s_mpk || (m->status & 0xF0) != 0xB0 || m->d1 < 70 || m->d1 > 77) return;
    m->d1 = (s_layout == KB_ANALOG ? MPK_ANALOG : MPK_MAIN)[m->d1 - 70];
}
