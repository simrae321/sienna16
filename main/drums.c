/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The drums: see drums.h. */
#include "drums.h"
#include <math.h>
#include <string.h>

#define TWO_PI   6.28318530718f
#define DRUM_DRIVE 1.0f         /* into the soft clip: a full-strength kick peaks at about 0.75 (step 32b) */

static float s_fs = 48000.0f;
static float s_gain = 1.0f;     /* the master volume (fader 9), as set by synth.c (step 32b) */

/* ------------------------------------------------------------ helpers */

/* a per-sample multiplier that fades 60 dB in t seconds */
static float decay_coef(float t)
{
    if (t < 0.001f) t = 0.001f;
    return expf(-6.9078f / (t * s_fs));
}

static uint32_t s_rng = 0x12345678u;
static inline float noise(void)
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5;     /* xorshift32 */
    return (float)(int32_t)s_rng * (1.0f / 2147483648.0f);
}

static float vel_gain(uint8_t v)
{
    float x = v / 127.0f;
    return 0.25f + 0.75f * x;       /* step 32b: nearly straight, so ordinary pad hits are loud enough */
}

/* a state-variable filter (the "TPT" form: stays stable when retuned) */
typedef struct { float a1, a2, a3, k, ic1, ic2; } svf_t;
typedef struct { float lp, bp, hp; } svf_out_t;

static void svf_set(svf_t *f, float fc, float q)
{
    float g = tanf(3.14159265f * fc / s_fs);
    f->k = 1.0f / q;
    f->a1 = 1.0f / (1.0f + g * (g + f->k));
    f->a2 = g * f->a1;
    f->a3 = g * f->a2;
}

static inline svf_out_t svf_run(svf_t *f, float x)
{
    float v3 = x - f->ic2;
    float v1 = f->a1 * f->ic1 + f->a2 * v3;
    float v2 = f->ic2 + f->a2 * f->ic1 + f->a3 * v3;
    f->ic1 = 2.0f * v1 - f->ic1;
    f->ic2 = 2.0f * v2 - f->ic2;
    return (svf_out_t){ v2, v1, x - f->k * v1 - v2 };
}

/* ------------------------------------------------------------ settings and the pads */

static drum_params_t s_p[DRUM_COUNT];
static int8_t s_map[128];

int drum_for_note(uint8_t note) { return note < 128 ? s_map[note] : -1; }

static const char *const NAME[DRUM_COUNT] = {
    "Kick", "Snare", "Clap", "Closed hat", "Open hat", "Low tom", "Mid tom", "High tom", "Conga",
    "Rimshot", "Claves", "Cowbell", "Cymbal", "Maracas" };
static const char *const KEY[DRUM_COUNT] = {
    "kick", "snare", "clap", "hat_closed", "hat_open", "tom_low", "tom_mid", "tom_high", "conga",
    "rimshot", "claves", "cowbell", "cymbal", "maracas" };
const char *drum_name(int d) { return d >= 0 && d < DRUM_COUNT ? NAME[d] : "?"; }
const char *drum_key(int d) { return d >= 0 && d < DRUM_COUNT ? KEY[d] : "?"; }

drum_params_t *drum_params(int d) { return d >= 0 && d < DRUM_COUNT ? &s_p[d] : NULL; }
void drum_map_note(uint8_t note, int d) { if (note < 128) s_map[note] = (int8_t)(d >= 0 && d < DRUM_COUNT ? d : -1); }

/* ------------------------------------------------------------ the voices */

static struct { bool on; float amp, env, env_k, ph, f0, depth, sweep, sweep_k; } s_kick;
static struct { bool on; float amp, ph1, ph2, f1, f2, tone_env, tone_k, noise_env, noise_k, snappy; svf_t hp; } s_snare;
static struct { bool on; float amp, burst, burst_k, tail, tail_k; uint32_t n, gap; svf_t bp; } s_clap;
static struct { bool on; float amp, env, env_k, ph[6], inc[6]; svf_t bp, hp; } s_hat;

