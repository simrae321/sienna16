/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* One FM voice: see fm.h.
 *
 * The level, envelope, velocity, level-scaling, LFO, pitch-envelope and frequency curves follow the
 * DX7's measured behaviour as published in the Music Synthesizer for Android project (R. Levien,
 * Apache 2.0), whose figures the Dexed emulator also uses: the output-level table below level 20,
 * the envelope's rate steps and attack shape, the 4 pi limit on modulation, the feedback scaling,
 * the detune curve, the velocity table, the exponential level-scaling table, the LFO's speeds and
 * delay, and the pitch envelope's rates and levels. The amount of tremolo for each amplitude
 * modulation sensitivity is this project's own choice (the published figures are rough there).
 * The code is this project's own. */
#include "fm.h"
#include "analog.h"
#include "pluck.h"
#include <math.h>
#include <string.h>
#include <stdint.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define FM_HOT IRAM_ATTR                        /* the operator loop: in internal RAM (a few hundred bytes) */
#else
#define FM_HOT
#endif

/* ------------------------------------------------------------ the sine table
 * 1024 points of sin, 2^30 full scale, and the step to the next point, so an oscillator reads it
 * with interpolation: the top 10 bits of the phase choose the point, the next 8 how far to the next. */
#define SINE_BITS 10
#define SINE_N    (1 << SINE_BITS)
static int32_t s_sin[SINE_N], s_dsin[SINE_N];
static float s_fs = 48000.0f;

static inline int32_t FM_HOT sine(uint32_t p)
{
    const uint32_t i = p >> (32 - SINE_BITS);
    const int32_t f = (int32_t)((p >> (32 - SINE_BITS - 8)) & 0xFF);
    return s_sin[i] + ((s_dsin[i] * f) >> 8);
}

/* sin(phase + mod) times gain: mod in 2^24 to a cycle, gain 2^26 to a cycle, out 2^24 to a cycle */
static inline int32_t FM_HOT osc(uint32_t phase, int32_t mod, int32_t gain)
{
    const int32_t s = sine(phase + ((uint32_t)mod << 8));
    return (int32_t)(((int64_t)s * gain) >> 32);
}

/* the operators' other waves (fm.h), made from the sine as they're needed: 0 is the sine itself */
static inline int32_t FM_HOT wave(uint32_t p, int w)
{
    if (w >= 4) {                               /* 5..8: twice as fast, in the first half only */
        if (p & 0x80000000u) return 0;
        p <<= 1;
        w -= 4;
    }
    const int32_t s = sine(p);
    switch (w) {
    case 1: return (s >> 15) * ((s < 0 ? -s : s) >> 15);                  /* peaked (15 bits each: plenty) */
    case 2: return s > 0 ? s : 0;                                          /* half */
    case 3: return s > 0 ? (s >> 15) * (s >> 15) : 0;                      /* half peaked */
    default: return s;
    }
}
static inline int32_t FM_HOT oscw(uint32_t phase, int32_t mod, int32_t gain, int w)
{
    if (!w) return osc(phase, mod, gain);
    const int32_t s = wave(phase + ((uint32_t)mod << 8), w);
    return (int32_t)(((int64_t)s * gain) >> 32);
}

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

/* ------------------------------------------------------------ levels
 * Levels are on a log scale, 256 steps to a doubling of amplitude. An operator's amplitude, in
 * cycles of phase shift when it's a modulator, is 2^((level - 3584) / 256): with its output level
 * and envelope both at 99, the level is 3840 and the amplitude 2 cycles (4 pi radians). */
#define LVL_ZERO_DB 3584.0f
#define LVL_MIN     16.0f                       /* the bottom of the envelope: about -84 dB */
#define LVL_JUMP    1716.0f                     /* an attack starts from here at least */
#define GAIN_ONE    67108864.0f                 /* 2^26: an amplitude of one cycle */
#define GAIN_QUIET  (GAIN_ONE / 4096)           /* below this an operator can't be heard, nor heard to modulate */

static const uint8_t s_low_levels[20] = { 0, 5, 9, 13, 17, 20, 23, 25, 27, 29, 31, 33, 35, 37, 39, 41, 42, 43, 45, 46 };
int fm_scale_level(int l)
{
    if (l < 0) l = 0;
    if (l > 99) l = 99;
    return l >= 20 ? l + 28 : s_low_levels[l];
}

