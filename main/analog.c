/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The analogue engine: see analog.h. Ported from Amber 16's engine.c (its voices, envelopes, LFOs and
 * modulation matrix); what was Amber's per-part state is an_sound_t (from the settings) and
 * an_part_t (the playing), so a voice can render on either core. */
#include "analog.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>

#define PI_F 3.14159265f
#define TWO_PI_F 6.28318531f
/* The level an analogue voice is made at: Amber's sounds, a note held, come out at about the same level
 * (RMS, the middle of each set) as Sienna's built-in FM sounds (test/analog_test.c measures it) */
#define AN_OUT_GAIN 0.12f

static float s_fs = 48000.0f, s_inv_fs = 1.0f / 48000.0f;
static uint32_t s_rand = 22222, s_rand2 = 44444;        /* (unison phases; each note's random value) */

enum { ENV_IDLE, ENV_ATTACK, ENV_DECAY, ENV_SUSTAIN, ENV_RELEASE };
enum { W_SAW, W_PULSE, W_TRI };
enum { F_LP12, F_LP24, F_HP, F_BP };

/* ------------------------------------------------------------ the settings */
typedef struct { const char *name; uint8_t initial; } def_t;
static const def_t s_def[AN_COUNT] = {
    [AN_CUTOFF]     = { "Cutoff",         66 },
    [AN_RESO]       = { "Resonance",      44 },
    [AN_FENV]       = { "Filter env",     64 },
    [AN_KEYTRACK]   = { "Key track",      64 },
    [AN_MIX]        = { "Osc 1 / osc 2",  56 },
    [AN_DETUNE]     = { "Detune",         47 },
    [AN_LFO_RATE]   = { "LFO rate",       96 },
    [AN_LFO_FILTER] = { "LFO > filter",    0 },
    [AN_GLIDE]      = { "Glide",           0 },
    [AN_AMP_A]      = { "Amp attack",     24 },
    [AN_AMP_D]      = { "Amp decay",      70 },
    [AN_AMP_S]      = { "Amp sustain",    89 },
    [AN_AMP_R]      = { "Amp release",    70 },
    [AN_FLT_A]      = { "Filter attack",  24 },
    [AN_FLT_D]      = { "Filter decay",   75 },
    [AN_FLT_S]      = { "Filter sustain", 25 },
    [AN_FLT_R]      = { "Filter release", 70 },
    [AN_VOLUME]     = { "Master vol",    123 },
    [AN_LFO_SHAPE]  = { "LFO shape",       0 },
    [AN_BEND_RANGE] = { "Bend range",     12 },
    [AN_VEL_AMP]    = { "Vel > loudness",127 },
    [AN_VEL_FILTER] = { "Vel > filter",    0 },
    [AN_OSC2_OCT]   = { "Osc 2 octave",   64 },
    [AN_VIB_DEPTH]  = { "Wheel > vibrato",32 },
    [AN_CHORUS]      = { "Chorus",          0 },
    [AN_CHORUS_RATE] = { "Chorus rate",    52 },
    [AN_DLY_TIME]    = { "Delay time",     90 },
    [AN_DLY_FB]      = { "Delay repeats",  50 },
    [AN_DLY_LEVEL]   = { "Delay level",     0 },
    [AN_REV_TIME]    = { "Reverb time",    60 },
    [AN_REV_TONE]    = { "Reverb tone",    70 },
    [AN_REV_LEVEL]   = { "Reverb level",    0 },
    [AN_OSC1_WAVE]   = { "Osc 1 wave",      0 },
    [AN_OSC2_WAVE]   = { "Osc 2 wave",     64 },
    [AN_PW]          = { "Pulse width",     0 },
    [AN_PWM]         = { "LFO > width",     0 },
    [AN_SUB]         = { "Sub osc",         0 },
    [AN_NOISE]       = { "Noise",           0 },
    [AN_FILTER_TYPE] = { "Filter type",     0 },
    [AN_WHEEL_FILTER] = { "Wheel > filter", 0 },
    [AN_WHEEL_WAH]    = { "Wheel > wah",    0 },
    [AN_AT_VIB]       = { "Touch > vibrato",0 },
    [AN_AT_FILTER]    = { "Touch > filter", 0 },
    [AN_AT_WAH]       = { "Touch > wah",    0 },
    [AN_ARP]          = { "Arpeggio",       0 },
    [AN_ARP_TEMPO]    = { "Tempo",         51 },
    [AN_ARP_DIV]      = { "Note value",    64 },
    [AN_ARP_OCT]      = { "Octaves",        0 },
    [AN_ARP_GATE]     = { "Note length",   56 },
    [AN_ARP_LATCH]    = { "Latch",          0 },
    [AN_ARP_SYNC]     = { "Sync",         127 },
    [AN_VOICE_MODE]   = { "Voices",         0 },
    [AN_UNISON]       = { "Unison",         0 },
    [AN_UNI_DETUNE]   = { "Unison detune", 40 },
    [AN_LEVEL]        = { "Patch level",  110 },
    [AN_LFO2_RATE]    = { "LFO 2 rate",    64 },
    [AN_LFO2_SHAPE]   = { "LFO 2 shape",    0 },
    [AN_LFO2_SYNC]    = { "LFO 2 start",    0 },
    [AN_LFO2_FADE]    = { "LFO 2 fade-in",  0 },
#define MOD_DEFS(n) [AN_MOD##n##_SRC] = { "Mod " #n " from", 0 }, [AN_MOD##n##_DST] = { "Mod " #n " to", 0 }, \
                    [AN_MOD##n##_AMT] = { "Mod " #n " amount", 64 },
    MOD_DEFS(1) MOD_DEFS(2) MOD_DEFS(3) MOD_DEFS(4) MOD_DEFS(5) MOD_DEFS(6)
#undef MOD_DEFS
    [AN_SYNC]         = { "Osc 2 sync",     0 },
    [AN_RING]         = { "Ring mod",       0 },
    [AN_DRIVE]        = { "Drive",          0 },
    [AN_DRIVE_TYPE]   = { "Drive type",     0 },
};
const char *an_param_name(int p) { return p >= 0 && p < AN_COUNT ? s_def[p].name : ""; }
uint8_t an_param_initial(int p) { return p >= 0 && p < AN_COUNT ? s_def[p].initial : 0; }

/* what the settings mean (Amber's) */
static inline float x01(const uint8_t *r, int p) { return r[p] / 127.0f; }
static float expo(const uint8_t *r, int p, float lo, float hi) { return lo * powf(hi / lo, x01(r, p)); }
static float attack_s(const uint8_t *r, int p) { return expo(r, p, 0.001f, 5.0f); }
static float decay_s(const uint8_t *r, int p)  { return expo(r, p, 0.005f, 8.0f); }
static int wave_of(const uint8_t *r, int p)    { return r[p] * 3 / 128; }
static const int s_uni_n[6] = { 1, 2, 3, 4, 6, 8 };
static const float s_mdst_scale[AN_MD_COUNT] = { 0, 12.0f, 12.0f, 0.45f, 1.0f, 6.0f, 1.0f, 1.0f, 1.0f, 1.0f, 3.0f, 1.0f, 1.0f, 1.0f };
static float mod_amt_raw(const uint8_t *r, int p)        /* -1..1, finer near the middle */
{
    float a = ((float)r[p] - 64.0f) / 63.0f;
    a = a < -1.0f ? -1.0f : a > 1.0f ? 1.0f : a;
    return a * fabsf(a);
}

/* ------------------------------------------------------------ an analogue sound in FM_VOICE_SIZE bytes */
bool an_patch_is(const uint8_t *p) { return p[AN_MARK_OFF] == 'A' && p[AN_MARK_OFF + 1] == 'N' && p[AN_MARK_OFF + 2] == 1; }

void an_patch_make(uint8_t *p, size_t size, const uint8_t raw[AN_COUNT], const char *name)
{
    memset(p, 0, size);
    for (int i = 0; i < AN_COUNT; i++) p[i] = raw[i] > 127 ? 127 : raw[i];
    for (int i = 0; i < AN_NAME_LEN; i++) {                   /* padded with spaces, as an FM name */
        const char c = name && i < (int)strlen(name) ? name[i] : ' ';
        p[AN_NAME_OFF + i] = (uint8_t)(c >= 32 && c < 127 ? c : ' ');
    }
    for (int i = 0; i < 10; i++) p[145 + i] = p[AN_NAME_OFF + i];   /* (and where an FM sound's name is: FM_NAME) */
    p[AN_MARK_OFF] = 'A';
    p[AN_MARK_OFF + 1] = 'N';
    p[AN_MARK_OFF + 2] = 1;
}

void an_patch_name(const uint8_t *p, char *out, int cap)
{
    int n = 0;
    for (int i = 0; i < AN_NAME_LEN && n < cap - 1; i++) {
        const char c = (char)p[AN_NAME_OFF + i];
        out[n++] = c >= 32 && c < 127 ? c : ' ';
    }
    while (n > 0 && out[n - 1] == ' ') n--;
    if (cap > 0) out[n] = 0;
}

void an_patch_describe(const uint8_t *p, char *out, int cap)
{
    static const char *const waves[3] = { "Saw", "Pulse", "Tri" };
    static const char *const filters[4] = { "LP 12", "Ladder 24", "HP", "BP" };
    static const char *const modes[3] = { "", "  Mono", "  Legato" };
    const int u = s_uni_n[p[AN_UNISON] * 6 / 128];
    char uni[16] = "";
    if (u > 1) snprintf(uni, sizeof(uni), "  x%d", u);
    snprintf(out, (size_t)cap, "Analogue   %s / %s   %s%s%s", waves[wave_of(p, AN_OSC1_WAVE)], waves[wave_of(p, AN_OSC2_WAVE)],
             filters[p[AN_FILTER_TYPE] * 4 / 128], modes[p[AN_VOICE_MODE] * 3 / 128], uni);
}

/* ------------------------------------------------------------ a sound, ready to play */
void an_init(float fs)
{
    s_fs = fs;
    s_inv_fs = 1.0f / fs;
}

static void env_coefs(float a, float d, float r, float tick, float *inc, float *dc, float *rc)
{
    *inc = 1.0f / fmaxf(a * tick, 1.0f);                      /* a straight attack */
    *dc = 1.0f - expf(-6.9f / fmaxf(d * tick, 1.0f));         /* decay and release: down 60 dB in their time */
    *rc = 1.0f - expf(-6.9f / fmaxf(r * tick, 1.0f));
}

void an_prepare(an_sound_t *s, const uint8_t *r, const an_macros_t *m)
{
    memset(s, 0, sizeof(*s));
    s->raw = r;
    env_coefs(attack_s(r, AN_AMP_A) * m->attack_mul, decay_s(r, AN_AMP_D) * m->decay_mul, decay_s(r, AN_AMP_R) * m->release_mul,
              s_fs, &s->a_inc, &s->a_dcoef, &s->a_rcoef);
    s->a_s = x01(r, AN_AMP_S);
    env_coefs(attack_s(r, AN_FLT_A) * m->attack_mul, decay_s(r, AN_FLT_D) * m->decay_mul, decay_s(r, AN_FLT_R) * m->release_mul,
              s_fs / AN_BLOCK, &s->f_inc, &s->f_dcoef, &s->f_rcoef);   /* (the filter's runs once a block) */
    s->f_s = x01(r, AN_FLT_S);
    s->cutoff = expo(r, AN_CUTOFF, 40.0f, 16000.0f) * exp2f(m->bright_oct);
    s->reso = x01(r, AN_RESO);
    s->k = 2.0f - 1.94f * s->reso;                            /* damping: 2 none, 0.06 near self-oscillation */
    s->kl = 3.9f * s->reso;                                   /* the ladder's feedback: 4 self-oscillates */
    s->fenv = 6.0f * x01(r, AN_FENV);
    s->keytrack = x01(r, AN_KEYTRACK);
    s->mixm = x01(r, AN_MIX);
    s->l1 = 0.9f * (1.0f - s->mixm);
    s->l2 = 0.9f * s->mixm;
    {
        const float x = x01(r, AN_DETUNE);
        const int o = r[AN_OSC2_OCT] < 43 ? -1 : r[AN_OSC2_OCT] < 85 ? 0 : 1;
        s->detune_ratio = exp2f((50.0f * x * x + m->detune_cents) / 1200.0f + (float)o);
    }
    s->bend_semis = (float)(1 + r[AN_BEND_RANGE] * 11 / 127);
    s->vib_max = 2.0f * x01(r, AN_VIB_DEPTH);
    s->lfo_hz = expo(r, AN_LFO_RATE, 0.1f, 20.0f);
    s->lfo_filt = 3.0f * x01(r, AN_LFO_FILTER);
    s->lfo_shape = r[AN_LFO_SHAPE] * 5 / 128;
    {
        const float g = r[AN_GLIDE] < 2 ? 0.0f : expo(r, AN_GLIDE, 0.005f, 1.0f);
        s->glide_coef = g > 0 ? 1.0f - expf(-(float)AN_BLOCK / (g * s_fs / 4.6f)) : 1.0f;   /* ~99 % there in g seconds */
    }
    {
        const float lv = r[AN_LEVEL] / 110.0f;                /* 110: 0 dB */
        s->gain = AN_OUT_GAIN * lv * lv;
    }
    s->w1 = wave_of(r, AN_OSC1_WAVE);
    s->w2 = wave_of(r, AN_OSC2_WAVE);
    s->pw = 0.5f - 0.45f * x01(r, AN_PW);
    s->pwm = 0.45f * x01(r, AN_PWM);
    s->sub = 0.9f * x01(r, AN_SUB);
    s->noise = 0.6f * x01(r, AN_NOISE) * x01(r, AN_NOISE);
    s->ftype = r[AN_FILTER_TYPE] * 4 / 128;
    {
        float a = x01(r, AN_VEL_AMP) * m->velocity_mul;
        s->vel_amp = a > 1.0f ? 1.0f : a;
        s->vel_oct = 4.0f * x01(r, AN_VEL_FILTER) * m->velocity_mul;
    }
    s->mode = r[AN_VOICE_MODE] * 3 / 128;
    s->uni = s_uni_n[r[AN_UNISON] * 6 / 128];
    s->uni_semis = 50.0f * x01(r, AN_UNI_DETUNE) / 100.0f;
    s->wheel_filt = 4.0f * x01(r, AN_WHEEL_FILTER);
    s->wheel_wah = 3.0f * x01(r, AN_WHEEL_WAH);
    s->at_vib = 2.0f * x01(r, AN_AT_VIB);
    s->at_filt = 4.0f * x01(r, AN_AT_FILTER);
    s->at_wah = 3.0f * x01(r, AN_AT_WAH);
    s->lfo2_hz = expo(r, AN_LFO2_RATE, 0.05f, 25.0f);
    s->lfo2_shape = r[AN_LFO2_SHAPE] * 7 / 128;
    s->lfo2_key = r[AN_LFO2_SYNC] >= 64;
    {
        const float fd = 6.0f * x01(r, AN_LFO2_FADE) * x01(r, AN_LFO2_FADE);
        s->lfo2_fade_inv = fd > 0.0f ? 1.0f / fd : 0.0f;
    }
    s->sync = r[AN_SYNC] >= 64;
    s->ring = 0.9f * x01(r, AN_RING);
    s->drive = x01(r, AN_DRIVE);
    s->drive_hard = r[AN_DRIVE_TYPE] >= 64;
    for (int i = 0; i < AN_MOD_SLOTS; i++) {
        const int sr = r[AN_MOD_SRC(i)] < AN_MS_COUNT ? r[AN_MOD_SRC(i)] : 0, d = r[AN_MOD_DST(i)] < AN_MD_COUNT ? r[AN_MOD_DST(i)] : 0;
        const float a = mod_amt_raw(r, AN_MOD_AMT(i));
        if (!sr || !d || a == 0.0f || sr == AN_MS_PAD_X || sr == AN_MS_PAD_Y) continue;   /* (no XY pad here: its routes rest at 0) */
        s->mod_src[s->nmod] = (uint8_t)sr;
        s->mod_dst[s->nmod] = (uint8_t)d;
        s->mod_amt[s->nmod] = a * s_mdst_scale[d];
        s->nmod++;
    }
}

/* ------------------------------------------------------------ a part */
void an_part_reset(an_part_t *p)
{
    memset(p, 0, sizeof(*p));
    p->last_pitch = -1.0f;
    p->lfo_rand = 22222;
    p->lfo2_rand = 33333;
    for (int k = 0; k < 8; k++) p->stack[k] = -1;
}

static inline float lfo2_value(int shape, float ph, float sh, float prev)
{
    switch (shape) {
    case 1:  return ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph;      /* triangle */
    case 2:  return 2.0f * ph - 1.0f;                                     /* saw up */
    case 3:  return 1.0f - 2.0f * ph;                                     /* saw down */
    case 4:  return ph < 0.5f ? 1.0f : -1.0f;                             /* square */
    case 5:  return sh;                                                   /* sample & hold */
    case 6: { float t = ph * ph * (3.0f - 2.0f * ph); return prev + (sh - prev) * t; }   /* smooth random */
    default: return sinf(TWO_PI_F * ph);
    }
}
static inline void lfo2_step(float *ph, float *sh, float *prev, uint32_t *rnd, float dph)
{
    *ph += dph;
    if (*ph >= 1.0f) {
        *ph -= (float)(int)*ph;
        *prev = *sh;
        *rnd = *rnd * 1664525u + 1013904223u;
        *sh = (float)(*rnd >> 8) / 8388608.0f - 1.0f;
    }
}

void an_part_block(an_part_t *p, const an_sound_t *s, float vib_semis, float vib_speed, an_ctrl_t *c)
{
    const float dt = AN_BLOCK * s_inv_fs;
    p->lfo_ph += s->lfo_hz * dt;
    if (p->lfo_ph >= 1.0f) {
        p->lfo_ph -= (float)(int)p->lfo_ph;
        p->lfo_rand = p->lfo_rand * 1664525u + 1013904223u;   /* the random shape: a new level each cycle */
        p->lfo_sh = (float)(p->lfo_rand >> 8) / 8388608.0f - 1.0f;
    }
    const float ph = p->lfo_ph;
    float lfo;
    switch (s->lfo_shape) {                                   /* all -1..1 */
    case 1:  lfo = ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph; break;
    case 2:  lfo = 1.0f - 2.0f * ph; break;
    case 3:  lfo = ph < 0.5f ? 1.0f : -1.0f; break;
    case 4:  lfo = p->lfo_sh; break;
    default: lfo = sinf(TWO_PI_F * ph); break;
    }
    lfo2_step(&p->lfo2_ph, &p->lfo2_sh, &p->lfo2_prev, &p->lfo2_rand, s->lfo2_hz * dt);   /* the free one */
    float vib = lfo * p->wheel * s->vib_max;                  /* the mod wheel brings in the vibrato */
    if (vib_semis > 0.0f) {                                   /* Sienna's Vibrato control: a sine at the LFO's speed */
        p->vib_ph += s->lfo_hz * vib_speed * dt;
        p->vib_ph -= (float)(int)p->vib_ph;
        vib += vib_semis * sinf(TWO_PI_F * p->vib_ph);
    }
    c->lfo = lfo;
    c->pitch_mod = p->bend * s->bend_semis + vib;
    c->lfo_oct = lfo * (s->lfo_filt + p->wheel * s->wheel_wah) + p->wheel * s->wheel_filt;
    c->touch = s->at_vib > 0.0f || s->at_filt > 0.0f || s->at_wah > 0.0f;
    const float pw = s->pw - s->pwm * (0.5f + 0.5f * lfo);    /* the LFO narrows the pulse */
    c->pw = pw < 0.03f ? 0.03f : pw;
    c->wheel = p->wheel;
    c->press = p->press;
    c->bend = p->bend;
}

/* ------------------------------------------------------------ voices */
void an_voice_init(an_voice_t *v, int i)
{
    memset(v, 0, sizeof(*v));
    v->ph1 = (float)((i * 7) % 16) / 16.0f;                   /* free-running: chords don't start in step */
    v->ph2 = (float)((i * 11) % 16) / 16.0f;
    v->nz = 12345u + 7919u * (uint32_t)i;
}

bool an_voice_active(const an_voice_t *v) { return v->amp_stage != ENV_IDLE; }

float an_uni_det(const an_sound_t *s, int k) { return s->uni < 2 ? 0.0f : s->uni_semis * (2.0f * (float)k / (float)(s->uni - 1) - 1.0f); }
float an_uni_gain(const an_sound_t *s) { return s->uni < 2 ? 1.0f : 1.0f / sqrtf((float)s->uni); }

void an_voice_start(an_voice_t *v, const uint8_t *patch, const an_sound_t *s, an_part_t *p,
                    int note, int vel, float det, float gain, bool retrig)
{
    const bool fresh = v->amp_stage == ENV_IDLE || v->s != s;  /* (from another sound: as a fresh voice) */
    if (fresh) {
        v->ic1 = v->ic2 = v->ic3 = v->ic4 = 0.0f;
        v->amp = v->flt = 0.0f;
        v->amp_stage = v->flt_stage = ENV_IDLE;
        v->o2_held = v->o2_dc = 0.0f;
        if (s->uni > 1) {                                     /* a stack: each voice from its own phase */
            s_rand = s_rand * 1664525u + 1013904223u;
            v->ph1 = (float)(s_rand >> 8) / 16777216.0f;
            s_rand = s_rand * 1664525u + 1013904223u;
            v->ph2 = (float)(s_rand >> 8) / 16777216.0f;
        }
    }
    /* a voice taken over keeps its envelope level and phases and attacks from there: no click */
    const float x = vel / 127.0f, a = s->vel_amp;
    v->patch = patch;
    v->s = s;
    v->note = (uint8_t)note;
    v->det = det;
    v->vel_gain = ((1.0f - a) + a * (0.25f + 0.75f * x * x)) * gain;
    v->vel_oct = s->vel_oct * x;
    v->press = 0.0f;
    v->velx = x;
    s_rand2 = s_rand2 * 1664525u + 1013904223u;
    v->rnd = (float)(s_rand2 >> 8) / 8388608.0f - 1.0f;
    if (fresh) v->mgain = -1.0f;
    const bool attack = retrig || fresh || v->amp_stage == ENV_RELEASE;
    if (attack) {                                             /* LFO 2: from the start, or in step with the free one */
        v->lfo2_age = 0.0f;
        if (s->lfo2_key) {
            v->lfo2_ph = 0.0f;
            v->lfo2_rand = (s_rand2 ^ 0x5bd1e995u) * 1664525u + 1013904223u;
            v->lfo2_sh = (float)(v->lfo2_rand >> 8) / 8388608.0f - 1.0f;
            v->lfo2_prev = 0.0f;
        } else {
            v->lfo2_ph = p->lfo2_ph; v->lfo2_sh = p->lfo2_sh; v->lfo2_prev = p->lfo2_prev; v->lfo2_rand = p->lfo2_rand;
        }
    }
    /* glide: from the last note played (in mono, from wherever the voice is) */
    if (s->mode == AN_POLY || fresh)
        v->pitch = (s->glide_coef < 1.0f && p->last_pitch >= 0.0f) ? p->last_pitch : (float)note;
    if (s->glide_coef >= 1.0f) v->pitch = (float)note;
    v->gate = true;
    if (attack) v->amp_stage = v->flt_stage = ENV_ATTACK;
}

void an_voice_release(an_voice_t *v)
{
    v->gate = false;
    if (v->amp_stage != ENV_IDLE) v->amp_stage = ENV_RELEASE;
    if (v->flt_stage != ENV_IDLE) v->flt_stage = ENV_RELEASE;
}

void an_voice_stop(an_voice_t *v)
{
    v->gate = false;
    v->amp_stage = v->flt_stage = ENV_IDLE;
    v->amp = v->flt = 0.0f;
}

/* PolyBLEP: smooths the step in a saw or square at the moment it happens */
static inline float polyblep(float t, float dt)
{
    if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}
static inline float osc(int w, float t, float dt, float pw)
{
    switch (w) {
    case W_PULSE: {
        float t2 = t + 1.0f - pw;
        if (t2 >= 1.0f) t2 -= 1.0f;
        return (t < pw ? 1.0f : -1.0f) + polyblep(t, dt) - polyblep(t2, dt) - (2.0f * pw - 1.0f);   /* no DC */
    }
    case W_TRI:
        return t < 0.5f ? 4.0f * t - 1.0f : 3.0f - 4.0f * t;
    default:
        return 2.0f * t - 1.0f - polyblep(t, dt);
    }
}
static inline float sat(float x)                              /* the ladder's input: a gentle cubic */
{
    if (x > 1.5f) x = 1.5f;
    if (x < -1.5f) x = -1.5f;
    return x - 0.148148f * x * x * x;
}
static inline float soft_clip(float x)
{
    if (x > 3.0f) x = 3.0f;
    if (x < -3.0f) x = -3.0f;
    const float y = x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
    return y > 1.0f ? 1.0f : y < -1.0f ? -1.0f : y;
}
static inline float drive_gain(float d) { return 1.0f + 30.6f * d * d; }    /* +30 dB at full */
static inline float drive_comp(float g, bool hard) { return expf(-(hard ? 0.288f : 0.61f) * (1.0f - expf(-(g - 1.0f) / 1.3f))); }
static inline float hard_clip(float x)
{
    if (x > 1.0f) return 0.6667f;
    if (x < -1.0f) return -0.6667f;
    return x - x * x * x * 0.3333f;
}

static inline float env_flt(an_voice_t *v, const an_sound_t *s)    /* once a block */
{
    switch (v->flt_stage) {
    case ENV_ATTACK: v->flt += s->f_inc; if (v->flt >= 1.0f) { v->flt = 1.0f; v->flt_stage = ENV_DECAY; } break;
    case ENV_DECAY: v->flt += (s->f_s - v->flt) * s->f_dcoef; if (fabsf(v->flt - s->f_s) < 1e-4f) { v->flt = s->f_s; v->flt_stage = ENV_SUSTAIN; } break;
    case ENV_SUSTAIN: v->flt = s->f_s; break;
    case ENV_RELEASE: v->flt -= v->flt * s->f_rcoef; if (v->flt < 1e-4f) { v->flt = 0.0f; v->flt_stage = ENV_IDLE; } break;
    default: break;
    }
    return v->flt;
}

bool an_voice_render(an_voice_t *v, const an_ctrl_t *c, float *out)
{
    if (v->amp_stage == ENV_IDLE) return false;
    const an_sound_t *s = v->s;
    float k = s->k;
    v->pitch += ((float)v->note - v->pitch) * s->glide_coef;
    const float fe = env_flt(v, s);

    float md[AN_MD_COUNT] = { 0 };                            /* the matrix: each route adds source x amount */
    const int nmod = s->nmod;
    if (nmod) {
        float l2 = lfo2_value(s->lfo2_shape, v->lfo2_ph, v->lfo2_sh, v->lfo2_prev);
        if (s->lfo2_fade_inv > 0.0f) {
            const float f = v->lfo2_age * s->lfo2_fade_inv;
            if (f < 1.0f) l2 *= f;
        }
        const float pr = v->press > c->press ? v->press : c->press;
        const float src[AN_MS_COUNT] = { 0.0f, c->lfo, l2, fe, v->amp, v->velx, (v->pitch - 60.0f) / 36.0f,
                                         c->wheel, pr, v->rnd, c->bend, 1.0f, 0.0f, 0.0f };
        for (int m = 0; m < nmod; m++) md[s->mod_dst[m]] += src[s->mod_src[m]] * s->mod_amt[m];
        const float dt_s = AN_BLOCK * s_inv_fs;
        float hz = s->lfo2_hz;
        if (md[AN_MD_LFO2_RATE] != 0.0f) hz *= exp2f(md[AN_MD_LFO2_RATE]);
        lfo2_step(&v->lfo2_ph, &v->lfo2_sh, &v->lfo2_prev, &v->lfo2_rand, hz * dt_s);
        v->lfo2_age += dt_s;
        if (md[AN_MD_RESO] != 0.0f) {
            float r = s->reso + md[AN_MD_RESO];
            r = r < 0.0f ? 0.0f : r > 1.0f ? 1.0f : r;
            k = 2.0f - 1.94f * r;
        }
    }
    float at_semis = 0.0f, at_oct = 0.0f;                     /* aftertouch: the key's own, or the channel's */
    if (c->touch) {
        const float pp = v->press > c->press ? v->press : c->press;
        at_semis = c->lfo * pp * s->at_vib;
        at_oct = pp * (s->at_filt + c->lfo * s->at_wah);
    }
    const float f1 = 440.0f * exp2f((v->pitch + v->det - 69.0f + c->pitch_mod + at_semis + md[AN_MD_PITCH]) / 12.0f);
    float dt1 = f1 * s_inv_fs;
    if (dt1 > 0.45f) dt1 = 0.45f;
    float dt2 = dt1 * s->detune_ratio;
    if (md[AN_MD_OSC2] != 0.0f) dt2 *= exp2f(md[AN_MD_OSC2] / 12.0f);
    if (dt2 > 0.45f) dt2 = 0.45f;

    const float fc_max = 0.45f * s_fs;
    float fc = s->cutoff * exp2f(s->fenv * (1.0f + md[AN_MD_FENV]) * fe + s->keytrack * (v->pitch - 60.0f) / 12.0f + c->lfo_oct + at_oct
                                 + v->vel_oct + md[AN_MD_CUTOFF]);
    if (fc > fc_max) fc = fc_max;
    if (fc < 20.0f) fc = 20.0f;
    const float g = tanf(PI_F * fc * s_inv_fs);
    const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
    const float G = g / (1.0f + g), G2 = G * G, G3 = G2 * G, G4 = G3 * G, H = 1.0f - G;   /* the ladder */
    const float kl = md[AN_MD_RESO] != 0.0f ? 3.9f / 1.94f * (2.0f - k) : s->kl;
    const float lnorm = 1.0f / (1.0f + kl * G4), lgain = 1.0f + 0.5f * kl;

    float ph1 = v->ph1, ph2 = v->ph2, phs = v->phs, ic1 = v->ic1, ic2 = v->ic2, ic3 = v->ic3, ic4 = v->ic4;
    uint32_t nz = v->nz;
    float l1 = s->l1, l2 = s->l2, lsub = s->sub, lnz = s->noise, pwv = c->pw;
    const float vg = v->vel_gain * s->gain;
    float gm = 1.0f, gm_step = 0.0f;                          /* the matrix's level, smooth across the block */
    if (nmod) {
        if (md[AN_MD_MIX] != 0.0f) {
            float m = s->mixm + md[AN_MD_MIX];
            m = m < 0.0f ? 0.0f : m > 1.0f ? 1.0f : m;
            l1 = 0.9f * (1.0f - m); l2 = 0.9f * m;
        }
        if (md[AN_MD_PW] != 0.0f) { pwv += md[AN_MD_PW]; pwv = pwv < 0.03f ? 0.03f : pwv > 0.97f ? 0.97f : pwv; }
        if (md[AN_MD_SUB] != 0.0f) { lsub += 0.9f * md[AN_MD_SUB]; lsub = lsub < 0.0f ? 0.0f : lsub > 0.9f ? 0.9f : lsub; }
        if (md[AN_MD_NOISE] != 0.0f) { lnz += 0.6f * md[AN_MD_NOISE]; lnz = lnz < 0.0f ? 0.0f : lnz > 0.6f ? 0.6f : lnz; }
        float tg = 1.0f + md[AN_MD_LEVEL];
        tg = tg < 0.0f ? 0.0f : tg > 2.0f ? 2.0f : tg;
        gm = v->mgain < 0.0f ? tg : v->mgain;
        gm_step = (tg - gm) * (1.0f / AN_BLOCK);
        v->mgain = tg;
    }
    const float dts = 0.5f * dt1;
    const int w1 = s->w1, w2 = s->w2, ft = s->ftype;
    const bool sync = s->sync;
    float lring = s->ring, drv = s->drive;
    if (nmod) {
        if (md[AN_MD_RING] != 0.0f) { lring += 0.9f * md[AN_MD_RING]; lring = lring < 0.0f ? 0.0f : lring > 0.9f ? 0.9f : lring; }
        if (md[AN_MD_DRIVE] != 0.0f) { drv += md[AN_MD_DRIVE]; drv = drv < 0.0f ? 0.0f : drv > 1.0f ? 1.0f : drv; }
    }
    const float dg = drv > 0.0f ? drive_gain(drv) : 1.0f, dcomp = drv > 0.0f ? drive_comp(dg, s->drive_hard) : 1.0f;
    const bool warm = drv > 0.0f && !s->drive_hard, hard = drv > 0.0f && s->drive_hard;
    float o2h = v->o2_held, o2dc = v->o2_dc;
    float amp = v->amp;
    int ast = v->amp_stage;

    for (int n = 0; n < AN_BLOCK; n++) {
        float o1 = osc(w1, ph1, dt1, pwv), o2 = osc(w2, ph2, dt2, pwv);
        if (!sync) {
            ph1 += dt1; if (ph1 >= 1.0f) ph1 -= 1.0f;
            ph2 += dt2; if (ph2 >= 1.0f) ph2 -= 1.0f;
        } else {
            /* hard sync: when osc 1 starts a cycle, osc 2 does too, the jump smoothed with a polyBLEP
             * over this sample and the one before (so osc 2 comes out a sample late) */
            float o2now, prev_corr = 0.0f;
            ph1 += dt1;
            ph2 += dt2;
            if (ph1 >= 1.0f) {
                ph1 -= 1.0f;
                const float d = ph1 / dt1;
                float p = ph2 - dt2 * d;
                if (p >= 1.0f) p -= 1.0f;
                const float before = osc(w2, p, dt2, pwv);
                ph2 = dt2 * d;
                const float assumed = w2 == W_SAW ? -2.0f : w2 == W_PULSE ? 2.0f : 0.0f;
                const float after = w2 == W_SAW ? -1.0f : w2 == W_PULSE ? 1.0f - (2.0f * pwv - 1.0f) : -1.0f;
                const float h = after - before, hb = 0.5f * h, ha = 0.5f * (h - assumed);
                o2now = osc(w2, ph2, dt2, pwv) + ha * (2.0f * d - d * d - 1.0f);
                prev_corr = hb * d * d;
            } else {
                if (ph2 >= 1.0f) ph2 -= 1.0f;
                o2now = osc(w2, ph2, dt2, pwv);
            }
            o2 = o2h + prev_corr;
            o2h = o2now;
            o2dc += 0.0013f * (o2 - o2dc);                    /* about 10 Hz: the synced wave's offset off */
            o2 -= o2dc;
        }
        float x = l1 * o1 + l2 * o2;
        if (lring > 0.0f) x += lring * o1 * o2;
        if (lsub > 0.0f) {                                    /* a square an octave below osc 1 */
            x += lsub * osc(W_PULSE, phs, dts, 0.5f);
            phs += dts; if (phs >= 1.0f) phs -= 1.0f;
        }
        if (lnz > 0.0f) {
            nz = nz * 1664525u + 1013904223u;
            x += lnz * (float)(int32_t)nz * (1.0f / 2147483648.0f);
        }
        if (warm) x = soft_clip(dg * x) * dcomp;
        float y;
        if (ft == F_LP24) {                                   /* Zavalishin's TPT ladder */
            const float S = G3 * H * ic1 + G2 * H * ic2 + G * H * ic3 + H * ic4;
            const float u = sat((lgain * x - kl * S) * lnorm);
            float t, w;
            t = (u - ic1) * G;  w = t + ic1; ic1 = w + t;
            t = (w - ic2) * G;  w = t + ic2; ic2 = w + t;
            t = (w - ic3) * G;  w = t + ic3; ic3 = w + t;
            t = (w - ic4) * G;  y = t + ic4; ic4 = y + t;
        } else {                                              /* TPT state-variable filter */
            const float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0f * v1 - ic1;
            ic2 = 2.0f * v2 - ic2;
            y = ft == F_HP ? x - k * v1 - v2 : ft == F_BP ? 1.5f * v1 : v2;
        }
        if (hard) y = hard_clip(dg * y) * dcomp;
        switch (ast) {                                        /* the amp envelope, each sample */
        case ENV_ATTACK: amp += s->a_inc; if (amp >= 1.0f) { amp = 1.0f; ast = ENV_DECAY; } break;
        case ENV_DECAY: amp += (s->a_s - amp) * s->a_dcoef; if (fabsf(amp - s->a_s) < 1e-4f) { amp = s->a_s; ast = ENV_SUSTAIN; } break;
        case ENV_SUSTAIN: amp = s->a_s; break;
        case ENV_RELEASE: amp -= amp * s->a_rcoef; if (amp < 1e-4f) { amp = 0.0f; ast = ENV_IDLE; } break;
        default: break;
        }
        out[n] += y * amp * vg * gm;
        gm += gm_step;
    }
    v->ph1 = ph1; v->ph2 = ph2; v->phs = phs; v->nz = nz; v->o2_held = o2h; v->o2_dc = o2dc;
    v->ic1 = ic1; v->ic2 = ic2; v->ic3 = ic3; v->ic4 = ic4;
    v->amp = amp;
    v->amp_stage = ast;
    if (fabsf(ic1) < 1e-20f) v->ic1 = 0.0f;                   /* (no denormals while it rings down) */
    if (fabsf(ic2) < 1e-20f) v->ic2 = 0.0f;
    if (fabsf(ic3) < 1e-20f) v->ic3 = 0.0f;
    if (fabsf(ic4) < 1e-20f) v->ic4 = 0.0f;
    if (ast == ENV_IDLE) { v->flt_stage = ENV_IDLE; v->gate = false; return false; }
    return true;
}

/* ------------------------------------------------------------ the built-in sounds */
/* (generated from Amber 16's patch.c: its factory sounds, and those made from them) */
static const struct { int slot; const char *name; uint8_t v[AN_COUNT]; } s_factory[] = {
    { 0, "Warm Saw", { 66, 44, 64, 64, 56,  47, 96,  0,  0,  24, 70,  89,  70,  24,  75, 25,  70, 110,   0, 12, 127,  0,  64, 32,  50, 52, 90, 40,  0, 60, 70, 40,   0, 64,  0,  0,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 110 } },
    { 1, "Fat Bass", { 40, 60, 80, 40, 20,  70, 96,  0, 30,   0, 70, 100,  30,   0,  60, 10,  40, 115,   0, 12, 127, 40,   0, 32,   0, 52, 90, 40,  0, 40, 60,  0,   0, 64,  0,  0,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 115 } },
    { 2, "Soft Pad", { 60, 30, 40, 50, 64, 100, 50, 30,  0,  90, 90, 110, 100,  95, 100, 70, 100, 105,  32, 12,  60,  0,  64, 32,  85, 40,100, 55, 55, 95, 60, 85,   0, 64,  0,  0,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 105 } },
    { 3, "Brass",    { 50, 25, 85, 60, 30,  60, 96,  0,  0,  40, 80, 100,  50,  55,  75, 50,  50, 110,   0, 12,  90, 70,  64, 32,  40, 60, 90, 40,  0, 65, 70, 45,   0, 64,  0,  0,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 110 } },
    { 4, "Pluck",    { 45, 50, 95, 80, 50,  40, 96,  0,  0,   0, 75,   0,  60,   0,  55,  0,  50, 115,   0, 12, 127, 60,  64, 32,  30, 52, 85, 60, 70, 65, 75, 45,   0, 64,  0,  0,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 115 } },
    { 5, "Lead",     { 75, 55, 50, 70, 80,  30, 96,  0, 45,  10, 70, 110,  45,  10,  70, 60,  45, 110,   0, 12, 100, 30, 127, 40,  20, 52, 95, 45, 60, 55, 70, 35,   0, 64,  0,  0,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 110 } },
    { 6, "Strings",  { 68, 15, 20, 60, 10, 110, 90,  0,  0,  75, 80, 115,  85,  70,  80, 90,  85, 105,   0, 12,  70, 20,  64, 25,  100,62, 90, 40,  0,100, 55, 85,   0, 64,  0,  0,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 105 } },
    { 7, "Wobble",   { 45, 95, 20, 40, 20,  50, 75, 85,  0,   5, 80, 115,  40,  10,  70, 80,  40, 110,   0, 12, 100,  0,   0, 32,   0, 52, 90, 40,  0, 45, 60, 25,   0, 64,  0,  0,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 110 } },
    /* step 6: the new oscillators and filters, in slots 10-13 (a slot you've saved to keeps yours) */
    { 9, "Ladder Bass",  { 35, 75, 85, 40, 30,  20, 96,  0,  0,   0, 70, 100,  30,   0,  55, 15,  40, 112,   0, 12, 110, 40,   0, 32,   0, 52, 90, 40,  0, 40, 60,  0,    0, 64, 30,  0, 80,  0, 48,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 112 } },
    {10, "PWM Strings",  { 70, 15, 20, 60, 64,  60, 50,  0,  0,  80, 85, 115,  85,  70,  80, 90,  85, 105,  26, 12,  60, 10,  64, 25,  90, 45, 90, 40,  0, 95, 60, 70,   64, 64, 40, 80,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 105 } },
    {11, "Breathy Flute",{ 62, 20, 25, 80,  0,  10, 90,  0, 20,  50, 70, 105,  60,  40,  75, 60,  60, 110,   0, 12,  90, 30,  64, 30,   0, 52, 85, 40, 30, 70, 65, 50,  127, 64,  0,  0,  0, 45,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 110 } },
    {12, "Hollow Sweep", { 60, 85, 30, 60, 40,  50, 26, 70,  0,  40, 80, 110,  80,  20,  80, 70,  80, 110,   0, 12,  80,  0,  64, 32,  60, 52,100, 55, 35, 85, 55, 60,    0, 64,  0,  0,  0, 10,112,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 110 } },
    {13, "Arp Pluck",    { 55, 60, 90, 80, 50,  30, 96,  0,  0,   0, 70,   0,  50,   0,  50,  0,  50, 112,   0, 12, 110, 50,  64, 32,  30, 52, 86, 50, 45, 60, 75, 40,    0, 64,  0,  0,  0,  0,  0,   0,  0,  0,  0,  0,  22, 51, 64, 32, 50,  0, 127,   0,  0, 40, 112 } },
    /* step 8b: more sounds, in slots 15-24 */
    {14, "Juno Pad",     { 64, 25, 25, 50, 50,  30, 45,  0,  0,  85, 85, 110,  90,  70,  85, 90,  90, 105,  26, 12,  60, 15,  64, 25, 110, 40, 90, 40,  0, 85, 60, 55,   64,  0, 30, 50,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 105 } },
    {15, "Moog Lead",    { 72, 60, 70, 70, 50,  25, 96,  0, 50,   5, 70, 110,  45,   0,  70, 50,  50, 122,   0, 12,  90, 40,  64, 40,   0, 52, 95, 45, 35, 55, 70, 30,    0,  0,  0,  0, 40,  0, 48,  30,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 122 } },
    {16, "Acid Bass",    { 30,105,100, 50,  0,   0, 96,  0, 20,   0, 60,  90,  25,   0,  50,  0,  30, 110,   0, 12,  80, 70,  64, 32,   0, 52, 85, 45, 25, 40, 60, 10,    0, 64,  0,  0,  0,  0, 48,  60,  0,  0, 40,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 110 } },
    {17, "Rave Stab",    { 80, 30, 60, 60, 64, 100, 96,  0,  0,   0, 65,  40,  40,   0,  60, 30,  50, 105,   0, 12, 100, 30, 127, 32,  70, 60, 90, 40, 30, 55, 75, 40,    0,  0,  0,  0,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 105 } },
    {18, "Glass Bells",  {100, 20, 20, 90, 40,  15, 96,  0,  0,   0,100,   0, 100,   0,  90, 30,  90, 110,   0, 12, 110, 20, 127, 25,  30, 52,100, 40, 20, 95, 90, 70,  127, 64,100,  0,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 110 } },
    {19, "Combo Organ",  { 90,  0,  0, 60, 50,   0, 96,  0,  0,   0,  0, 127,  20,   0,   0,127,  20,  80,   0, 12,  40,  0, 127, 40,  40, 90, 90, 40,  0, 55, 80, 30,   64, 64,  0,  0, 60,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40,  80 } },
    {20, "Slow Sweep",   { 35, 60, 85, 50, 55,  70, 30, 20,  0,  95, 90, 115, 100, 105, 100, 80, 100, 105,   0, 12,  50,  0,  64, 25,  80, 35,100, 50, 30,105, 55, 80,    0,  0,  0,  0,  0,  0, 48,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 105 } },
    {21, "Arp Dreams",   { 70, 40, 70, 70, 50,  30, 50,  0,  0,   0, 75,   0,  60,   0,  60,  0,  60, 108,  26, 12, 100, 40,  64, 25,  60, 40, 92, 55, 50, 80, 70, 55,   64, 64, 40, 60,  0,  0,  0,   0,  0,  0,  0,  0,  86, 40, 86, 64, 40,  0, 127,   0,  0, 40, 108 } },
    {22, "Funky Clav",   { 55, 50,  0, 40,  0,   0, 96,  0,  0,   0, 55,   0,  30,   0,  45, 20,  30, 125,   0, 12, 110, 60,  64, 32,  20, 80, 90, 40,  0, 40, 80, 15,   64, 64,105,  0,  0,  0, 80,   0, 80,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40, 125 } },
    {23, "Deep Sub",     { 45, 10, 20, 40,  0,   0, 96,  0, 10,   0, 70, 115,  30,   0,  60, 60,  40,  88,   0, 12,  90, 10,  64, 32,   0, 52, 90, 40,  0, 40, 60,  0,  127, 64,  0,  0, 90,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0,  0, 40,  88 } },
    /* step 10: unison and mono */
    {24, "Unison Lead",  { 80, 45, 55, 70, 50,  20, 96,  0, 35,   5, 70, 110,  45,   0,  70, 60,  50, 112,   0, 12,  80, 30,  64, 40,   0, 52, 95, 45, 30, 60, 70, 30,    0,  0,  0,  0, 30,  0, 48,  30,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127, 127, 64, 60, 112 } },
    {25, "Super Saw",    { 85, 20, 30, 60, 50,  60, 60,  0,  0,  20, 85, 110,  70,  20,  80, 90,  70, 108,   0, 12,  70, 20,  64, 25,  60, 40, 90, 40,  0, 80, 70, 55,    0,  0,  0,  0,  0,  0,  0,   0,  0,  0,  0,  0,   0, 51, 64,  0, 56,  0, 127,   0, 43, 70, 108 } },
};
typedef struct { uint8_t p, v; } set_t;
static const struct { int slot; const char *name; int base; set_t set[24]; } s_derived[] = {
    /* sample & hold on the filter, faster with the mod wheel */
    {26, "S&H Bleeps", 4, { {AN_RESO, 95}, {AN_AMP_S, 100}, {AN_AMP_R, 60}, {AN_FLT_S, 40}, {AN_CUTOFF, 60},
        {AN_LFO2_RATE, 104}, {AN_LFO2_SHAPE, 92},
        {AN_MOD1_SRC, AN_MS_LFO2}, {AN_MOD1_DST, AN_MD_CUTOFF}, {AN_MOD1_AMT, 100},
        {AN_MOD2_SRC, AN_MS_WHEEL}, {AN_MOD2_DST, AN_MD_LFO2_RATE}, {AN_MOD2_AMT, 109},
        {AN_DLY_LEVEL, 50}, {AN_DLY_TIME, 80}, {AN_DLY_FB, 55}, {AN_LEVEL, 100}, {0xFF, 0} } },
    /* a square LFO 2 opening and closing the sound, from the start of each note */
    {27, "Trance Gate", 25, { {AN_LFO2_RATE, 104}, {AN_LFO2_SHAPE, 74}, {AN_LFO2_SYNC, 127},
        {AN_MOD1_SRC, AN_MS_LFO2}, {AN_MOD1_DST, AN_MD_LEVEL}, {AN_MOD1_AMT, 127},
        {AN_MOD2_SRC, AN_MS_WHEEL}, {AN_MOD2_DST, AN_MD_CUTOFF}, {AN_MOD2_AMT, 100},
        {AN_AMP_R, 50}, {AN_LEVEL, 80}, {AN_REV_LEVEL, 60}, {0xFF, 0} } },
    /* each note wanders on its own: a touch of pitch, the pulse width and the filter */
    {28, "Drift Pad", 14, { {AN_LFO2_RATE, 37}, {AN_LFO2_SHAPE, 115}, {AN_LFO2_SYNC, 127},
        {AN_MOD1_SRC, AN_MS_RANDOM}, {AN_MOD1_DST, AN_MD_PITCH}, {AN_MOD1_AMT, 69},
        {AN_MOD2_SRC, AN_MS_LFO2}, {AN_MOD2_DST, AN_MD_PW}, {AN_MOD2_AMT, 106},
        {AN_MOD3_SRC, AN_MS_LFO2}, {AN_MOD3_DST, AN_MD_CUTOFF}, {AN_MOD3_AMT, 82},
        {AN_MOD4_SRC, AN_MS_LFO2}, {AN_MOD4_DST, AN_MD_PITCH}, {AN_MOD4_AMT, 68}, {0xFF, 0} } },
    /* vibrato that grows as a note is held; play harder for a brighter note */
    {29, "Singing Lead", 15, { {AN_LFO2_RATE, 96}, {AN_LFO2_SYNC, 127}, {AN_LFO2_FADE, 57},
        {AN_MOD1_SRC, AN_MS_LFO2}, {AN_MOD1_DST, AN_MD_PITCH}, {AN_MOD1_AMT, 74},
        {AN_MOD2_SRC, AN_MS_VEL}, {AN_MOD2_DST, AN_MD_CUTOFF}, {AN_MOD2_AMT, 96},
        {AN_MOD3_SRC, AN_MS_LFO2}, {AN_MOD3_DST, AN_MD_LEVEL}, {AN_MOD3_AMT, 72},
        {AN_VEL_AMP, 100}, {AN_CUTOFF, 62}, {0xFF, 0} } },
    /* step 19: osc 2 synced, its pitch swept by the filter envelope (and the mod wheel) */
    {30, "Sync Lead", 5, { {AN_SYNC, 127}, {AN_MIX, 110}, {AN_OSC2_WAVE, 0}, {AN_FLT_A, 0}, {AN_FLT_D, 70}, {AN_FLT_S, 20},
        {AN_MOD1_SRC, AN_MS_FENV}, {AN_MOD1_DST, AN_MD_OSC2}, {AN_MOD1_AMT, 127},
        {AN_MOD2_SRC, AN_MS_FIXED}, {AN_MOD2_DST, AN_MD_OSC2}, {AN_MOD2_AMT, 100},
        {AN_MOD3_SRC, AN_MS_WHEEL}, {AN_MOD3_DST, AN_MD_OSC2}, {AN_MOD3_AMT, 112},
        {AN_DRIVE, 45}, {AN_DLY_LEVEL, 40}, {0xFF, 0} } },
    /* two triangles a long way apart, ring-modulated: clangorous */
    {31, "Ring Bell", 18, { {AN_OSC1_WAVE, 127}, {AN_OSC2_WAVE, 127}, {AN_MIX, 64}, {AN_RING, 127}, {AN_OSC2_OCT, 127},
        {AN_MOD1_SRC, AN_MS_FIXED}, {AN_MOD1_DST, AN_MD_OSC2}, {AN_MOD1_AMT, 113},
        {AN_MOD2_SRC, AN_MS_WHEEL}, {AN_MOD2_DST, AN_MD_OSC2}, {AN_MOD2_AMT, 84},
        {AN_REV_LEVEL, 80}, {AN_LEVEL, 127}, {0xFF, 0} } },
    /* step 20 (room at last): hard drive after the filter; play harder for more */
    {32, "Fuzz Bass", 1, { {AN_DRIVE, 100}, {AN_DRIVE_TYPE, 127}, {AN_RESO, 50},
        {AN_MOD1_SRC, AN_MS_VEL}, {AN_MOD1_DST, AN_MD_DRIVE}, {AN_MOD1_AMT, 96}, {0xFF, 0} } },
    /* sync wobbled by LFO 2, faster with the mod wheel, warm drive */
    {33, "Sync Growl", 9, { {AN_SYNC, 127}, {AN_MIX, 100}, {AN_LFO2_RATE, 80}, {AN_LFO2_SYNC, 127},
        {AN_MOD1_SRC, AN_MS_LFO2}, {AN_MOD1_DST, AN_MD_OSC2}, {AN_MOD1_AMT, 100},
        {AN_MOD2_SRC, AN_MS_FIXED}, {AN_MOD2_DST, AN_MD_OSC2}, {AN_MOD2_AMT, 105},
        {AN_MOD3_SRC, AN_MS_WHEEL}, {AN_MOD3_DST, AN_MD_LFO2_RATE}, {AN_MOD3_AMT, 110},
        {AN_DRIVE, 60}, {0xFF, 0} } },
    /* a short chord stab with a dotted echo: for chord memory (one finger, whole chords) */
    {34, "Dub Chord", 17, { {AN_AMP_D, 55}, {AN_AMP_S, 0}, {AN_AMP_R, 45}, {AN_FLT_D, 50}, {AN_CUTOFF, 70}, {AN_RESO, 45},
        {AN_DLY_LEVEL, 75}, {AN_DLY_TIME, 100}, {AN_DLY_FB, 75}, {AN_REV_LEVEL, 45}, {AN_CHORUS, 50},
        {AN_MOD1_SRC, AN_MS_VEL}, {AN_MOD1_DST, AN_MD_CUTOFF}, {AN_MOD1_AMT, 92}, {AN_LEVEL, 120}, {0xFF, 0} } },
    /* step 25: for the XY pad. Left and right sweep the ladder filter over 3 octaves either way; up and
     * down, its resonance. In the centre: the sound as saved */
    {35, "Pad Sweep", 0, { {AN_FILTER_TYPE, 48}, {AN_CUTOFF, 62}, {AN_RESO, 60}, {AN_FENV, 40}, {AN_CHORUS, 45},
        {AN_MOD1_SRC, AN_MS_PAD_X}, {AN_MOD1_DST, AN_MD_CUTOFF}, {AN_MOD1_AMT, 108},
        {AN_MOD2_SRC, AN_MS_PAD_Y}, {AN_MOD2_DST, AN_MD_RESO}, {AN_MOD2_AMT, 106},
        {AN_DLY_LEVEL, 35}, {AN_REV_LEVEL, 50}, {0xFF, 0} } },
    /* osc 2 synced: left and right sweep its pitch (the classic sync scream); up adds ring mod and drive */
    {36, "Pad Mangle", 5, { {AN_SYNC, 127}, {AN_MIX, 105}, {AN_OSC2_WAVE, 0}, {AN_DRIVE, 35},
        {AN_MOD1_SRC, AN_MS_PAD_X}, {AN_MOD1_DST, AN_MD_OSC2}, {AN_MOD1_AMT, 118},
        {AN_MOD2_SRC, AN_MS_FIXED}, {AN_MOD2_DST, AN_MD_OSC2}, {AN_MOD2_AMT, 100},
        {AN_MOD3_SRC, AN_MS_PAD_Y}, {AN_MOD3_DST, AN_MD_RING}, {AN_MOD3_AMT, 112},
        {AN_MOD4_SRC, AN_MS_PAD_Y}, {AN_MOD4_DST, AN_MD_DRIVE}, {AN_MOD4_AMT, 110},
        {AN_DLY_LEVEL, 35}, {0xFF, 0} } },
};
#define FACTORY (int)(sizeof(s_factory) / sizeof(s_factory[0]))
#define DERIVED (int)(sizeof(s_derived) / sizeof(s_derived[0]))
#define FACTORY_SET (AN_LEVEL + 1)                            /* the settings in the rows; the rest as the start */

/* Amber's slots, in order, leaving out those made for what Sienna hasn't (yet): the two for the
 * arpeggiator and the two for the XY pad. 32: one bank. */
static const uint8_t s_order[] = { 0, 1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 14, 15, 16, 17, 18, 19, 20, 22, 23, 24, 25,
                                   26, 27, 28, 29, 30, 31, 32, 33, 34 };
#define ORDER (int)(sizeof(s_order) / sizeof(s_order[0]))
_Static_assert(ORDER <= 32, "one bank");

static bool slot_into(int slot, uint8_t *v, const char **name)
{
    for (int i = 0; i < FACTORY; i++)
        if (s_factory[i].slot == slot) {
            memcpy(v, s_factory[i].v, FACTORY_SET);
            for (int p = FACTORY_SET; p < AN_COUNT; p++) v[p] = s_def[p].initial;
            *name = s_factory[i].name;
            return true;
        }
    for (int d = 0; d < DERIVED; d++)
        if (s_derived[d].slot == slot) {
            const char *base;
            if (!slot_into(s_derived[d].base, v, &base)) return false;
            for (int i = 0; i < 24 && s_derived[d].set[i].p != 0xFF; i++) v[s_derived[d].set[i].p] = s_derived[d].set[i].v;
            *name = s_derived[d].name;
            return true;
        }
    return false;
}

int an_factory_count(void) { return ORDER; }

void an_factory_get(int i, uint8_t *patch, size_t size)
{
    uint8_t v[AN_COUNT];
    const char *name = "";
    if (i < 0 || i >= ORDER || !slot_into(s_order[i], v, &name)) {
        for (int p = 0; p < AN_COUNT; p++) v[p] = s_def[p].initial;
        name = "Init";
    }
    an_patch_make(patch, size, v, name);
}

/* ------------------------------------------------------------ Amber 16's backup files */
static const char *const s_key[AN_COUNT] = {           /* Amber's names for the settings (its patch.c) */
    [AN_CUTOFF] = "cutoff", [AN_RESO] = "resonance", [AN_FENV] = "filter_env", [AN_KEYTRACK] = "key_track",
    [AN_MIX] = "osc_mix", [AN_DETUNE] = "detune", [AN_LFO_RATE] = "lfo_rate", [AN_LFO_FILTER] = "lfo_filter",
    [AN_GLIDE] = "glide", [AN_AMP_A] = "amp_attack", [AN_AMP_D] = "amp_decay", [AN_AMP_S] = "amp_sustain",
    [AN_AMP_R] = "amp_release", [AN_FLT_A] = "filter_attack", [AN_FLT_D] = "filter_decay",
    [AN_FLT_S] = "filter_sustain", [AN_FLT_R] = "filter_release", [AN_VOLUME] = "volume",
    [AN_LFO_SHAPE] = "lfo_shape", [AN_BEND_RANGE] = "bend_range", [AN_VEL_AMP] = "vel_loudness",
    [AN_VEL_FILTER] = "vel_filter", [AN_OSC2_OCT] = "osc2_octave", [AN_VIB_DEPTH] = "wheel_vibrato",
    [AN_CHORUS] = "chorus", [AN_CHORUS_RATE] = "chorus_rate", [AN_DLY_TIME] = "delay_time",
    [AN_DLY_FB] = "delay_repeats", [AN_DLY_LEVEL] = "delay_level", [AN_REV_TIME] = "reverb_time",
    [AN_REV_TONE] = "reverb_tone", [AN_REV_LEVEL] = "reverb_level", [AN_OSC1_WAVE] = "osc1_wave",
    [AN_OSC2_WAVE] = "osc2_wave", [AN_PW] = "pulse_width", [AN_PWM] = "lfo_width", [AN_SUB] = "sub_osc",
    [AN_NOISE] = "noise", [AN_FILTER_TYPE] = "filter_type", [AN_WHEEL_FILTER] = "wheel_filter",
    [AN_WHEEL_WAH] = "wheel_wah", [AN_AT_VIB] = "touch_vibrato", [AN_AT_FILTER] = "touch_filter",
    [AN_AT_WAH] = "touch_wah", [AN_ARP] = "arp", [AN_ARP_TEMPO] = "arp_tempo", [AN_ARP_DIV] = "arp_note_value",
    [AN_ARP_OCT] = "arp_octaves", [AN_ARP_GATE] = "arp_note_length", [AN_ARP_LATCH] = "arp_latch",
    [AN_ARP_SYNC] = "arp_sync", [AN_VOICE_MODE] = "voices", [AN_UNISON] = "unison",
    [AN_UNI_DETUNE] = "unison_detune", [AN_LEVEL] = "patch_level", [AN_LFO2_RATE] = "lfo2_rate",
    [AN_LFO2_SHAPE] = "lfo2_shape", [AN_LFO2_SYNC] = "lfo2_start", [AN_LFO2_FADE] = "lfo2_fade_in",
#define MOD_KEYS(n) [AN_MOD##n##_SRC] = "mod" #n "_from", [AN_MOD##n##_DST] = "mod" #n "_to", [AN_MOD##n##_AMT] = "mod" #n "_amount",
    MOD_KEYS(1) MOD_KEYS(2) MOD_KEYS(3) MOD_KEYS(4) MOD_KEYS(5) MOD_KEYS(6)
#undef MOD_KEYS
    [AN_SYNC] = "osc2_sync", [AN_RING] = "ring_mod", [AN_DRIVE] = "drive", [AN_DRIVE_TYPE] = "drive_type",
};

#define BACKUP_HEADER "# Amber 16 patches"

static char *trim(char *t)
{
    while (*t && isspace((unsigned char)*t)) t++;
    char *e = t + strlen(t);
    while (e > t && isspace((unsigned char)e[-1])) *--e = 0;
    return t;
}

bool an_backup_is(FILE *f)
{
    char line[64];
    rewind(f);
    return fgets(line, sizeof line, f) && !strncmp(line, BACKUP_HEADER, strlen(BACKUP_HEADER));
}

/* one patch being read: its settings, name, and whether the level was given (an older backup has
 * only "volume", which was the level then) */
typedef struct { uint8_t v[AN_COUNT]; char name[AN_NAME_LEN + 1]; bool level_given; } reading_t;

static void finish(const reading_t *r, int index, int skip, int max, uint8_t (*out)[161], int *got)
{
    if (index < skip || *got >= max) return;
    an_patch_make(out[*got], 161, r->v, r->name);
    (*got)++;
}

int an_backup_read(FILE *f, int skip, int max, uint8_t (*out)[161], int *got)
{
    *got = 0;
    if (!an_backup_is(f)) return 0;
    static reading_t r;                                  /* (static: the audio task's stack is never this one's, but keep it small) */
    int n = 0;                                           /* patches met so far */
    bool in = false;
    char line[160];
    while (fgets(line, sizeof line, f)) {
        char *l = trim(line);
        if (!*l || *l == '#') continue;
        if (*l == '[') {
            if (in) finish(&r, n - 1, skip, max, out, got);
            int slot;
            in = sscanf(l, "[slot %d]", &slot) == 1 && slot >= 1 && slot <= 128;
            if (!in) continue;
            const char *name = NULL;                     /* anything left out: the slot's factory sound's */
            if (!slot_into(slot - 1, r.v, &name))
                for (int p = 0; p < AN_COUNT; p++) r.v[p] = s_def[p].initial;
            snprintf(r.name, sizeof r.name, "%s", name ? name : "Untitled");
            r.level_given = false;
            n++;
            continue;
        }
        char *eq = strchr(l, '=');
        if (!in || !eq) continue;
        *eq = 0;
        char *k = trim(l), *val = trim(eq + 1);
        if (!strcmp(k, "name")) { snprintf(r.name, sizeof r.name, "%s", *val ? val : "Untitled"); continue; }
        int p;
        for (p = 0; p < AN_COUNT && strcmp(k, s_key[p]); p++) {}
        if (p == AN_COUNT) continue;                     /* a setting from a later Amber: passed over */
        const long x = strtol(val, NULL, 10);
        r.v[p] = (uint8_t)(x < 0 ? 0 : x > 127 ? 127 : x);
        if (p == AN_LEVEL) r.level_given = true;
        if (p == AN_VOLUME && !r.level_given) r.v[AN_LEVEL] = r.v[AN_VOLUME];
    }
    if (in) finish(&r, n - 1, skip, max, out, got);
    return n;
}

bool an_backup_write(FILE *f, const uint8_t (*pt)[161], int n)
{
    fprintf(f, BACKUP_HEADER ", format 1\n# Written by Sienna 16: one [slot N] section per patch, settings 0-127, as Amber 16 writes them.\n");
    for (int i = 0; i < n; i++) {
        char nm[AN_NAME_LEN + 1];
        an_patch_name(pt[i], nm, sizeof nm);
        fprintf(f, "\n[slot %d]\nname = %s\n", i + 1, nm[0] ? nm : "Untitled");
        for (int k = 0; k < AN_COUNT; k++) fprintf(f, "%s = %d\n", s_key[k], pt[i][k] > 127 ? 127 : pt[i][k]);
    }
    return !ferror(f);
}

/* ------------------------------------------------------------ what a setting means (Amber's words) */
static void fmt_time(float t, char *b, int n)
{
    if (t < 0.9995f) snprintf(b, (size_t)n, "%d ms", (int)(t * 1000.0f + 0.5f));
    else snprintf(b, (size_t)n, "%.*f s", t < 9.95f ? 2 : 1, (double)t);
}

void an_param_text(int p, const uint8_t *r, char *b, int n)
{
    static const char *const waves[3] = { "Saw", "Pulse", "Triangle" };
    static const char *const filters[4] = { "Low-pass 12", "Ladder 24", "High-pass", "Band-pass" };
    static const char *const modes[3] = { "Poly", "Mono", "Legato" };
    const size_t cap = (size_t)n;
    switch (p) {
    case AN_CUTOFF: {
        const float f = expo(r, p, 40.0f, 16000.0f);
        if (f < 999.5f) snprintf(b, cap, "%d Hz", (int)(f + 0.5f));
        else snprintf(b, cap, "%.1f kHz", (double)(f / 1000.0f));
        break;
    }
    case AN_RESO: case AN_KEYTRACK: case AN_AMP_S: case AN_FLT_S:
        snprintf(b, cap, "%d %%", (int)(x01(r, p) * 100.0f + 0.5f));
        break;
    case AN_FENV: snprintf(b, cap, "+%.1f oct", (double)(6.0f * x01(r, p))); break;
    case AN_MIX: {
        const int sq = (int)(x01(r, p) * 100.0f + 0.5f);
        snprintf(b, cap, sq == 0 ? "Osc 1" : sq == 100 ? "Osc 2" : "%d / %d", 100 - sq, sq);
        break;
    }
    case AN_OSC1_WAVE: case AN_OSC2_WAVE: snprintf(b, cap, "%s", waves[wave_of(r, p)]); break;
    case AN_PW: snprintf(b, cap, "%d %%", (int)((0.5f - 0.45f * x01(r, p)) * 100.0f + 0.5f)); break;
    case AN_PWM: case AN_SUB: case AN_NOISE:
        if (r[p]) snprintf(b, cap, "%d %%", (int)(x01(r, p) * 100.0f + 0.5f)); else snprintf(b, cap, "Off");
        break;
    case AN_FILTER_TYPE: snprintf(b, cap, "%s", filters[r[p] * 4 / 128]); break;
    case AN_DETUNE: { const float x = x01(r, p); snprintf(b, cap, "%.1f cents", (double)(50.0f * x * x)); break; }
    case AN_LFO_RATE: { const float hz = expo(r, p, 0.1f, 20.0f); snprintf(b, cap, "%.*f Hz", hz < 9.95f ? 1 : 0, (double)hz); break; }
    case AN_LFO_FILTER: if (r[p]) snprintf(b, cap, "%.1f oct", (double)(3.0f * x01(r, p))); else snprintf(b, cap, "Off"); break;
    case AN_GLIDE: if (r[p] >= 2) fmt_time(expo(r, p, 0.005f, 1.0f), b, n); else snprintf(b, cap, "Off"); break;
    case AN_AMP_A: case AN_FLT_A: fmt_time(attack_s(r, p), b, n); break;
    case AN_AMP_D: case AN_AMP_R: case AN_FLT_D: case AN_FLT_R: fmt_time(decay_s(r, p), b, n); break;
    case AN_OSC2_OCT: snprintf(b, cap, "%s", r[p] < 43 ? "Octave down" : r[p] < 85 ? "Same" : "Octave up"); break;
    case AN_VOICE_MODE: snprintf(b, cap, "%s", modes[r[p] * 3 / 128]); break;
    case AN_UNISON: {
        const int u = s_uni_n[r[p] * 6 / 128];
        if (u == 1) snprintf(b, cap, "Off"); else snprintf(b, cap, "%d voices", u);
        break;
    }
    case AN_UNI_DETUNE: snprintf(b, cap, "%d cents", (int)(50.0f * x01(r, p) + 0.5f)); break;
    case AN_DRIVE:
        if (r[p]) snprintf(b, cap, "+%.0f dB", (double)(20.0f * log10f(drive_gain(x01(r, p))))); else snprintf(b, cap, "Off");
        break;
    case AN_LEVEL: {
        const float lv = r[p] / 110.0f, g = lv * lv;
        if (g <= 0.0f) snprintf(b, cap, "Off"); else snprintf(b, cap, "%+.1f dB", (double)(20.0f * log10f(g)));
        break;
    }
    default: snprintf(b, cap, "%d", r[p]); break;
    }
}