/* step 33: one tom per pitch (low, mid, high, conga), as on an 808: each its own voice */
typedef struct { bool on; float amp, env, env_k, ph, f0, sweep, sweep_k, noise, noise_env, noise_k; svf_t lp; } tom_t;
static tom_t s_tom[4];
static struct { bool on; float amp, env, env_k, ph1, ph2, f1, f2; svf_t hp; } s_rim;
static struct { bool on; float amp, env, env_k, ph, f; } s_clav;
static struct { bool on; float amp, fast, fast_k, slow, slow_k, ph[2], inc[2]; svf_t bp; } s_bell;
static struct { bool on; float amp, e1, e1_k, e2, e2_k, ph[6], inc[6]; svf_t bp, hp; } s_cym;
static struct { bool on; float amp, att, att_step, env, env_k; svf_t hp; } s_mar;

static const float HAT_HZ[6] = { 205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f };   /* the 808's */
static const float TOM_HZ[4] = { 90.0f, 130.0f, 185.0f, 330.0f };                   /* low, mid, high, conga */

/* the six squares, summed (the hats' and the cymbal's metal) */
static inline float metal(float *ph, const float *inc)
{
    float m = 0.0f;
    for (int i = 0; i < 6; i++) {           /* plain squares: the filters hide most of their aliasing */
        m += ph[i] < 0.5f ? 1.0f : -1.0f;
        ph[i] += inc[i];
        if (ph[i] >= 1.0f) ph[i] -= 1.0f;
    }
    return m * (1.0f / 6.0f);
}