/* velocity: how much louder or quieter than at about 100, in level steps, for a sensitivity 0..7 */
static const uint8_t s_velocity[64] = {
    0, 70, 86, 97, 106, 114, 121, 126, 132, 138, 142, 148, 152, 156, 160, 163,
    166, 170, 173, 174, 178, 181, 184, 186, 189, 190, 194, 196, 198, 200, 202, 205,
    206, 209, 211, 214, 216, 218, 220, 222, 224, 225, 227, 229, 230, 232, 233, 235,
    237, 238, 240, 241, 242, 243, 244, 246, 246, 248, 249, 250, 251, 252, 253, 254,
};
int fm_velocity_offset(int vel, int sens)
{
    vel = vel < 0 ? 0 : vel > 127 ? 127 : vel;
    int v = (int)s_velocity[vel >> 1] - 239;
    return ((sens * v + 7) >> 3) << 4;
}

/* keyboard level scaling: either side of the break point, by depth, on a curve:
 * 0 -LIN, 1 -EXP, 2 +EXP, 3 +LIN (as the DX7 numbers them) */
static const uint8_t s_exp_scale[33] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 14, 16, 19, 23, 27, 33, 39, 47, 56, 66,
    80, 94, 110, 126, 142, 158, 174, 190, 206, 222, 238, 250,
};
static int scale_curve(int group, int depth, int curve)
{
    int s;
    if (curve == 0 || curve == 3) s = (group * depth * 329) >> 12;
    else s = (s_exp_scale[group > 32 ? 32 : group] * depth * 329) >> 15;
    return curve < 2 ? -s : s;
}
int fm_level_scaling(const uint8_t *p, int note)
{
    int off = note - p[FM_OP_BP] - 17;
    if (off >= 0) return scale_curve((off + 1) / 3, p[FM_OP_RD], p[FM_OP_RC] & 3);
    return scale_curve(-(off - 1) / 3, p[FM_OP_LD], p[FM_OP_LC] & 3);
}

/* ------------------------------------------------------------ envelopes */
static int qrate(int rate, int add)
{
    int q = ((rate > 99 ? 99 : rate) * 41 >> 6) + add;
    return q > 63 ? 63 : q < 0 ? 0 : q;
}

/* the macros (step 5): on every patch, without changing it */
static float s_bright_u;                        /* added to every modulator's level */
static int s_attack_q, s_release_q;             /* added to the attack (rate 1) and release (rate 4) */
static int s_decay_q;                           /* added to the decay (rates 2 and 3) */
static float s_vib_oct;                         /* the Vibrato macro: a sine at the LFO's speed, in octaves */
static float s_lfo_mul = 1.0f;                  /* the Vibrato speed macro: times the LFO's speed */
static float s_det_mul[6] = { 1, 1, 1, 1, 1, 1 };   /* the Detune macro: each operator a little off */
static float s_vel_mul = 1.0f;                  /* the Velocity macro: times the velocity's effect */

/* The click guard (step 5): a carrier's gain may change by at most full scale in 3 ms, so a note
 * can't start or stop with a step. INT32_MAX: off. */
static int32_t s_guard = INT32_MAX;
void fm_click_guard(bool on)
{
    s_guard = on ? (int32_t)(2.0f * GAIN_ONE * (float)FM_BLOCK / (0.003f * s_fs)) : INT32_MAX;
}

void fm_macros(float brightness_steps, int attack_q, int release_q)
{
    s_bright_u = brightness_steps;
    s_attack_q = attack_q;
    s_release_q = release_q;
}

