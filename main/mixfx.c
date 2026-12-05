/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* Colour and motion on the whole mix: see mixfx.h. */
#include "mixfx.h"
#include <math.h>
#include <string.h>

#define TWO_PI_F 6.28318531f
static float s_fs = 48000.0f;
static mixfx_params_t s_p, s_want;              /* in use, and asked for (the types change after a fade) */
static float s_cg, s_mg;                        /* each slot's effect, faded in (1) or out (0) */

/* ------------------------------------------------------------ lines (short: static, a few KB) */
#define ML 2048                                 /* 42 ms: the longest delay any of them needs */
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define MIX_LINES EXT_RAM_BSS_ATTR                  /* in PSRAM: 16 KB of internal RAM is too dear (the cache keeps up) */
#else
#define MIX_LINES
#endif
static MIX_LINES float s_bl[ML], s_br[ML];      /* left and right (the ensemble and rotary use left for mono) */
static int s_w;
static inline float tapf(const float *b, float d)   /* d samples ago, between samples */
{
    float pos = (float)s_w - d;
    while (pos < 0) pos += ML;
    const int i = (int)pos;
    const float f = pos - (float)i;
    const float a = b[i & (ML - 1)], c = b[(i + 1) & (ML - 1)];
    return a + (c - a) * f;
}
static inline float lp1(float *z, float x, float a) { *z += a * (x - *z); return *z; }
static float lp_coef(float hz) { return 1.0f - expf(-TWO_PI_F * hz / s_fs); }

/* ------------------------------------------------------------ state */
static float s_tl, s_tr;                        /* colour: the tone filters */
static float s_hold_l, s_hold_r;                /* lo-fi: the held sample */
static int s_hold_n;
static float s_ph1, s_ph2;                      /* motion: LFO phases, 0..1 */
static float s_ap[2][6], s_apfb[2], s_ap_a0;    /* phaser: the six allpasses' states, feedback, last coefficient */
static float s_flfb[2];                         /* flanger: feedback */
static float s_hspeed, s_dspeed, s_hph, s_dph;  /* rotary: horn and drum speeds (Hz) and angles (0..1) */
static float s_xo;                              /* rotary: the crossover's low-pass */

/* turns a phasor (cos, sin) on by one step (its own cos and sin) */
static inline void spin(float *c, float *s, float rc, float rs)
{
    const float c2 = *c * rc - *s * rs;
    *s = *s * rc + *c * rs;
    *c = c2;
}

static int s_fill;                              /* samples left before a new motion type starts fading in */

/* steps the motion slot's fade; a new type waits until its lines hold the sound, so its taps don't start on silence */
static inline void motion_gain(bool fading_out, float down, float up)
{
    if (fading_out) s_mg = s_mg > down ? s_mg - down : 0.0f;
    else if (s_fill > 0) s_fill--;
    else s_mg = s_mg + up < 1.0f ? s_mg + up : 1.0f;
}

static void reset_motion(void)
{
    s_fill = (int)(0.016f * s_fs);
    memset(s_bl, 0, sizeof(s_bl));
    memset(s_br, 0, sizeof(s_br));
    memset(s_ap, 0, sizeof(s_ap));
    s_apfb[0] = s_apfb[1] = s_flfb[0] = s_flfb[1] = 0.0f;
    s_xo = 0.0f;
    s_ap_a0 = 0.0f;
}

bool mixfx_init(float fs)
{
    s_fs = fs;
    memset(&s_p, 0, sizeof(s_p));
    s_want = s_p;
    s_cg = s_mg = 0.0f;
    s_tl = s_tr = s_hold_l = s_hold_r = 0.0f;
    s_hold_n = 0;
    s_ph1 = 0.0f; s_ph2 = 0.25f;
    s_hspeed = 0.8f; s_dspeed = 0.7f; s_hph = s_dph = 0.0f;
    reset_motion();
    return true;
}

