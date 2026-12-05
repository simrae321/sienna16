/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The voices' filter: see filter.h. */
#include "filter.h"
#include <math.h>
#include <stdio.h>

static float s_fs = 48000.0f;

/* a part's filter as it starts: off, but set up to sound good the moment a type is chosen */
const uint8_t FILT_DEFAULTS[FP_COUNT] = {
    [FP_TYPE] = FILT_OFF, [FP_CUTOFF] = 70, [FP_RESO] = 30, [FP_ENV] = 100, [FP_ATTACK] = 0,
    [FP_DECAY] = 70, [FP_SUSTAIN] = 40, [FP_RELEASE] = 60, [FP_KEY] = 64, [FP_VEL] = 64,
};

void filter_init(float sample_rate) { s_fs = sample_rate; }

float filter_cutoff_hz(int v) { return 20.0f * powf(1000.0f, (float)v / 127.0f); }     /* 20 Hz .. 20 kHz */
static float env_time(int v) { return 0.001f * powf(10000.0f, (float)v / 127.0f); }   /* 1 ms .. 10 s */
static float env_octaves(int v) { return (float)(v - 64) * (6.0f / 63.0f); }          /* -6 .. +6 */

void filter_note_on(filt_voice_t *f, int note, int vel, bool restart)
{
    if (!restart) {                             /* a fresh voice: a fresh filter */
        f->s1[0] = f->s1[1] = f->s2[0] = f->s2[1] = 0.0f;
        f->env = 0.0f;
        f->fresh = true;
    }                                           /* (the same note again: from where its envelope is, as analogue synths do) */
    f->stage = 0;
    f->note = (uint8_t)note;
    f->vel = (uint8_t)vel;
}

void filter_note_off(filt_voice_t *f) { if (f->stage < 2) f->stage = 2; }

/* the envelope over n samples */
static void env_run(filt_voice_t *f, const uint8_t *p, int n)
{
    switch (f->stage) {
    case 0:
        f->env += (float)n / (env_time(p[FP_ATTACK]) * s_fs);
        if (f->env >= 1.0f) { f->env = 1.0f; f->stage = 1; }
        break;
    case 1: {
        const float s = (float)p[FP_SUSTAIN] / 127.0f;
        f->env = s + (f->env - s) * expf(-(float)n / (env_time(p[FP_DECAY]) * s_fs));
        break;
    }
    case 2:
        f->env *= expf(-(float)n / (env_time(p[FP_RELEASE]) * s_fs));
        if (f->env < 1e-4f) { f->env = 0.0f; f->stage = 3; }
        break;
    default:
        break;
    }
}

/* one state-variable filter step: g the cutoff's coefficient, k the damping, a = 1 / (1 + g (g + k)) */
#define SVF(s1, s2, x, g, k, a, hp, bp, lp) do {          \
        hp = ((x) - ((k) + (g)) * (s1) - (s2)) * (a);       \
        const float v1_ = (g) * hp;                         \
        bp = v1_ + (s1); (s1) = bp + v1_;                   \
        const float v2_ = (g) * bp;                         \
        lp = v2_ + (s2); (s2) = lp + v2_;                   \
    } while (0)

