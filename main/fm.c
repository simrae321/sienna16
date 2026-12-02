/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* One FM voice: see fm.h.
 *
 * The level, envelope and frequency curves follow the DX7's measured behaviour as published in the
 * Music Synthesizer for Android project (R. Levien, Apache 2.0), whose figures the Dexed emulator
 * also uses: the output-level table below level 20, the envelope's rate steps and its attack shape,
 * the 4 pi limit on modulation, the feedback scaling, and the detune curve. The code is this
 * project's own. */
#include "fm.h"
#include <math.h>
#include <string.h>

#define SINE_BITS 12
#define SINE_N    (1 << SINE_BITS)
static float s_sine[SINE_N + 1];                /* one cycle, and the first point again */
static float s_fs = 48000.0f;

/* ------------------------------------------------------------ the 32 algorithms
 * For each: the carriers, and for each operator, which operators modulate it (bit k-1: operator k).
 * Every modulator is numbered above the operator it modulates, so working from 6 down to 1 has
 * each operator's input ready in time. Feedback: into fb_op, from fb_src's output (the same
 * operator, except in algorithms 4 and 6, where it goes round a loop). */
#define B(n) (1u << ((n) - 1))
typedef struct {
    uint8_t carriers;
    uint8_t mods[FM_OPS];                       /* [0] operator 1 */
    uint8_t fb_op, fb_src;
} alg_t;

static const alg_t s_alg[32] = {
    /*  1 */ { B(1) | B(3),               { B(2), 0, B(4), B(5), B(6), 0 }, 6, 6 },
    /*  2 */ { B(1) | B(3),               { B(2), 0, B(4), B(5), B(6), 0 }, 2, 2 },
    /*  3 */ { B(1) | B(4),               { B(2), B(3), 0, B(5), B(6), 0 }, 6, 6 },
    /*  4 */ { B(1) | B(4),               { B(2), B(3), 0, B(5), B(6), 0 }, 6, 4 },
    /*  5 */ { B(1) | B(3) | B(5),        { B(2), 0, B(4), 0, B(6), 0 }, 6, 6 },
    /*  6 */ { B(1) | B(3) | B(5),        { B(2), 0, B(4), 0, B(6), 0 }, 6, 5 },
    /*  7 */ { B(1) | B(3),               { B(2), 0, B(4) | B(5), 0, B(6), 0 }, 6, 6 },
    /*  8 */ { B(1) | B(3),               { B(2), 0, B(4) | B(5), 0, B(6), 0 }, 4, 4 },
    /*  9 */ { B(1) | B(3),               { B(2), 0, B(4) | B(5), 0, B(6), 0 }, 2, 2 },
    /* 10 */ { B(1) | B(4),               { B(2), B(3), 0, B(5) | B(6), 0, 0 }, 3, 3 },
    /* 11 */ { B(1) | B(4),               { B(2), B(3), 0, B(5) | B(6), 0, 0 }, 6, 6 },
    /* 12 */ { B(1) | B(3),               { B(2), 0, B(4) | B(5) | B(6), 0, 0, 0 }, 2, 2 },
    /* 13 */ { B(1) | B(3),               { B(2), 0, B(4) | B(5) | B(6), 0, 0, 0 }, 6, 6 },
    /* 14 */ { B(1) | B(3),               { B(2), 0, B(4), B(5) | B(6), 0, 0 }, 6, 6 },
    /* 15 */ { B(1) | B(3),               { B(2), 0, B(4), B(5) | B(6), 0, 0 }, 2, 2 },
    /* 16 */ { B(1),                      { B(2) | B(3) | B(5), 0, B(4), 0, B(6), 0 }, 6, 6 },
    /* 17 */ { B(1),                      { B(2) | B(3) | B(5), 0, B(4), 0, B(6), 0 }, 2, 2 },
    /* 18 */ { B(1),                      { B(2) | B(3) | B(4), 0, 0, B(5), B(6), 0 }, 3, 3 },
    /* 19 */ { B(1) | B(4) | B(5),        { B(2), B(3), 0, B(6), B(6), 0 }, 6, 6 },
    /* 20 */ { B(1) | B(2) | B(4),        { B(3), B(3), 0, B(5) | B(6), 0, 0 }, 3, 3 },
    /* 21 */ { B(1) | B(2) | B(4) | B(5), { B(3), B(3), 0, B(6), B(6), 0 }, 3, 3 },
    /* 22 */ { B(1) | B(3) | B(4) | B(5), { B(2), 0, B(6), B(6), B(6), 0 }, 6, 6 },
    /* 23 */ { B(1) | B(2) | B(4) | B(5), { 0, B(3), 0, B(6), B(6), 0 }, 6, 6 },
    /* 24 */ { 0x1F,                      { 0, 0, B(6), B(6), B(6), 0 }, 6, 6 },
    /* 25 */ { 0x1F,                      { 0, 0, 0, B(6), B(6), 0 }, 6, 6 },
    /* 26 */ { B(1) | B(2) | B(4),        { 0, B(3), 0, B(5) | B(6), 0, 0 }, 6, 6 },
    /* 27 */ { B(1) | B(2) | B(4),        { 0, B(3), 0, B(5) | B(6), 0, 0 }, 3, 3 },
    /* 28 */ { B(1) | B(3) | B(6),        { B(2), 0, B(4), B(5), 0, 0 }, 5, 5 },
    /* 29 */ { B(1) | B(2) | B(3) | B(5), { 0, 0, B(4), 0, B(6), 0 }, 6, 6 },
    /* 30 */ { B(1) | B(2) | B(3) | B(6), { 0, 0, B(4), B(5), 0, 0 }, 5, 5 },
    /* 31 */ { 0x1F,                      { 0, 0, 0, 0, B(6), 0 }, 6, 6 },
    /* 32 */ { 0x3F,                      { 0, 0, 0, 0, 0, 0 }, 6, 6 },
};

