/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The built-in sounds: see patches.h. Written here operator 1 first, for reading; the voice
 * format has operator 6 first. Anything not given is as in the DX7's INIT VOICE (whose LFO is a
 * triangle at speed 35 with vibrato sensitivity 3, so the mod wheel gives vibrato on every sound). */
#include "patches.h"
#include "fm.h"
#include <string.h>

typedef struct {
    uint8_t r[4], l[4];             /* envelope rates and levels */
    uint8_t ol;                     /* output level */
    uint8_t fc, ff, det;            /* coarse (0 = 0.5), fine, detune (7 = none) */
    uint8_t rs;                     /* rate scaling */
    uint8_t fixed;
    uint8_t kvs;                    /* velocity sensitivity, 0..7 */
} op_def_t;

typedef struct {
    const char *name;               /* up to 10 characters */
    uint8_t alg;                    /* 1..32, as on the DX7's panel */
    uint8_t fb;
    op_def_t op[FM_OPS];            /* [0] operator 1 */
    uint8_t lfo_delay, vibrato;     /* the LFO's delay and pitch depth (the mod wheel adds more) */
} voice_def_t;

#define ENV(r1, r2, r3, r4, l1, l2, l3, l4) { r1, r2, r3, r4 }, { l1, l2, l3, l4 }
#define OFF { { 99, 99, 99, 99 }, { 99, 99, 99, 0 }, 0, 1, 0, 7, 0, 0, 0 }

static const voice_def_t s_voices[] = {
    {   /* a bell-like electric piano: three pairs, the middle one's modulator high for the tine */
        "TINE PIANO", 5, 4, {
            { ENV(96, 30, 24, 55, 99, 82, 0, 0), 99, 1, 0, 7, 3, 0, 3 },
            { ENV(96, 45, 30, 60, 99, 70, 0, 0), 72, 1, 0, 7, 3, 0, 5 },
            { ENV(98, 36, 26, 55, 99, 78, 0, 0), 88, 1, 0, 9, 3, 0, 3 },
            { ENV(99, 75, 45, 70, 99, 40, 0, 0), 72, 14, 0, 7, 4, 0, 5 },
            { ENV(96, 32, 24, 55, 99, 80, 0, 0), 82, 1, 0, 5, 3, 0, 3 },
            { ENV(95, 40, 30, 60, 99, 60, 0, 0), 60, 1, 0, 7, 3, 0, 5 },
        }, 0, 0 },
    {   /* a bass an octave down, its modulators closing quickly after the attack */
        "ROUND BASS", 5, 0, {
            { ENV(99, 50, 35, 72, 99, 88, 75, 0), 99, 0, 0, 7, 2, 0, 2 },
            { ENV(99, 62, 40, 72, 99, 65, 45, 0), 84, 0, 0, 7, 2, 0, 4 },
            { ENV(99, 55, 40, 72, 99, 80, 0, 0), 82, 1, 0, 8, 2, 0, 2 },
            { ENV(99, 70, 50, 72, 99, 50, 0, 0), 78, 1, 0, 7, 2, 0, 4 },
            OFF, OFF,
        }, 0, 0 },
    {   /* bells: modulators at 3.5 and 4.76 for the clangour, a short shimmer on top */
        "GLASS BELL", 5, 0, {
            { ENV(99, 28, 22, 35, 99, 72, 0, 0), 99, 1, 0, 7, 2, 0, 2 },
            { ENV(99, 32, 26, 35, 99, 60, 0, 0), 76, 3, 17, 7, 2, 0, 3 },
            { ENV(99, 34, 24, 35, 99, 65, 0, 0), 86, 2, 0, 9, 2, 0, 2 },
            { ENV(99, 40, 30, 35, 99, 50, 0, 0), 70, 4, 19, 7, 2, 0, 3 },
            { ENV(99, 50, 35, 35, 99, 0, 0, 0), 70, 4, 0, 10, 2, 0, 2 },
            { ENV(99, 60, 40, 40, 99, 0, 0, 0), 55, 9, 0, 7, 2, 0, 3 },
        }, 0, 0 },
    {   /* brass: four detuned carriers, the modulators opening a little after the note starts */
        "BRASS SECT", 22, 6, {
            { ENV(62, 45, 35, 58, 99, 93, 88, 0), 99, 1, 0, 7, 1, 0, 1 },
            { ENV(55, 40, 30, 55, 99, 86, 80, 0), 84, 1, 0, 7, 1, 0, 3 },
            { ENV(62, 45, 35, 58, 99, 93, 88, 0), 92, 1, 0, 10, 1, 0, 1 },
            { ENV(62, 45, 35, 58, 99, 93, 88, 0), 92, 1, 0, 4, 1, 0, 1 },
            { ENV(60, 45, 35, 58, 99, 90, 85, 0), 78, 2, 0, 8, 1, 0, 1 },
            { ENV(52, 40, 30, 55, 99, 85, 78, 0), 76, 1, 0, 7, 1, 0, 3 },
        }, 55, 4 },
    {   /* an organ: six sines, as drawbars at 16', 8', 4', 2 2/3', 2' and 1 1/3' */
        "DRAWBARS", 32, 0, {
            { ENV(99, 99, 99, 85, 99, 99, 99, 0), 92, 0, 0, 7, 0, 0, 0 },
            { ENV(99, 99, 99, 85, 99, 99, 99, 0), 99, 1, 0, 7, 0, 0, 0 },
            { ENV(99, 99, 99, 85, 99, 99, 99, 0), 90, 2, 0, 7, 0, 0, 0 },
            { ENV(99, 99, 99, 85, 99, 99, 99, 0), 84, 3, 0, 7, 0, 0, 0 },
            { ENV(99, 99, 99, 85, 99, 99, 99, 0), 82, 4, 0, 7, 0, 0, 0 },
            { ENV(99, 99, 99, 85, 99, 99, 99, 0), 76, 6, 0, 7, 0, 0, 0 },
        }, 0, 0 },
    {   /* soft strings: slow attacks, two detuned carriers */
        "SOFT STRNG", 1, 5, {
            { ENV(45, 30, 25, 42, 99, 92, 90, 0), 96, 1, 0, 6, 1, 0, 1 },
            { ENV(40, 25, 25, 42, 99, 88, 85, 0), 70, 1, 0, 7, 1, 0, 2 },
            { ENV(45, 30, 25, 42, 99, 92, 90, 0), 96, 1, 0, 9, 1, 0, 1 },
            { ENV(38, 25, 25, 42, 99, 88, 85, 0), 68, 1, 0, 7, 1, 0, 2 },
            { ENV(40, 30, 25, 42, 99, 80, 70, 0), 50, 3, 0, 7, 1, 0, 2 },
            { ENV(40, 30, 25, 40, 99, 80, 75, 0), 45, 1, 0, 7, 1, 0, 2 },
        }, 45, 6 },
    {   /* a wooden mallet: short, with a 4th-harmonic overtone and a click */
        "WOOD MALLT", 5, 0, {
            { ENV(99, 55, 40, 55, 99, 0, 0, 0), 99, 1, 0, 7, 2, 0, 3 },
            { ENV(99, 78, 50, 60, 99, 0, 0, 0), 74, 4, 0, 7, 2, 0, 4 },
            { ENV(99, 80, 50, 60, 99, 0, 0, 0), 62, 10, 0, 7, 2, 0, 3 },
            OFF,
            { ENV(99, 64, 40, 55, 99, 0, 0, 0), 72, 4, 0, 7, 2, 0, 3 },
            OFF,
        }, 0, 0 },
};