void drum_hit(int d, uint8_t vel)
{
    if (d < 0 || d >= DRUM_COUNT || vel == 0) return;
    const drum_params_t *p = &s_p[d];
    float a = vel_gain(vel) * p->level;
    switch (d) {
    case DRUM_KICK:
        s_kick.on = true; s_kick.amp = a; s_kick.env = 1.0f; s_kick.env_k = decay_coef(p->decay);
        s_kick.ph = 0.0f;                                   /* from a zero crossing: no click */
        s_kick.f0 = 50.0f * p->tune;
        s_kick.depth = 1.0f + 5.0f * p->tone;               /* starts at f0 x (1 + depth) */
        s_kick.sweep = 1.0f; s_kick.sweep_k = decay_coef(0.05f);
        break;
    case DRUM_SNARE:
        s_snare.on = true; s_snare.amp = a;
        s_snare.f1 = 180.0f * p->tune; s_snare.f2 = 330.0f * p->tune;
        s_snare.ph1 = s_snare.ph2 = 0.0f;
        s_snare.tone_env = 1.0f; s_snare.tone_k = decay_coef(0.15f);
        s_snare.noise_env = 1.0f; s_snare.noise_k = decay_coef(p->decay);
        s_snare.snappy = p->tone;
        svf_set(&s_snare.hp, 1500.0f, 0.7f);
        break;
    case DRUM_CLAP:
        s_clap.on = true; s_clap.amp = a; s_clap.n = 0;
        s_clap.gap = (uint32_t)(0.011f * s_fs);             /* the bursts, 11 ms apart */
        s_clap.burst = 1.0f; s_clap.burst_k = decay_coef(0.010f);
        s_clap.tail = 0.0f; s_clap.tail_k = decay_coef(p->decay);
        svf_set(&s_clap.bp, (800.0f + 800.0f * p->tone) * p->tune, 1.8f);
        break;
    case DRUM_HAT_CLOSED:
    case DRUM_HAT_OPEN:                                     /* one voice: closed cuts open off */
        s_hat.on = true; s_hat.amp = a; s_hat.env = 1.0f; s_hat.env_k = decay_coef(p->decay);
        for (int i = 0; i < 6; i++) s_hat.inc[i] = HAT_HZ[i] * p->tune / s_fs;
        svf_set(&s_hat.bp, 7000.0f + 3000.0f * p->tone, 1.2f);
        svf_set(&s_hat.hp, 6000.0f, 0.7f);
        break;
    case DRUM_TOM_LO:
    case DRUM_TOM_MID:
    case DRUM_TOM_HI:
    case DRUM_CONGA: {
        tom_t *t = &s_tom[d - DRUM_TOM_LO];
        t->on = true; t->amp = a; t->env = 1.0f; t->env_k = decay_coef(p->decay);
        t->ph = 0.0f;
        t->f0 = TOM_HZ[d - DRUM_TOM_LO] * p->tune;
        t->sweep = 1.0f; t->sweep_k = decay_coef(0.08f);    /* starts a third higher, settles fast */
        t->noise = p->tone * 0.5f;                           /* the toms' bit of noise (none on the conga) */
        t->noise_env = 1.0f; t->noise_k = decay_coef(0.12f);
        svf_set(&t->lp, t->f0 * 6.0f, 0.7f);
        break;
    }
    case DRUM_RIM:
        s_rim.on = true; s_rim.amp = a; s_rim.env = 1.0f; s_rim.env_k = decay_coef(p->decay);
        s_rim.ph1 = s_rim.ph2 = 0.0f;
        s_rim.f1 = 455.0f * p->tune; s_rim.f2 = 1667.0f * p->tune;
        svf_set(&s_rim.hp, 400.0f + 800.0f * p->tone, 0.7f);
        break;
    case DRUM_CLAVES:
        s_clav.on = true; s_clav.amp = a; s_clav.env = 1.0f; s_clav.env_k = decay_coef(p->decay);
        s_clav.ph = 0.0f; s_clav.f = 2500.0f * p->tune;
        break;
    case DRUM_COWBELL:
        s_bell.on = true; s_bell.amp = a;
        s_bell.fast = 1.0f; s_bell.fast_k = decay_coef(0.05f);
        s_bell.slow = 1.0f; s_bell.slow_k = decay_coef(p->decay);
        s_bell.inc[0] = 540.0f * p->tune / s_fs; s_bell.inc[1] = 800.0f * p->tune / s_fs;
        s_bell.ph[0] = s_bell.ph[1] = 0.0f;
        svf_set(&s_bell.bp, 1500.0f + 1500.0f * p->tone, 1.5f);
        break;
    case DRUM_CYMBAL:
        s_cym.on = true; s_cym.amp = a;
        s_cym.e1 = 1.0f; s_cym.e1_k = decay_coef(p->decay * 0.3f);
        s_cym.e2 = 1.0f; s_cym.e2_k = decay_coef(p->decay);
        for (int i = 0; i < 6; i++) s_cym.inc[i] = HAT_HZ[i] * p->tune / s_fs;
        svf_set(&s_cym.bp, 3500.0f + 2000.0f * p->tone, 0.8f);
        svf_set(&s_cym.hp, 7500.0f, 0.7f);
        break;
    case DRUM_MARACAS:
        s_mar.on = true; s_mar.amp = a;
        s_mar.att = 0.0f; s_mar.att_step = 1.0f / (0.004f * s_fs);   /* a 4 ms rise */
        s_mar.env = 1.0f; s_mar.env_k = decay_coef(p->decay);
        svf_set(&s_mar.hp, 4000.0f + 3000.0f * p->tone, 0.7f);
        break;
    }
}

static inline float kick(void)
{
    if (!s_kick.on) return 0.0f;
    float s = sinf(TWO_PI * s_kick.ph) * s_kick.env * s_kick.amp;
    s_kick.ph += s_kick.f0 * (1.0f + s_kick.depth * s_kick.sweep) / s_fs;
    if (s_kick.ph >= 1.0f) s_kick.ph -= 1.0f;
    s_kick.sweep *= s_kick.sweep_k;
    s_kick.env *= s_kick.env_k;
    if (s_kick.env < 1e-4f) s_kick.on = false;
    return s;
}