bool fm_alg_carrier(int alg, int op) { return (s_alg[alg & 31].carriers >> (op - 1)) & 1; }
unsigned fm_alg_mods(int alg, int op) { return s_alg[alg & 31].mods[op - 1]; }
int fm_alg_fb_op(int alg) { return s_alg[alg & 31].fb_op; }
int fm_alg_fb_src(int alg) { return s_alg[alg & 31].fb_src; }

/* ------------------------------------------------------------ levels and envelopes
 * Levels are on a log scale, 256 steps to a doubling of amplitude. An operator's amplitude, in
 * cycles of phase shift when it's a modulator, is 2^((level - 3584) / 256): with its output level
 * and envelope both at 99, the level is 3840 and the amplitude 2 cycles (4 pi radians). */
#define LVL_ZERO_DB 3584.0f
#define LVL_MIN     16.0f                       /* the bottom of the envelope: about -84 dB */
#define LVL_JUMP    1716.0f                     /* an attack starts from here at least */

static const uint8_t s_low_levels[20] = { 0, 5, 9, 13, 17, 20, 23, 25, 27, 29, 31, 33, 35, 37, 39, 41, 42, 43, 45, 46 };
int fm_scale_level(int l)
{
    if (l < 0) l = 0;
    if (l > 99) l = 99;
    return l >= 20 ? l + 28 : s_low_levels[l];
}

/* A rate (0..99) with rate scaling, as level steps a second. Four rates to a doubling of speed. */
static int qrate(int rate, int add)
{
    int q = ((rate > 99 ? 99 : rate) * 41 >> 6) + add;
    return q > 63 ? 63 : q;
}
float fm_rate_per_s(int rate, int add)
{
    int q = qrate(rate, add);
    return (float)((4 + (q & 3)) << (2 + (q >> 2))) * (44100.0f / 65536.0f);
}

static float env_target(const fm_env_t *e, int level)
{
    float t = (float)((fm_scale_level(level) >> 1) << 6) + e->out_level - 4256.0f;
    return t < LVL_MIN ? LVL_MIN : t;
}