#define VOICES ((int)(sizeof(s_voices) / sizeof(s_voices[0])))

int patches_count(void) { return VOICES + 1; }      /* and INIT VOICE, last */

void patches_get(int i, uint8_t *p)
{
    fm_init_voice(p);
    if (i < 0 || i >= VOICES) return;
    const voice_def_t *d = &s_voices[i];
    for (int op = 1; op <= FM_OPS; op++) {
        const op_def_t *o = &d->op[op - 1];
        uint8_t *q = p + fm_op_offset(op, 0);
        for (int k = 0; k < 4; k++) { q[FM_OP_R1 + k] = o->r[k]; q[FM_OP_L1 + k] = o->l[k]; }
        q[FM_OP_OL] = o->ol;
        q[FM_OP_FC] = o->fc;
        q[FM_OP_FF] = o->ff;
        q[FM_OP_DET] = o->det;
        q[FM_OP_RS] = o->rs;
        q[FM_OP_MODE] = o->fixed;
        q[FM_OP_KVS] = o->kvs;
    }
    p[FM_LFD] = d->lfo_delay;
    p[FM_LPMD] = d->vibrato;
    p[FM_ALG] = (uint8_t)(d->alg - 1);
    p[FM_FB] = d->fb;
    memset(p + FM_NAME, ' ', FM_NAME_LEN);
    memcpy(p + FM_NAME, d->name, strlen(d->name) > FM_NAME_LEN ? FM_NAME_LEN : strlen(d->name));
}