void fm_play_macros(int decay_q, float vibrato_cents, float vibrato_speed, float detune_cents, float velocity)
{
    s_decay_q = decay_q;
    s_vib_oct = vibrato_cents / 1200.0f;
    s_lfo_mul = vibrato_speed;
    static const float spread[6] = { 1.0f, -1.0f, 0.7f, -0.7f, 0.4f, -0.4f };   /* op 1 sharp, op 2 flat ... */
    for (int k = 0; k < 6; k++) s_det_mul[k] = exp2f(spread[k] * detune_cents / 1200.0f);
    s_vel_mul = velocity;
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
    const int macro = stage == 0 ? s_attack_q : stage == 3 ? s_release_q : s_decay_q;
    e->rate = fm_rate_per_s(p[FM_OP_R1 + stage], e->qrate_add + macro) / s_fs;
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

/* the gain for a level (less any tremolo), 2^26 to a cycle; 0 if it couldn't be heard */
static int32_t level_gain(float level)
{
    if (level <= LVL_MIN) return 0;
    float g = exp2f((level - LVL_ZERO_DB) * (1.0f / 256.0f)) * GAIN_ONE;
    return g < GAIN_QUIET ? 0 : (int32_t)g;
}

/* ------------------------------------------------------------ the pitch envelope (in octaves) */
static const uint8_t s_penv_rate[100] = {
    1, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14,
    14, 15, 16, 16, 17, 18, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 30, 31, 33, 34, 36, 37, 38,
    39, 41, 42, 44, 46, 47, 49, 51, 53, 54, 56, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76, 79, 82, 85,
    88, 91, 94, 98, 102, 106, 110, 115, 120, 125, 130, 135, 141, 147, 153, 159, 165, 171, 178, 185,
    193, 202, 211, 232, 243, 254, 255,
};
static const int8_t s_penv_level[100] = {
    -128, -116, -104, -95, -85, -76, -68, -61, -56, -52, -49, -46, -43, -41, -39, -37, -35, -33, -32,
    -31, -30, -29, -28, -27, -26, -25, -24, -23, -22, -21, -20, -19, -18, -17, -16, -15, -14, -13, -12,
    -11, -10, -9, -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 38, 40, 43, 46, 49,
    53, 58, 65, 73, 82, 92, 103, 115, 127,
};
float fm_penv_octaves(int level) { return s_penv_level[level > 99 ? 99 : level] * (1.0f / 32.0f); }

static void penv_stage(fm_pitch_env_t *e, const uint8_t *patch, int stage)
{
    e->stage = stage;
    if (stage > 3) return;
    e->target = fm_penv_octaves(patch[FM_PL1 + stage]);
    e->rising = e->target > e->level;
    int r = patch[FM_PR1 + stage];
    e->rate = s_penv_rate[r > 99 ? 99 : r] / 21.3f / s_fs;    /* octaves a sample */
}

static void penv_run(fm_pitch_env_t *e, const uint8_t *patch, int n)
{
    if (e->stage > 3) return;
    const float d = e->rate * (float)n;
    bool done;
    if (e->rising) { e->level += d; done = e->level >= e->target; }
    else { e->level -= d; done = e->level <= e->target; }
    if (done) {
        e->level = e->target;
        if (e->stage < 2 || e->stage == 3) penv_stage(e, patch, e->stage + 1);   /* holds at level 3 while held */
    }
}

/* ------------------------------------------------------------ the LFO (one, for all the voices) */
static fm_lfo_t s_lfo;                          /* the shared one (voices with no LFO of their own) */
#define LFO_OF(v) ((v)->lfo ? (v)->lfo : &s_lfo)

static float lfo_unit(void) { return (float)FM_BLOCK * 25190424.0f / s_fs; }

static int lfo_speed(int speed)
{
    speed = speed > 99 ? 99 : speed;
    int sr = speed == 0 ? 1 : (165 * speed) >> 6;
    return sr * (sr < 160 ? 11 : (11 + ((sr - 160) >> 4)));
}

float fm_lfo_hz(int speed) { return (float)lfo_speed(speed) * 25190424.0f / 4294967296.0f; }

void fm_lfo_patch_of(fm_lfo_t *l, const uint8_t *p)
{
    l->inc = (uint32_t)(lfo_unit() * (float)lfo_speed(p[FM_LFS]));
    int a = 99 - (p[FM_LFD] > 99 ? 99 : p[FM_LFD]);
    if (a == 99) l->delay1 = l->delay2 = 0xFFFFFFFFu;   /* no delay */
    else {
        a = (16 + (a & 15)) << (1 + (a >> 4));
        l->delay1 = (uint32_t)(lfo_unit() * (float)a);
        a &= 0xFF80;
        if (a < 0x80) a = 0x80;
        l->delay2 = (uint32_t)(lfo_unit() * (float)a);
    }
    l->wave = p[FM_LFW] > 5 ? 0 : p[FM_LFW];
    l->sync = p[FM_LFKS] & 1;
    l->pmd = (float)((p[FM_LPMD] > 99 ? 99 : p[FM_LPMD]) * 165 >> 7);
    l->amd = (float)((p[FM_LAMD] > 99 ? 99 : p[FM_LAMD]) * 165 >> 7);
}

void fm_lfo_wheel_of(fm_lfo_t *l, int v) { l->wheel = (float)(v < 0 ? 0 : v > 127 ? 127 : v); }
float fm_lfo_value(void) { return s_lfo.value; }
void fm_lfo_patch(const uint8_t *p) { fm_lfo_patch_of(&s_lfo, p); }
void fm_lfo_wheel(int v) { fm_lfo_wheel_of(&s_lfo, v); }
void fm_lfo_block(void) { fm_lfo_block_of(&s_lfo); }

void fm_lfo_block_of(fm_lfo_t *l)
{
    const uint32_t before = l->phase;
    l->phase += s_lfo_mul == 1.0f ? l->inc : (uint32_t)((float)l->inc * s_lfo_mul);
    const uint32_t p = l->phase;
    const float x = (float)p * (1.0f / 4294967296.0f);  /* 0..1 through the cycle */
    l->sine = s_vib_oct > 0.0f ? sinf(2.0f * (float)M_PI * x) : 0.0f;
    switch (l->wave) {
    case 0: l->value = x < 0.5f ? 2.0f * x : 2.0f - 2.0f * x; break;                  /* triangle */
    case 1: l->value = (float)((~p ^ 0x80000000u) >> 8) * (1.0f / 16777216.0f); break; /* saw down */
    case 2: l->value = (float)((p ^ 0x80000000u) >> 8) * (1.0f / 16777216.0f); break;  /* saw up */
    case 3: l->value = p < 0x80000000u ? 1.0f : 0.0f; break;                         /* square */
    case 4: l->value = 0.5f + 0.5f * sinf(2.0f * (float)M_PI * x); break;            /* sine */
    default:                                                                            /* sample and hold */
        if (p < before) l->rnd = (uint8_t)(l->rnd * 179 + 17);
        l->value = (float)((l->rnd ^ 0x80) + 1) * (1.0f / 256.0f);
        break;
    }
}

/* how far through the LFO's delay this voice is, 0..1, moving it on a block */
static float lfo_delay(fm_voice_t *v)
{
    const fm_lfo_t *l = LFO_OF(v);
    uint64_t d = (uint64_t)v->lfo_delay + (v->lfo_delay < 0x80000000u ? l->delay1 : l->delay2);
    if (d >= 0x100000000ull) { v->lfo_delay = 0xFFFFFFFFu; return 1.0f; }
    v->lfo_delay = (uint32_t)d;
    if (d < 0x80000000u) return 0.0f;
    return (float)(d - 0x80000000u) * (1.0f / 2147483648.0f);
}

/* the voice's vibrato sensitivity (LPMS 0..7) and the operators' tremolo (AMS 0..3) */
static const uint8_t s_pms[8] = { 0, 10, 20, 33, 55, 92, 153, 255 };
static const float s_ams[4] = { 0.0f, 530.0f, 875.0f, 2048.0f };   /* level steps at full depth: 12, 20, 48 dB */

/* ------------------------------------------------------------ frequencies */
static float op_hz(const uint8_t *p, int note)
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
    return base * exp2f(d) * coarse * (1.0f + p[FM_OP_FF] * 0.01f);
}