static void env_stage(fm_env_t *e, const uint8_t *p, int stage)
{
    e->stage = stage;
    if (stage > 3) return;
    e->target = env_target(e, p[FM_OP_L1 + stage]);
    e->rising = e->target > e->level;
    e->rate = fm_rate_per_s(p[FM_OP_R1 + stage], e->qrate_add) / s_fs;
}

/* move on by n samples */
static void env_run(fm_env_t *e, const uint8_t *p, int n)
{
    if (e->stage > 3) return;
    if (e->rising) {
        if (e->level < LVL_JUMP) e->level = LVL_JUMP;
        /* the attack slows as it nears the top: its speed is (17 - doublings) times the rate */
        float k = floorf(17.0f - e->level * (1.0f / 256.0f));
        e->level += k * e->rate * (float)n;
        if (e->level >= e->target) {
            e->level = e->target;
            if (e->stage < 2 || e->stage == 3) env_stage(e, p, e->stage + 1);
        }
    } else {
        e->level -= e->rate * (float)n;
        if (e->level <= e->target) {
            e->level = e->target;
            if (e->stage < 2 || e->stage == 3) env_stage(e, p, e->stage + 1);
        }
    }
}

static float env_gain(const fm_env_t *e)
{
    return e->level <= LVL_MIN ? 0.0f : exp2f((e->level - LVL_ZERO_DB) * (1.0f / 256.0f));
}

/* ------------------------------------------------------------ frequencies */
static float op_hz(const uint8_t *p, int note, float bend)
{
    int det = p[FM_OP_DET] - 7;
    if (p[FM_OP_MODE]) {                        /* fixed: 1, 10, 100 or 1000 Hz, times up to 9.772 */
        float hz = powf(10.0f, (float)(p[FM_OP_FC] & 3) + p[FM_OP_FF] * 0.01f);
        return hz * exp2f(det * (13457.0f / 16777216.0f));
    }
    float base = 440.0f * exp2f((note - 69) / 12.0f);
    float lf = log2f(base);                     /* detune is wider for low notes, as on the DX7 */
    float d = det * (0.0209f / 7.0f) * expf(-0.396f * lf) * lf;
    float coarse = p[FM_OP_FC] ? (float)p[FM_OP_FC] : 0.5f;
    return base * exp2f(d) * bend * coarse * (1.0f + p[FM_OP_FF] * 0.01f);
}

static uint32_t hz_inc(float hz)
{
    double x = hz / s_fs;
    if (x > 0.49) x = 0.49;                     /* below half the sample rate */
    return (uint32_t)(x * 4294967296.0);
}

/* ------------------------------------------------------------ the voice */
void fm_init(float fs)
{
    s_fs = fs;
    for (int i = 0; i <= SINE_N; i++) s_sine[i] = sinf(2.0f * (float)M_PI * i / SINE_N);
}

static int transposed(const uint8_t *patch, int note)
{
    int n = note + (int)patch[FM_TRNSP] - 24;
    return n < 0 ? 0 : n > 127 ? 127 : n;
}

void fm_voice_on(fm_voice_t *v, const uint8_t *patch, int note, int vel)
{
    (void)vel;                                  /* step 4: velocity sensitivity */
    const bool fresh = !v->active;
    v->patch = patch;
    v->note = note;
    v->held = true;
    v->active = true;
    int n = transposed(patch, note);
    int x = n / 3 - 7;
    x = x < 0 ? 0 : x > 31 ? 31 : x;
    for (int k = 0; k < FM_OPS; k++) {
        fm_op_t *o = &v->op[k];
        const uint8_t *p = patch + fm_op_offset(k + 1, 0);
        if (fresh) { o->env.level = 0.0f; o->gain = 0.0f; }
        if (fresh || patch[FM_OKS]) o->phase = 0;
        o->env.qrate_add = (p[FM_OP_RS] * x) >> 3;
        o->env.out_level = (float)(fm_scale_level(p[FM_OP_OL]) << 5);
        o->inc = hz_inc(op_hz(p, n, 1.0f));
        env_stage(&o->env, p, 0);
    }
    if (fresh) v->fb1 = v->fb2 = 0.0f;
}