static inline float snare(void)
{
    if (!s_snare.on) return 0.0f;
    float tones = 0.6f * sinf(TWO_PI * s_snare.ph1) + 0.4f * sinf(TWO_PI * s_snare.ph2);
    s_snare.ph1 += s_snare.f1 / s_fs; if (s_snare.ph1 >= 1.0f) s_snare.ph1 -= 1.0f;
    s_snare.ph2 += s_snare.f2 / s_fs; if (s_snare.ph2 >= 1.0f) s_snare.ph2 -= 1.0f;
    float n = svf_run(&s_snare.hp, noise()).hp;
    float s = ((1.0f - s_snare.snappy) * tones * s_snare.tone_env
              + s_snare.snappy * 1.5f * n * s_snare.noise_env) * s_snare.amp;
    s_snare.tone_env *= s_snare.tone_k;
    s_snare.noise_env *= s_snare.noise_k;
    if (s_snare.tone_env < 1e-4f && s_snare.noise_env < 1e-4f) s_snare.on = false;
    return s;
}

static inline float clap(void)
{
    if (!s_clap.on) return 0.0f;
    s_clap.n++;
    if (s_clap.n == s_clap.gap || s_clap.n == 2 * s_clap.gap) s_clap.burst = 1.0f;
    if (s_clap.n == 3 * s_clap.gap) s_clap.tail = 0.7f;
    float s = svf_run(&s_clap.bp, noise()).bp * (s_clap.burst + s_clap.tail) * s_clap.amp * 4.0f;
    s_clap.burst *= s_clap.burst_k;
    s_clap.tail *= s_clap.tail_k;
    if (s_clap.n > 3 * s_clap.gap && s_clap.tail < 1e-4f) s_clap.on = false;
    return s;
}

static inline float hat(void)
{
    if (!s_hat.on) return 0.0f;
    float x = svf_run(&s_hat.bp, metal(s_hat.ph, s_hat.inc)).bp;
    x = svf_run(&s_hat.hp, x).hp;
    float s = x * s_hat.env * s_hat.amp * 6.0f;   /* step 32b: twice as loud, as they were faint */
    s_hat.env *= s_hat.env_k;
    if (s_hat.env < 1e-4f) s_hat.on = false;
    return s;
}

/* ------------------------------------------------------------ step 33's voices */

static inline float tom(tom_t *t)
{
    if (!t->on) return 0.0f;
    float s = sinf(TWO_PI * t->ph);
    if (t->noise > 0.0f) s += svf_run(&t->lp, noise()).lp * t->noise * t->noise_env * 2.0f;
    s *= t->env * t->amp;
    t->ph += t->f0 * (1.0f + 0.33f * t->sweep) / s_fs;
    if (t->ph >= 1.0f) t->ph -= 1.0f;
    t->sweep *= t->sweep_k;
    t->noise_env *= t->noise_k;
    t->env *= t->env_k;
    if (t->env < 1e-4f) t->on = false;
    return s;
}

static inline float rim(void)
{
    if (!s_rim.on) return 0.0f;
    float x = (sinf(TWO_PI * s_rim.ph1) > 0 ? 0.5f : -0.5f) + (sinf(TWO_PI * s_rim.ph2) > 0 ? 0.5f : -0.5f);
    s_rim.ph1 += s_rim.f1 / s_fs; if (s_rim.ph1 >= 1.0f) s_rim.ph1 -= 1.0f;
    s_rim.ph2 += s_rim.f2 / s_fs; if (s_rim.ph2 >= 1.0f) s_rim.ph2 -= 1.0f;
    float s = svf_run(&s_rim.hp, x).hp * s_rim.env * s_rim.amp * 1.2f;
    s_rim.env *= s_rim.env_k;
    if (s_rim.env < 1e-4f) s_rim.on = false;
    return s;
}

static inline float claves(void)
{
    if (!s_clav.on) return 0.0f;
    float s = sinf(TWO_PI * s_clav.ph) * s_clav.env * s_clav.amp;
    s_clav.ph += s_clav.f / s_fs; if (s_clav.ph >= 1.0f) s_clav.ph -= 1.0f;
    s_clav.env *= s_clav.env_k;
    if (s_clav.env < 1e-4f) s_clav.on = false;
    return s;
}