static float hz_inc(float hz) { return hz / s_fs * 4294967296.0f; }

/* a phase step, kept below half the sample rate */
static uint32_t to_inc(float f) { return f >= 0.49f * 4294967296.0f ? (uint32_t)(0.49f * 4294967296.0f) : (uint32_t)f; }

/* ------------------------------------------------------------ the voice */
void fm_init(float fs)
{
    s_fs = fs;
    for (int i = 0; i < SINE_N; i++) s_sin[i] = (int32_t)lrint(sin(2.0 * M_PI * i / SINE_N) * 1073741824.0);
    for (int i = 0; i < SINE_N; i++) s_dsin[i] = s_sin[(i + 1) & (SINE_N - 1)] - s_sin[i];
    memset(&s_lfo, 0, sizeof(s_lfo));
    fm_macros(0.0f, 0, 0);
    fm_play_macros(0, 0.0f, 1.0f, 0.0f, 1.0f);
    uint8_t init[FM_VOICE_SIZE];
    fm_init_voice(init);
    fm_lfo_patch(init);
}

static int transposed(const uint8_t *patch, int note)
{
    int n = note + (int)patch[FM_TRNSP] - 24;
    return n < 0 ? 0 : n > 127 ? 127 : n;
}

/* an operator's level and frequency for this note (at the start, or after an edit) */
static void op_setup(fm_op_t *o, const uint8_t *p, int n, int vel)
{
    int x = n / 3 - 7;
    x = x < 0 ? 0 : x > 31 ? 31 : x;
    o->env.qrate_add = (p[FM_OP_RS] * x) >> 3;
    int ol = fm_scale_level(p[FM_OP_OL]) + fm_level_scaling(p, n);
    ol = (ol > 127 ? 127 : ol) << 5;
    ol += (int)lroundf((float)fm_velocity_offset(vel, p[FM_OP_KVS] & 7) * s_vel_mul);
    o->env.out_level = (float)(ol < 0 ? 0 : ol);
    o->base_inc = hz_inc(op_hz(p, n));
    if (p[FM_OP_MODE]) o->inc = to_inc(o->base_inc);
}