void fm_voice_off(fm_voice_t *v)
{
    v->held = false;
    for (int k = 0; k < FM_OPS; k++)
        if (v->op[k].env.stage < 3) env_stage(&v->op[k].env, v->patch + fm_op_offset(k + 1, 0), 3);
}

void fm_voice_pitch(fm_voice_t *v, float ratio)
{
    if (!v->active) return;
    int n = transposed(v->patch, v->note);
    for (int k = 0; k < FM_OPS; k++) {
        const uint8_t *p = v->patch + fm_op_offset(k + 1, 0);
        if (!p[FM_OP_MODE]) v->op[k].inc = hz_inc(op_hz(p, n, ratio));
    }
}

/* one sample of one operator: mod is the phase shift in cycles */
static inline float op_sample(uint32_t phase, float mod)
{
    uint32_t pm = phase + ((uint32_t)(int32_t)(mod * 16777216.0f) << 8);
    uint32_t i = pm >> (32 - SINE_BITS);
    float fr = (float)(pm & ((1u << (32 - SINE_BITS)) - 1)) * (1.0f / (float)(1u << (32 - SINE_BITS)));
    float a = s_sine[i];
    return a + (s_sine[i + 1] - a) * fr;
}

/* a whole block of one operator, its input (or NULL) given */
static void op_block(fm_op_t *o, const float *in, float *out, float g0, float g1)
{
    uint32_t ph = o->phase;
    const uint32_t inc = o->inc;
    if (g0 == 0.0f && g1 == 0.0f) {             /* silent: just keep the phase turning */
        memset(out, 0, sizeof(float) * FM_BLOCK);
        o->phase = ph + inc * FM_BLOCK;
        return;
    }
    const float dg = (g1 - g0) * (1.0f / FM_BLOCK);
    float g = g0;
    if (in) {
        for (int i = 0; i < FM_BLOCK; i++) { g += dg; out[i] = op_sample(ph, in[i]) * g; ph += inc; }
    } else {
        for (int i = 0; i < FM_BLOCK; i++) { g += dg; out[i] = op_sample(ph, 0.0f) * g; ph += inc; }
    }
    o->phase = ph;
}