void mixfx_set(const mixfx_params_t *p)
{
    s_want = *p;
    /* the settings that don't change a type take effect now; the types wait for their fades */
    const int c = s_p.colour, m = s_p.motion;
    s_p = *p;
    s_p.colour = c;
    s_p.motion = m;
}

bool mixfx_active(void)
{
    return s_p.colour || s_p.motion || s_want.colour || s_want.motion || s_cg > 0.0f || s_mg > 0.0f;
}

/* ------------------------------------------------------------ colour */
static inline float soft(float x)               /* tanh, near enough, and never past 1 */
{
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

static void colour(float *l, float *r, int n)
{
    const float a = s_p.amount;
    const float tone = lp_coef(1500.0f * powf(12.0f, s_p.tone));           /* 1.5 .. 18 kHz */
    const float down = 1.0f / (0.010f * s_fs), up = 1.0f / (0.030f * s_fs);
    const bool fading_out = s_want.colour != s_p.colour;
    if (s_p.colour == COL_DRIVE) {
        const float pre = 1.0f + 15.0f * a * a, post = 1.0f / sqrtf(pre);   /* up to +24 dB in, about level out */
        for (int i = 0; i < n; i++) {
            s_cg = fading_out ? (s_cg > down ? s_cg - down : 0.0f) : (s_cg + up < 1.0f ? s_cg + up : 1.0f);
            const float yl = lp1(&s_tl, soft(l[i] * pre) * post, tone);
            const float yr = lp1(&s_tr, soft(r[i] * pre) * post, tone);
            l[i] += (yl - l[i]) * s_cg;
            r[i] += (yr - r[i]) * s_cg;
        }
    } else if (s_p.colour == COL_LOFI) {
        const float bits = 12.0f - 7.0f * a;                                /* 12 bits (a DX7) .. 5 */
        const float step = 2.0f / exp2f(bits), inv = 1.0f / step;
        const int hold = 1 + (int)(5.0f * a + 0.5f);                        /* 48 kHz .. 8 kHz */
        for (int i = 0; i < n; i++) {
            s_cg = fading_out ? (s_cg > down ? s_cg - down : 0.0f) : (s_cg + up < 1.0f ? s_cg + up : 1.0f);
            if (s_hold_n <= 0) {
                s_hold_l = floorf(l[i] * inv + 0.5f) * step;
                s_hold_r = floorf(r[i] * inv + 0.5f) * step;
                s_hold_n = hold;
            }
            s_hold_n--;
            const float yl = lp1(&s_tl, s_hold_l, tone), yr = lp1(&s_tr, s_hold_r, tone);
            l[i] += (yl - l[i]) * s_cg;
            r[i] += (yr - r[i]) * s_cg;
        }
    } else {                                    /* off: only fading out what was on (nothing to do) */
        s_cg = 0.0f;
    }
    if (fading_out && s_cg <= 0.0f) {           /* faded out: the new type, from a clean start */
        s_p.colour = s_want.colour;
        s_tl = s_tr = s_hold_l = s_hold_r = 0.0f;
        s_hold_n = 0;
    }
    if (fabsf(s_tl) < 1e-20f) s_tl = 0.0f;
    if (fabsf(s_tr) < 1e-20f) s_tr = 0.0f;
}

/* ------------------------------------------------------------ motion */
static inline float tri(float ph) { return ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph; }   /* -1..1 */

static void motion(float *l, float *r, int n)
{
    const float d = s_p.depth;
    const float down = 1.0f / (0.010f * s_fs), up = 1.0f / (0.030f * s_fs);
    const bool fading_out = s_want.motion != s_p.motion;
    const float ms = s_fs * 0.001f;
    switch (s_p.motion) {
    case MOT_ENSEMBLE: {
        /* three taps around 8 ms, each moved by a slow and a fast sine at 120 degrees apart */
        const float r1 = (0.3f + 0.9f * s_p.rate) / s_fs, r2 = (4.0f + 5.0f * s_p.rate) / s_fs;
        /* (the sines turn as phasors, a few multiplies a sample; their phases are kept per block) */
        float c1 = cosf(TWO_PI_F * s_ph1), s1 = sinf(TWO_PI_F * s_ph1), c2 = cosf(TWO_PI_F * s_ph2), s2 = sinf(TWO_PI_F * s_ph2);
        const float rc1 = cosf(TWO_PI_F * r1), rs1 = sinf(TWO_PI_F * r1), rc2 = cosf(TWO_PI_F * r2), rs2 = sinf(TWO_PI_F * r2);
        static const float oc[3] = { 1.0f, -0.5f, -0.5f }, os[3] = { 0.0f, 0.8660254f, -0.8660254f };   /* 0, 120, 240 degrees */
        for (int i = 0; i < n; i++) {
            motion_gain(fading_out, down, up);
            const float m = 0.5f * (l[i] + r[i]);
            s_bl[s_w] = m;
            spin(&c1, &s1, rc1, rs1);
            spin(&c2, &s2, rc2, rs2);
            float t[3];
            for (int k = 0; k < 3; k++) {
                const float mod = (1.6f * (s1 * oc[k] + c1 * os[k]) + 0.25f * (s2 * oc[k] + c2 * os[k])) * ms * d;
                t[k] = tapf(s_bl, 8.0f * ms + mod);
            }
            const float wl = 0.6f * t[0] + 0.4f * t[1], wr = 0.6f * t[2] + 0.4f * t[1];
            l[i] += 0.8f * wl * s_mg;
            r[i] += 0.8f * wr * s_mg;
            s_w = (s_w + 1) & (ML - 1);
        }
        s_ph1 += (float)n * r1; s_ph1 -= floorf(s_ph1);
        s_ph2 += (float)n * r2; s_ph2 -= floorf(s_ph2);
        break;
    }
    case MOT_PHASER: {
        /* six first-order allpasses swept between about 200 Hz and 3 kHz, left and right a quarter apart */
        const float rate = (0.05f + 1.5f * s_p.rate * s_p.rate) / s_fs;
        const float fb = 0.2f + 0.5f * d;
        for (int i0 = 0; i0 < n; i0 += 8) {                                 /* the coefficients every 8 samples */
            float a[2];
            for (int c = 0; c < 2; c++) {
                const float ph = s_ph1 + (c ? 0.25f : 0.0f);
                const float sweep = 0.5f + 0.5f * tri(ph - floorf(ph));
                const float hz = 200.0f * exp2f(4.0f * sweep * (0.4f + 0.6f * d));
                const float t = tanf(3.14159265f * hz / s_fs);
                a[c] = (t - 1.0f) / (t + 1.0f);
            }
            for (int i = i0; i < i0 + 8 && i < n; i++) {
                motion_gain(fading_out, down, up);
                s_ph1 += rate; if (s_ph1 >= 1.0f) s_ph1 -= 1.0f;
                float *x[2] = { &l[i], &r[i] };
                for (int c = 0; c < 2; c++) {
                    float v = *x[c] + fb * s_apfb[c];
                    for (int k = 0; k < 6; k++) {                           /* y = a v + z; z = v - a y */
                        const float y = a[c] * v + s_ap[c][k];
                        s_ap[c][k] = v - a[c] * y;
                        v = y;
                    }
                    s_apfb[c] = v;
                    *x[c] += (0.5f * (*x[c] + v) - *x[c]) * s_mg;
                }
            }
        }
        for (int c = 0; c < 2; c++) for (int k = 0; k < 6; k++) if (fabsf(s_ap[c][k]) < 1e-20f) s_ap[c][k] = 0.0f;
        break;
    }
    case MOT_FLANGER: {
        /* a delay of 0.3 to 4.3 ms, swept, with feedback; the right swept the other way */
        const float rate = (0.03f + 0.8f * s_p.rate * s_p.rate) / s_fs;
        const float fb = 0.3f + 0.55f * d;
        for (int i = 0; i < n; i++) {
            motion_gain(fading_out, down, up);
            s_ph1 += rate; if (s_ph1 >= 1.0f) s_ph1 -= 1.0f;
            const float sw = 0.5f + 0.5f * tri(s_ph1);
            const float dl = (0.3f + 4.0f * sw) * ms, dr = (0.3f + 4.0f * (1.0f - sw)) * ms;
            const float el = tapf(s_bl, dl), er = tapf(s_br, dr);
            s_bl[s_w] = l[i] + fb * el;
            s_br[s_w] = r[i] + fb * er;
            s_w = (s_w + 1) & (ML - 1);
            l[i] += (0.5f * (l[i] + el) - l[i]) * s_mg;
            r[i] += (0.5f * (r[i] + er) - r[i]) * s_mg;
        }
        break;
    }
    case MOT_ROTARY: {
        /* a horn (above 800 Hz) and a drum (below), each turning, heard by two microphones a quarter
         * turn apart: the horn's pitch wobbles (Doppler) and both swell and fade as they turn */
        const float scale = 0.8f + 0.4f * s_p.rate;
        const float hw = (s_p.fast ? 6.7f : 0.83f) * scale, dw = (s_p.fast ? 5.7f : 0.67f) * scale;
        const float ha = 1.0f - expf(-(float)n / (0.7f * s_fs)), da = 1.0f - expf(-(float)n / (3.0f * s_fs));
        s_hspeed += (hw - s_hspeed) * ha;              /* the horn speeds up in under a second, the drum in a few */
        s_dspeed += (dw - s_dspeed) * da;
        const float xo = lp_coef(800.0f);
        float hc = cosf(TWO_PI_F * s_hph), hs = sinf(TWO_PI_F * s_hph), dc = cosf(TWO_PI_F * s_dph), ds = sinf(TWO_PI_F * s_dph);
        const float hstep = TWO_PI_F * s_hspeed / s_fs, dstep = TWO_PI_F * s_dspeed / s_fs;
        const float hrc = cosf(hstep), hrs = sinf(hstep), drc = cosf(dstep), drs = sinf(dstep);
        for (int i = 0; i < n; i++) {
            motion_gain(fading_out, down, up);
            const float m = 0.5f * (l[i] + r[i]);
            const float lo = lp1(&s_xo, m, xo), hi = m - lo;
            s_bl[s_w] = hi;
            spin(&hc, &hs, hrc, hrs);
            spin(&dc, &ds, drc, drs);
            const float dop = 0.35f * ms * d;
            const float hl = tapf(s_bl, 1.0f * ms + dop * hs) * (1.0f + 0.5f * d * hs);
            const float hr = tapf(s_bl, 1.0f * ms + dop * hc) * (1.0f + 0.5f * d * hc);
            const float dl = lo * (1.0f + 0.3f * d * ds), dr = lo * (1.0f + 0.3f * d * dc);
            s_w = (s_w + 1) & (ML - 1);
            l[i] += (hl + dl - l[i]) * s_mg;
            r[i] += (hr + dr - r[i]) * s_mg;
        }
        s_hph += (float)n * s_hspeed / s_fs; s_hph -= floorf(s_hph);
        s_dph += (float)n * s_dspeed / s_fs; s_dph -= floorf(s_dph);
        if (fabsf(s_xo) < 1e-20f) s_xo = 0.0f;
        break;
    }
    default:
        s_mg = 0.0f;
        break;
    }
    if (fading_out && s_mg <= 0.0f) {           /* faded out: the new type, from a clean start */
        s_p.motion = s_want.motion;
        reset_motion();
    }
}

void mixfx_process(float *l, float *r, int n)
{
    if (s_p.colour || s_want.colour) colour(l, r, n);
    if (s_p.motion || s_want.motion) motion(l, r, n);
}