void fm_voice_on(fm_voice_t *v, const uint8_t *patch, int note, int vel)
{
    const bool fresh = !v->active;
    /* the same note again while it still sounds: its operators' phases left where they are, whatever
     * the patch's key sync, or their waves would jump (a click on every quick repeat) */
    bool quiet = true;
    for (int k = 0; k < FM_OPS && !fresh; k++) if (v->op[k].gain >= (int32_t)GAIN_QUIET) quiet = false;
    v->patch = patch;
    v->note = note;
    v->vel = vel;
    v->held = true;
    v->active = true;
    if (fresh) v->bend = 1.0f;
    int n = transposed(patch, note);
    for (int k = 0; k < FM_OPS; k++) {
        fm_op_t *o = &v->op[k];
        const uint8_t *p = patch + fm_op_offset(k + 1, 0);
        if (fresh) { o->env.level = 0.0f; o->gain = 0; }
        if (fresh || (patch[FM_OKS] && quiet)) o->phase = 0;
        op_setup(o, p, n, vel);
        o->inc = to_inc(o->base_inc);
        env_stage(&o->env, p, 0);
    }
    if (fresh) { v->fb1 = v->fb2 = 0; v->penv.level = fm_penv_octaves(patch[FM_PL1 + 3]); }
    penv_stage(&v->penv, patch, 0);
    v->lfo_delay = 0;
    fm_lfo_t *l = LFO_OF(v);
    if (l->sync) l->phase = 0x7FFFFFFFu;  /* key sync: the LFO starts afresh, half way through */
}

void fm_voice_refresh(fm_voice_t *v)
{
    if (!v->active) return;
    const int n = transposed(v->patch, v->note);
    for (int k = 0; k < FM_OPS; k++) {
        fm_op_t *o = &v->op[k];
        const uint8_t *p = v->patch + fm_op_offset(k + 1, 0);
        op_setup(o, p, n, v->vel);
        if (o->env.stage <= 3) env_stage(&o->env, p, o->env.stage);   /* the same stage, to its new level */
    }
    if (v->penv.stage <= 3) penv_stage(&v->penv, v->patch, v->penv.stage);
}

void fm_voice_off(fm_voice_t *v)
{
    v->held = false;
    for (int k = 0; k < FM_OPS; k++)
        if (v->op[k].env.stage < 3) env_stage(&v->op[k].env, v->patch + fm_op_offset(k + 1, 0), 3);
    if (v->penv.stage < 3) penv_stage(&v->penv, v->patch, 3);
}

void fm_voice_pitch(fm_voice_t *v, float ratio)
{
    if (v->active) v->bend = ratio;             /* used from the next block */
}