bool fm_voice_render(fm_voice_t *v, float *out)
{
    if (!v->active) return false;
    const uint8_t *patch = v->patch;
    const alg_t *a = &s_alg[patch[FM_ALG] & 31];
    const int fb = patch[FM_FB] & 7;
    const float fbk = fb ? exp2f((float)(fb - 8)) * 0.5f : 0.0f;   /* on the sum of the last two outputs */
    float g0[FM_OPS], g1[FM_OPS];
    for (int k = 0; k < FM_OPS; k++) {
        fm_op_t *o = &v->op[k];
        g0[k] = o->gain;
        env_run(&o->env, patch + fm_op_offset(k + 1, 0), FM_BLOCK);
        g1[k] = o->gain = env_gain(&o->env);
    }

    static float buf[FM_OPS][FM_BLOCK];         /* static, off the audio task's small stack (one task renders) */
    static float in[FM_BLOCK];
    const int fo = a->fb_op - 1, fs = a->fb_src - 1;
    int done_to = FM_OPS;                       /* operators below this are still to do */
    if (fo != fs) {
        /* algorithms 4 and 6: feedback round a loop (6 -> 5 -> 4, or 6 -> 5), a sample at a time */
        float d[FM_OPS];
        uint32_t ph[FM_OPS];
        for (int k = fs; k <= fo; k++) { d[k] = (g1[k] - g0[k]) * (1.0f / FM_BLOCK); ph[k] = v->op[k].phase; }
        float y1 = v->fb1, y2 = v->fb2;
        for (int i = 0; i < FM_BLOCK; i++) {
            float x = (y1 + y2) * fbk;
            for (int k = fo; k >= fs; k--) {
                float g = g0[k] + d[k] * (float)(i + 1);
                x = op_sample(ph[k], x) * g;
                ph[k] += v->op[k].inc;
                buf[k][i] = x;
            }
            y2 = y1;
            y1 = x;
        }
        v->fb1 = y1; v->fb2 = y2;
        for (int k = fs; k <= fo; k++) v->op[k].phase = ph[k];
        for (int k = fo + 1; k < FM_OPS; k++) op_block(&v->op[k], NULL, buf[k], g0[k], g1[k]);  /* none, in 4 and 6 */
        done_to = fs;
    }
    for (int k = done_to - 1; k >= 0; k--) {
        fm_op_t *o = &v->op[k];
        const unsigned m = a->mods[k];
        const float *src = NULL;
        if (m) {
            if (!(m & (m - 1))) src = buf[__builtin_ctz(m)];   /* one modulator: its output as it is */
            else {
                memset(in, 0, sizeof(in));
                for (int j = k + 1; j < FM_OPS; j++)
                    if (m & (1u << j)) for (int i = 0; i < FM_BLOCK; i++) in[i] += buf[j][i];
                src = in;
            }
        }
        if (k == fo && fb) {                    /* feeding back on itself, a sample at a time */
            uint32_t ph = o->phase;
            float y1 = v->fb1, y2 = v->fb2;
            const float dg = (g1[k] - g0[k]) * (1.0f / FM_BLOCK);
            float g = g0[k];
            for (int i = 0; i < FM_BLOCK; i++) {
                g += dg;
                float x = (y1 + y2) * fbk + (src ? src[i] : 0.0f);
                float y = op_sample(ph, x) * g;
                ph += o->inc;
                y2 = y1;
                y1 = y;
                buf[k][i] = y;
            }
            o->phase = ph;
            v->fb1 = y1; v->fb2 = y2;
        } else op_block(o, src, buf[k], g0[k], g1[k]);
    }

    bool sounding = v->held;
    for (int k = 0; k < FM_OPS; k++) {
        if (!(a->carriers & (1u << k))) continue;
        for (int i = 0; i < FM_BLOCK; i++) out[i] += buf[k][i] * FM_CARRIER_GAIN;
        if (v->op[k].env.stage < 4 || g1[k] > 1e-4f) sounding = true;
    }
    if (!sounding) v->active = false;
    return sounding;
}

/* ------------------------------------------------------------ patches */
void fm_patch_name(const uint8_t *patch, char *out, int cap)
{
    int n = 0;
    for (int i = 0; i < FM_NAME_LEN && n < cap - 1; i++) {
        char c = (char)patch[FM_NAME + i];
        out[n++] = (c >= 32 && c < 127) ? c : ' ';
    }
    while (n > 0 && out[n - 1] == ' ') n--;     /* no trailing spaces */
    out[n] = 0;
}

void fm_init_voice(uint8_t *p)
{
    memset(p, 0, FM_VOICE_SIZE);
    for (int op = 1; op <= FM_OPS; op++) {
        uint8_t *o = p + fm_op_offset(op, 0);
        o[FM_OP_R1] = o[FM_OP_R2] = o[FM_OP_R3] = o[FM_OP_R4] = 99;
        o[FM_OP_L1] = o[FM_OP_L2] = o[FM_OP_L3] = 99;
        o[FM_OP_L4] = 0;
        o[FM_OP_BP] = 39;                       /* C3 */
        o[FM_OP_OL] = op == 1 ? 99 : 0;
        o[FM_OP_FC] = 1;
        o[FM_OP_DET] = 7;
    }
    for (int i = 0; i < 4; i++) { p[FM_PR1 + i] = 99; p[FM_PL1 + i] = 50; }
    p[FM_OKS] = 1;
    p[FM_LFS] = 35;
    p[FM_LFKS] = 1;
    p[FM_LPMS] = 3;
    p[FM_TRNSP] = 24;
    memcpy(p + FM_NAME, "INIT VOICE", FM_NAME_LEN);
}