static inline float cowbell(void)
{
    if (!s_bell.on) return 0.0f;
    float m = 0.0f;
    for (int i = 0; i < 2; i++) {
        m += s_bell.ph[i] < 0.5f ? 0.5f : -0.5f;
        s_bell.ph[i] += s_bell.inc[i];
        if (s_bell.ph[i] >= 1.0f) s_bell.ph[i] -= 1.0f;
    }
    float s = svf_run(&s_bell.bp, m).bp * (0.6f * s_bell.fast + 0.4f * s_bell.slow) * s_bell.amp * 2.0f;
    s_bell.fast *= s_bell.fast_k;
    s_bell.slow *= s_bell.slow_k;
    if (s_bell.slow < 1e-4f) s_bell.on = false;
    return s;
}

static inline float cymbal(void)
{
    if (!s_cym.on) return 0.0f;
    float m = metal(s_cym.ph, s_cym.inc);
    float s = (svf_run(&s_cym.bp, m).bp * s_cym.e1 * 1.5f + svf_run(&s_cym.hp, m).hp * s_cym.e2 * 2.5f) * s_cym.amp;
    s_cym.e1 *= s_cym.e1_k;
    s_cym.e2 *= s_cym.e2_k;
    if (s_cym.e2 < 1e-4f) s_cym.on = false;
    return s;
}

static inline float maracas(void)
{
    if (!s_mar.on) return 0.0f;
    float s = svf_run(&s_mar.hp, noise()).hp * s_mar.att * s_mar.env * s_mar.amp * 2.0f;
    if (s_mar.att < 1.0f) s_mar.att += s_mar.att_step;
    else s_mar.env *= s_mar.env_k;
    if (s_mar.env < 1e-4f) s_mar.on = false;
    return s;
}

static bool more_active(void)
{
    return s_tom[0].on || s_tom[1].on || s_tom[2].on || s_tom[3].on
        || s_rim.on || s_clav.on || s_bell.on || s_cym.on || s_mar.on;
}

void drum_set_gain(float g) { s_gain = g < 0.0f ? 0.0f : g > 2.0f ? 2.0f : g; }

static void all_off(void)
{
    s_kick.on = s_snare.on = s_clap.on = s_hat.on = false;
    for (int i = 0; i < 4; i++) s_tom[i].on = false;
    s_rim.on = s_clav.on = s_bell.on = s_cym.on = s_mar.on = false;
}

/* ------------------------------------------------------------ the rest */