void filter_run(filt_voice_t *f, const uint8_t *p, float *x, int n)
{
    const int type = p[FP_TYPE];
    if (type == FILT_OFF || type >= FILT_TYPES || n <= 0) return;
    env_run(f, p, n);

    /* where the cutoff is for this block, in octaves above 1 Hz: the setting, the envelope (scaled by
     * velocity) and the key */
    const float vamt = (float)p[FP_VEL] / 127.0f;
    const float velscale = 1.0f - vamt + vamt * (float)f->vel / 127.0f;
    float oct = log2f(filter_cutoff_hz(p[FP_CUTOFF]))
              + env_octaves(p[FP_ENV]) * f->env * velscale
              + ((float)p[FP_KEY] / 127.0f) * (float)((int)f->note - 60) / 12.0f;
    float hz = exp2f(oct);
    if (hz < 10.0f) hz = 10.0f;
    if (hz > 0.45f * s_fs) hz = 0.45f * s_fs;
    const float g1 = tanf(3.14159265f * hz / s_fs);
    const float g0 = f->fresh ? g1 : f->g;
    f->g = g1;
    f->fresh = false;

    const float r = (float)p[FP_RESO] / 127.0f;
    const float k = 2.0f * (1.0f - 0.985f * r);              /* 2: no resonance; near 0: about to ring */
    const float k0 = 1.41421356f;                             /* the 24 dB's first stage: no peak of its own */
    float s1a = f->s1[0], s2a = f->s2[0], s1b = f->s1[1], s2b = f->s2[1];

    /* the coefficient glides across the block in four steps (each worked out once) */
    for (int q = 0; q < 4; q++) {
        const int i0 = n * q / 4, i1 = n * (q + 1) / 4;
        const float g = g0 + (g1 - g0) * ((float)q + 0.5f) * 0.25f;
        const float a = 1.0f / (1.0f + g * (g + k));
        float hp, bp, lp;
        switch (type) {
        case FILT_LP24: {
            const float a0 = 1.0f / (1.0f + g * (g + k0));
            for (int i = i0; i < i1; i++) {
                float y;
                SVF(s1a, s2a, x[i], g, k0, a0, hp, bp, lp);
                y = lp;
                SVF(s1b, s2b, y, g, k, a, hp, bp, lp);
                x[i] = lp;
            }
            break;
        }
        case FILT_LP12:
            for (int i = i0; i < i1; i++) { SVF(s1a, s2a, x[i], g, k, a, hp, bp, lp); x[i] = lp; }
            break;
        case FILT_BP:
            for (int i = i0; i < i1; i++) { SVF(s1a, s2a, x[i], g, k, a, hp, bp, lp); x[i] = k * bp; }   /* (its peak at 1, however narrow) */
            break;
        default:
            for (int i = i0; i < i1; i++) { SVF(s1a, s2a, x[i], g, k, a, hp, bp, lp); x[i] = hp; }
            break;
        }
        (void)hp; (void)bp; (void)lp;
    }
    /* (no denormals in the quiet) */
    if (fabsf(s1a) < 1e-20f) s1a = 0.0f;
    if (fabsf(s2a) < 1e-20f) s2a = 0.0f;
    if (fabsf(s1b) < 1e-20f) s1b = 0.0f;
    if (fabsf(s2b) < 1e-20f) s2b = 0.0f;
    f->s1[0] = s1a; f->s2[0] = s2a; f->s1[1] = s1b; f->s2[1] = s2b;
}

void filter_text(int param, int v, char *b, int cap)
{
    switch (param) {
    case FP_TYPE: {
        static const char *const t[FILT_TYPES] = { "Off", "Low 24", "Low 12", "Band", "High" };
        snprintf(b, (size_t)cap, "%s", t[v >= 0 && v < FILT_TYPES ? v : 0]);
        break;
    }
    case FP_CUTOFF: {
        const float hz = filter_cutoff_hz(v);
        if (hz >= 1000.0f) snprintf(b, (size_t)cap, "%.1f kHz", (double)(hz / 1000.0f));
        else snprintf(b, (size_t)cap, "%.0f Hz", (double)hz);
        break;
    }
    case FP_ENV: {
        const float o = env_octaves(v);
        if (v == 64) snprintf(b, (size_t)cap, "none");
        else snprintf(b, (size_t)cap, "%+.1f oct", (double)o);
        break;
    }
    case FP_ATTACK: case FP_DECAY: case FP_RELEASE: {
        const float t = env_time(v);
        if (t < 1.0f) snprintf(b, (size_t)cap, "%.0f ms", (double)(t * 1000.0f));
        else snprintf(b, (size_t)cap, "%.1f s", (double)t);
        break;
    }
    default:                                     /* resonance, sustain, key tracking, velocity */
        snprintf(b, (size_t)cap, "%d %%", (v * 100 + 63) / 127);
        break;
    }
}