/* ------------------------------------------------------------ working out a block */
/* a whole block of one operator, its input (or NULL) given */
static void FM_HOT op_block(fm_op_t *o, const int32_t *in, int32_t *out, int32_t g0, int32_t g1, int w)
{
    uint32_t ph = o->phase;
    const uint32_t inc = o->inc;
    if (g0 == 0 && g1 == 0) {                   /* silent: just keep the phase turning */
        memset(out, 0, sizeof(int32_t) * FM_BLOCK);
        o->phase = ph + inc * FM_BLOCK;
        return;
    }
    const int32_t dg = (g1 - g0) / FM_BLOCK;
    int32_t g = g0;
    if (w) {                                    /* another wave: a loop for each (the sine's below stay as fast as ever) */
#define WAVE_LOOP(W) for (int i = 0; i < FM_BLOCK; i++) { g += dg; out[i] = oscw(ph, in ? in[i] : 0, g, W); ph += inc; } break
        switch (w) {
        case 1: WAVE_LOOP(1); case 2: WAVE_LOOP(2); case 3: WAVE_LOOP(3); case 4: WAVE_LOOP(4);
        case 5: WAVE_LOOP(5); case 6: WAVE_LOOP(6); default: WAVE_LOOP(7);
        }
#undef WAVE_LOOP
    } else if (in) {
        for (int i = 0; i < FM_BLOCK; i++) { g += dg; out[i] = osc(ph, in[i], g); ph += inc; }
    } else {
        for (int i = 0; i < FM_BLOCK; i++) { g += dg; out[i] = osc(ph, 0, g); ph += inc; }
    }
    o->phase = ph;
}

bool fm_voice_render_pan(fm_voice_t *v, float *restrict out, float *restrict left, float *restrict right, float gl, float gr)
{
    static fm_scratch_t w;                      /* static, off the audio task's small stack */
    return fm_voice_render_with(v, &w, out, left, right, gl, gr);
}