void drum_init(float fs)
{
    s_fs = fs;
    memset(&s_kick, 0, sizeof(s_kick));
    memset(&s_snare, 0, sizeof(s_snare));
    memset(&s_clap, 0, sizeof(s_clap));
    memset(&s_hat, 0, sizeof(s_hat));
    memset(s_tom, 0, sizeof(s_tom));
    memset(&s_rim, 0, sizeof(s_rim));
    memset(&s_clav, 0, sizeof(s_clav));
    memset(&s_bell, 0, sizeof(s_bell));
    memset(&s_cym, 0, sizeof(s_cym));
    memset(&s_mar, 0, sizeof(s_mar));
    s_p[DRUM_KICK]       = (drum_params_t){ 1.0f, 1.0f, 0.60f, 0.5f };
    s_p[DRUM_SNARE]      = (drum_params_t){ 0.8f, 1.0f, 0.25f, 0.5f };
    s_p[DRUM_CLAP]       = (drum_params_t){ 0.8f, 1.0f, 0.20f, 0.5f };
    s_p[DRUM_HAT_CLOSED] = (drum_params_t){ 0.8f, 1.0f, 0.06f, 0.5f };
    s_p[DRUM_HAT_OPEN]   = (drum_params_t){ 0.8f, 1.0f, 0.45f, 0.5f };
    s_p[DRUM_TOM_LO]     = (drum_params_t){ 0.9f, 1.0f, 0.50f, 0.5f };
    s_p[DRUM_TOM_MID]    = (drum_params_t){ 0.9f, 1.0f, 0.45f, 0.5f };
    s_p[DRUM_TOM_HI]     = (drum_params_t){ 0.9f, 1.0f, 0.40f, 0.5f };
    s_p[DRUM_CONGA]      = (drum_params_t){ 0.8f, 1.0f, 0.20f, 0.0f };
    s_p[DRUM_RIM]        = (drum_params_t){ 0.7f, 1.0f, 0.03f, 0.5f };
    s_p[DRUM_CLAVES]     = (drum_params_t){ 0.8f, 1.0f, 0.06f, 0.5f };
    s_p[DRUM_COWBELL]    = (drum_params_t){ 0.6f, 1.0f, 0.35f, 0.5f };
    s_p[DRUM_CYMBAL]     = (drum_params_t){ 0.75f, 1.0f, 1.20f, 0.5f };
    s_p[DRUM_MARACAS]    = (drum_params_t){ 0.5f, 1.0f, 0.06f, 0.5f };
    memset(s_map, -1, sizeof(s_map));
    s_map[36] = DRUM_KICK;
    s_map[38] = DRUM_SNARE;
    s_map[39] = DRUM_CLAP;
    s_map[40] = DRUM_HAT_OPEN;          /* so all five are on Bank A */
    s_map[42] = DRUM_HAT_CLOSED;
    s_map[44] = DRUM_HAT_CLOSED;
    s_map[46] = DRUM_HAT_OPEN;
    /* step 33: the rest of the pads (see drums.h), and the GM notes for the 808's extras */
    s_map[37] = DRUM_RIM;     s_map[41] = DRUM_TOM_LO;  s_map[43] = DRUM_TOM_MID;
    s_map[45] = DRUM_TOM_HI;  s_map[47] = DRUM_CONGA;   s_map[48] = DRUM_CLAVES;
    s_map[49] = DRUM_CYMBAL;  s_map[50] = DRUM_MARACAS; s_map[51] = DRUM_COWBELL;
    s_map[56] = DRUM_COWBELL; s_map[57] = DRUM_CYMBAL;  s_map[62] = DRUM_CONGA;
    s_map[63] = DRUM_CONGA;   s_map[64] = DRUM_CONGA;   s_map[70] = DRUM_MARACAS;
    s_map[75] = DRUM_CLAVES;
}

bool drum_midi(uint8_t status, uint8_t d1, uint8_t d2)
{
    uint8_t t = status & 0xF0;
    if (t == 0xB0 && (d1 == 120 || d1 == 123)) { all_off(); return false; }
    if ((status & 0x0F) != DRUM_CHANNEL) return false;
    if (t == 0x90) { if (d2 && d1 < 128 && s_map[d1] >= 0) drum_hit(s_map[d1], d2); return true; }
    return t == 0x80 || t == 0xA0 || t == 0xD0;    /* note-offs and the pads' pressure: not the synth's */
}

void drum_render_add(float *L, float *R, int n)
{
    if (!drum_active()) return;
    const float g = s_gain;
    const bool more = more_active();             /* skip step 33's voices when none is sounding */
    for (int i = 0; i < n; i++) {
        float x = kick() + snare() + clap() + hat();
        if (more) x += tom(&s_tom[0]) + tom(&s_tom[1]) + tom(&s_tom[2]) + tom(&s_tom[3])
                       + rim() + claves() + cowbell() + cymbal() + maracas();
        const float y = tanhf(x * DRUM_DRIVE) * g;  /* a gentle soft clip */
        L[i] += y;                                  /* (Sienna: its limiter, after, keeps the sum clean) */
        R[i] += y;
    }
}

bool drum_active(void) { return s_kick.on || s_snare.on || s_clap.on || s_hat.on || more_active(); }