bool fm_voice_render_with(fm_voice_t *v, fm_scratch_t *w, float *restrict out, float *restrict left,
                          float *restrict right, float gl, float gr)
{
    if (!v->active) return false;
    const uint8_t *patch = v->patch;
    const alg_t *a = &s_alg[patch[FM_ALG] & 31];
    const int fb = patch[FM_FB] & 7;
    const int fbs = fb ? 9 - fb : 31;           /* feedback: the sum of the last two outputs, shifted down */

    /* the LFO, the pitch envelope and the bend, for this block */
    const float dl = lfo_delay(v);
    const fm_lfo_t *L = LFO_OF(v);
    const float lfo = L->value;
    const int pms = s_pms[patch[FM_LPMS] & 7];
    float pmd = L->pmd * dl;
    if (L->wheel > pmd) pmd = L->wheel;   /* the wheel: as if the depth were turned up */
    const float vib = pmd * (float)pms * (lfo - 0.5f) * (1.0f / 32768.0f)   /* octaves */
                    + s_vib_oct * L->sine;                                 /* and the Vibrato macro */
    penv_run(&v->penv, patch, FM_BLOCK);
    const float ratio = v->bend * exp2f(v->penv.level + vib);
    const float amod = L->amd * dl * lfo * (1.0f / 127.0f);              /* 0..1 */

    int32_t g0[FM_OPS], g1[FM_OPS];
    bool sounding = v->held;
    for (int k = 0; k < FM_OPS; k++) {
        fm_op_t *o = &v->op[k];
        const uint8_t *p = patch + fm_op_offset(k + 1, 0);
        g0[k] = o->gain;
        env_run(&o->env, p, FM_BLOCK);
        float level = o->env.level;
        if (!(a->carriers & (1u << k)) && level > LVL_MIN) level += s_bright_u;   /* the Brightness macro */
        if (amod > 0.0f) level -= amod * s_ams[p[FM_OP_AMS] & 3];
        int32_t g = level_gain(level);
        if (a->carriers & (1u << k)) {          /* the click guard: no faster than full scale in 3 ms */
            if (g > g0[k] && g - g0[k] > s_guard) g = g0[k] + s_guard;
            else if (g < g0[k] && g0[k] - g > s_guard) g = g0[k] - s_guard;
        }
        g1[k] = o->gain = g;
        if (!p[FM_OP_MODE]) o->inc = to_inc(o->base_inc * ratio * s_det_mul[k]);
        if ((a->carriers & (1u << k)) && (o->env.stage < 4 || g1[k] > 0)) sounding = true;
    }

    int32_t (*const buf)[FM_BLOCK] = w->buf;    /* the caller's working space */
    int32_t *const in = w->in;
    const int fo = a->fb_op - 1, fs = a->fb_src - 1;
    int done_to = FM_OPS;                       /* operators below this are still to do */
    if (fo != fs) {
        /* algorithms 4 and 6: feedback round a loop (6 -> 5 -> 4, or 6 -> 5), a sample at a time */
        int32_t d[FM_OPS], g[FM_OPS];
        uint32_t ph[FM_OPS];
        for (int k = fs; k <= fo; k++) { d[k] = (g1[k] - g0[k]) / FM_BLOCK; g[k] = g0[k]; ph[k] = v->op[k].phase; }
        int32_t y1 = v->fb1, y2 = v->fb2;
        for (int i = 0; i < FM_BLOCK; i++) {
            int32_t x = (y1 + y2) >> fbs;
            for (int k = fo; k >= fs; k--) {
                g[k] += d[k];
                x = oscw(ph[k], x, g[k], patch[fm_op_wave(k + 1)] & 7);
                ph[k] += v->op[k].inc;
                buf[k][i] = x;
            }
            y2 = y1;
            y1 = x;
        }
        v->fb1 = y1; v->fb2 = y2;
        for (int k = fs; k <= fo; k++) v->op[k].phase = ph[k];
        done_to = fs;
    }
    for (int k = done_to - 1; k >= 0; k--) {
        fm_op_t *o = &v->op[k];
        const unsigned m = a->mods[k];
        const int32_t *src = NULL;
        if (m) {
            if (!(m & (m - 1))) src = buf[__builtin_ctz(m)];   /* one modulator: its output as it is */
            else {
                memset(in, 0, sizeof(w->in));
                for (int j = k + 1; j < FM_OPS; j++)
                    if (m & (1u << j)) for (int i = 0; i < FM_BLOCK; i++) in[i] += buf[j][i];
                src = in;
            }
        }
        const int w = patch[fm_op_wave(k + 1)] & 7;
        if (k == fo && fb) {                    /* feeding back on itself, a sample at a time */
            uint32_t ph = o->phase;
            int32_t y1 = v->fb1, y2 = v->fb2;
            const int32_t dg = (g1[k] - g0[k]) / FM_BLOCK;
            int32_t g = g0[k];
            for (int i = 0; i < FM_BLOCK; i++) {
                g += dg;
                int32_t x = ((y1 + y2) >> fbs) + (src ? src[i] : 0);
                int32_t y = oscw(ph, x, g, w);
                ph += o->inc;
                y2 = y1;
                y1 = y;
                buf[k][i] = y;
            }
            o->phase = ph;
            v->fb1 = y1; v->fb2 = y2;
        } else op_block(o, src, buf[k], g0[k], g1[k], w);
    }

    /* the carriers, mixed: 2^24 to a cycle of amplitude, so one at full level is 2 << 24 */
    int32_t *const mix = w->mix;
    memset(mix, 0, sizeof(w->mix));
    for (int k = 0; k < FM_OPS; k++)
        if ((a->carriers & (1u << k)) && (g0[k] || g1[k]))
            for (int i = 0; i < FM_BLOCK; i++) mix[i] += buf[k][i];
    const float scale = FM_CARRIER_GAIN / 16777216.0f;
    if (left) {                                 /* placed left and right too (the stereo spread) */
        for (int i = 0; i < FM_BLOCK; i++) {
            const float x = (float)mix[i] * scale;
            out[i] += x;
            left[i] += gl * x;
            right[i] += gr * x;
        }
    } else
        for (int i = 0; i < FM_BLOCK; i++) out[i] += (float)mix[i] * scale;

    if (!sounding) v->active = false;
    return sounding;
}

bool fm_voice_render(fm_voice_t *v, float *out) { return fm_voice_render_pan(v, out, NULL, NULL, 0, 0); }

/* ------------------------------------------------------------ patches */
void fm_patch_name(const uint8_t *patch, char *out, int cap)
{
    if (an_patch_is(patch)) { an_patch_name(patch, out, cap); return; }   /* an analogue sound's (analog.h): 16 characters */
    if (pk_patch_is(patch)) { pk_patch_name(patch, out, cap); return; }   /* a strings sound's (pluck.h): likewise */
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
