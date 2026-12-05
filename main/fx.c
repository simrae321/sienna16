/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The effects: see fx.h. */
#include "fx.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
/* Internal RAM while enough stays free, else PSRAM. Since step 26b the USB host and the screen have
 * taken theirs before the effects start, so "enough" is what's still to come: I2S, the audio and MIDI
 * tasks, the keyboard's transfers, with room to spare. */
#define FX_KEEP_INTERNAL (64 * 1024)
static void *alloc_fast(size_t n)
{
    void *p = NULL;
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + FX_KEEP_INTERNAL)
        p = heap_caps_calloc(1, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM);
}
static void *alloc_big(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM); }
static bool is_internal(const void *p) { return esp_ptr_internal(p); }
#else
static void *alloc_fast(size_t n) { return calloc(1, n); }
static void *alloc_big(size_t n) { return calloc(1, n); }
static bool is_internal(const void *p) { (void)p; return true; }
#endif

#define TWO_PI_F 6.28318531f

/* ------------------------------------------------------------ a delay line */
typedef struct { float *b; int len, w; } line_t;

static bool line_new(line_t *l, int len, bool big)
{
    l->len = len;
    l->w = 0;
    l->b = big ? alloc_big(sizeof(float) * (size_t)len) : alloc_fast(sizeof(float) * (size_t)len);
    return l->b != NULL;
}
static inline void push(line_t *l, float x) { l->b[l->w] = x; if (++l->w == l->len) l->w = 0; }
static inline float tap(const line_t *l, int d)            /* written d samples ago, 1..len */
{
    int i = l->w - d;
    return l->b[i < 0 ? i + l->len : i];
}
static inline float tapf(const line_t *l, float d)          /* between samples: 1..len-1 */
{
    int i = (int)d;
    float f = d - (float)i;
    float a = tap(l, i), b = tap(l, i + 1);
    return a + (b - a) * f;
}
/* Schroeder allpass on line l, the line's whole length as its delay: v = x - g d, y = d + g v */
static inline float allpass(line_t *l, float x, float g)
{
    float d = tap(l, l->len);
    float v = x - g * d;
    push(l, v);
    return d + g * v;
}
static inline float allpass_mod(line_t *l, float x, float g, float delay)
{
    float d = tapf(l, delay);
    float v = x - g * d;
    push(l, v);
    return d + g * v;
}
static inline float allpass_d(line_t *l, float x, float g, int d)   /* (a delay shorter than the line) */
{
    float y = tap(l, d);
    float v = x - g * y;
    push(l, v);
    return y + g * v;
}
static inline float lp1(float *z, float x, float a) { *z += a * (x - *z); return *z; }
static float lp_coef(float hz, float fs) { return 1.0f - expf(-TWO_PI_F * hz / fs); }

/* ------------------------------------------------------------ state */
static float s_fs = 48000.0f;
static bool s_ok;
static char s_mem[128] = "not started";

/* A strip: one part's chorus and delay (step 24: each part has its own; the reverb is shared) */
#define CH_LEN 512                      /* 10.6 ms at 48 kHz */
typedef struct {
    bool ok;
    fx_params_t p;
    line_t ch, chd, chr;                /* the dry sound, and (step 17) what's sent to the delay and reverb */
    float chd_lpl, chd_lpr, chr_lpl, chr_lpr;
    float ch_ph, ch_amt, ch_lpl, ch_lpr;
    line_t dl, dr;                      /* the echo */
    float dtime, dfb, dlpl, dlpr;
    float rsend;                        /* its echoes into the reverb, as it moves */
    int quiet;                          /* samples since anything went in or came out (Part B's: skipped) */
} strip_t;
static strip_t s_st[FX_STRIPS];
static float s_ch_lpa, s_dlpa, s_dglide;

/* reverb: lengths at Dattorro's 29761 Hz, scaled to ours */
static const int R_IN[4] = { 142, 107, 379, 277 };
static line_t s_rin[4];
static line_t s_lap1, s_ld1, s_lap2, s_ld2;   /* left half of the tank: 672 (moving), 4453, 1800, 3720 */
static line_t s_rap1, s_rd1, s_rap2, s_rd2;   /* right half: 908 (moving), 4217, 2656, 3163 */
static float s_scale, s_exc, s_lap1_d, s_rap1_d;
static float s_rbw, s_rbwa, s_rdl, s_rdr, s_rdampa, s_rdecay, s_rlfo;
static int s_tl[7], s_tr[7];                  /* the output taps, scaled */
/* the type (fx.h): the tank's size, and its delays and taps at that size */
static int s_rtype = FX_PLATE, s_rtype_want = FX_PLATE;
static float s_rsize = 1.0f, s_rexc = 1.0f, s_rlfo_hz = 1.0f, s_rdiff1 = 0.75f, s_rdiff2 = 0.625f;
static int s_z_ld1, s_z_ld2, s_z_lap2, s_z_rd1, s_z_rd2, s_z_rap2, s_ztl[7], s_ztr[7];
static float s_rout = 1.0f;                   /* the reverb's output while the type changes: down, then up again */
static line_t s_pre;                          /* the hall's pre-delay */
static int s_pre_d;
/* the shimmer: the reverb's sound an octave up (two heads sweeping a short line), fed back in */
#define SH_W 2048
static line_t s_sh;
static float s_sh_ph, s_sh_fb, s_sh_hp, s_sh_lp, s_sh_back;

static int sc(int n) { int v = (int)((float)n * s_scale + 0.5f); return v < 1 ? 1 : v; }

static bool strip_new(strip_t *t, int dlen, bool psram)
{
    memset(t, 0, sizeof(*t));
    t->ok = line_new(&t->ch, CH_LEN, psram) && line_new(&t->chd, CH_LEN, psram) && line_new(&t->chr, CH_LEN, psram)
         && line_new(&t->dl, dlen, true) && line_new(&t->dr, dlen, true);
    t->dtime = 0.3f * s_fs;
    return t->ok;
}

/* the tank at the type's size: its delays and output taps (all within the lines, which are the plate's) */
static int zs(int len) { int v = (int)((float)len * s_rsize + 0.5f); return v < 1 ? 1 : v > len ? len : v; }
static void rev_type(int type)
{
    s_rtype = type;
    s_rsize = type == FX_ROOM ? 0.5f : 1.0f;
    s_rexc = type == FX_HALL ? 2.0f : type == FX_ROOM ? 0.5f : 1.0f;        /* how far the tank's allpasses move */
    s_rlfo_hz = type == FX_HALL ? 0.6f : 1.0f;
    s_rdiff1 = type == FX_HALL ? 0.5f : 0.75f;                              /* the input's diffusion */
    s_rdiff2 = type == FX_HALL ? 0.45f : 0.625f;
    s_pre_d = type == FX_HALL ? (int)(0.03f * s_fs) : 0;
    s_z_ld1 = zs(s_ld1.len); s_z_ld2 = zs(s_ld2.len); s_z_lap2 = zs(s_lap2.len);
    s_z_rd1 = zs(s_rd1.len); s_z_rd2 = zs(s_rd2.len); s_z_rap2 = zs(s_rap2.len);
    for (int i = 0; i < 7; i++) { s_ztl[i] = zs(s_tl[i]); s_ztr[i] = zs(s_tr[i]); }
    s_sh_fb = type == FX_SHIMMER ? 0.42f : 0.0f;
}

bool fx_init(float fs)
{
    s_fs = fs;
    s_scale = fs / 29761.0f;
    int dlen = (int)(FX_DELAY_MAX_S * fs) + 4;
    bool ok = strip_new(&s_st[0], dlen, false);
    for (int i = 0; i < 4; i++) ok = ok && line_new(&s_rin[i], sc(R_IN[i]), false);
    s_exc = 16.0f * s_scale;
    s_lap1_d = (float)sc(672);
    s_rap1_d = (float)sc(908);
    ok = ok && line_new(&s_lap1, (int)(s_lap1_d + 2.0f * s_exc) + 3, false)   /* (the hall moves twice as far) */ && line_new(&s_ld1, sc(4453), false)
            && line_new(&s_lap2, sc(1800), false) && line_new(&s_ld2, sc(3720), false)
            && line_new(&s_rap1, (int)(s_rap1_d + 2.0f * s_exc) + 3, false) && line_new(&s_rd1, sc(4217), false)
            && line_new(&s_rap2, sc(2656), false) && line_new(&s_rd2, sc(3163), false)
            && line_new(&s_pre, (int)(0.04f * fs) + 2, true) && line_new(&s_sh, SH_W + 4, true);   /* (PSRAM: read in order, so the cache serves them) */
    /* Part B's, all in PSRAM: its chorus lines are small enough to live in the cache, and the internal RAM
     * stays as step 22 left it, for the screen, USB and I2S. (No room at all: Part B shares Part A's.) */
    for (int k = 1; k < FX_STRIPS; k++) if (ok) strip_new(&s_st[k], dlen, true);
    static const int tl[7] = { 266, 2974, 1913, 1996, 1990, 187, 1066 };
    static const int tr[7] = { 353, 3627, 1228, 2673, 2111, 335, 121 };
    for (int i = 0; i < 7; i++) { s_tl[i] = sc(tl[i]); s_tr[i] = sc(tr[i]); }
    rev_type(FX_PLATE);
    s_ch_lpa = lp_coef(9000.0f, fs);        /* the chorus's bucket-brigade darkening */
    s_dlpa = lp_coef(6000.0f, fs);          /* each echo a little darker */
    s_rbwa = lp_coef(10000.0f, fs);         /* the reverb's input bandwidth */
    s_dglide = 1.0f - expf(-1.0f / (0.08f * fs));   /* delay time glides over ~80 ms */
    s_ok = ok;
    if (ok) {
        int fast = 0, total = 0, strips = 0;
        line_t *all[] = { &s_rin[0], &s_rin[1], &s_rin[2], &s_rin[3], &s_lap1, &s_ld1, &s_lap2, &s_ld2,
                          &s_rap1, &s_rd1, &s_rap2, &s_rd2, &s_pre, &s_sh };
        for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
            total += all[i]->len * 4;
            if (is_internal(all[i]->b)) fast += all[i]->len * 4;
        }
        for (int k = 0; k < FX_STRIPS; k++) {
            if (!s_st[k].ok) continue;
            strips++;
            line_t *ch[] = { &s_st[k].ch, &s_st[k].chd, &s_st[k].chr };
            for (int i = 0; i < 3; i++) { total += ch[i]->len * 4; if (is_internal(ch[i]->b)) fast += ch[i]->len * 4; }
        }
        snprintf(s_mem, sizeof(s_mem), "%d choruses + reverb %d KB (%d KB in internal RAM), %d echoes %d KB in PSRAM",
                 strips, total / 1024, fast / 1024, strips, strips * 2 * dlen * 4 / 1024);
    } else {
        snprintf(s_mem, sizeof(s_mem), "no memory: effects off");
    }
    fx_params_t p = { 0, 0.5f, 0.4f, 0.3f, 0, 1.5f, 6000.0f, 0, FX_PLATE };
    for (int k = 0; k < FX_STRIPS; k++) {
        fx_set(k, &p);
        s_st[k].ch_amt = s_st[k].p.chorus;
        s_st[k].rsend = s_st[k].p.rev_send;
    }
    return ok;
}

const char *fx_memory(void) { return s_mem; }
bool fx_own(int strip) { return strip >= 0 && strip < FX_STRIPS && s_st[strip].ok; }

void fx_set(int strip, const fx_params_t *p)
{
    if (strip < 0 || strip >= FX_STRIPS) return;
    strip_t *t = &s_st[strip];
    t->p = *p;
    if (t->p.delay_s < 0.02f) t->p.delay_s = 0.02f;
    if (t->p.delay_s > FX_DELAY_MAX_S) t->p.delay_s = FX_DELAY_MAX_S;
    if (t->p.delay_fb > 0.9f) t->p.delay_fb = 0.9f;
    t->dfb = t->p.delay_fb;
    if (strip == 0) {                       /* the reverb's own settings: Part A's */
        /* the tank goes round once in 21589 of Dattorro's samples (0.725 s), through the decay 4 times */
        float tt = p->rev_time_s < 0.1f ? 0.1f : p->rev_time_s;
        if (p->rev_type >= 0 && p->rev_type < FX_REV_TYPES) s_rtype_want = p->rev_type;
        const float size = s_rtype_want == FX_ROOM ? 0.5f : 1.0f;            /* (a smaller tank goes round sooner) */
        float d = powf(10.0f, -3.0f * 0.7254f * size / (4.0f * tt));
        s_rdecay = d > 0.97f ? 0.97f : d;
        s_rdampa = lp_coef(p->rev_tone_hz, s_fs);
    }
}

static bool all_zero(const float *a, int n)
{
    if (!a) return true;
    for (int i = 0; i < n; i++) if (a[i] != 0.0f) return false;
    return true;
}

/* One strip over the block: its chorus and delay, added into l, r (the dry and echoes) and rev (what
 * goes on to the reverb). The arithmetic is step 22's, so Part A alone sounds exactly as before. */
static void strip_run(strip_t *t, const fx_in_t *in, float *l_out, float *r_out, float *rev_out, bool first, int n)
{
    const float inv = 1.0f / (float)n;
    const float ch0 = t->ch_amt, ch_step = (t->p.chorus - ch0) * inv;
    const float rs0 = t->rsend, rs_step = (t->p.rev_send - rs0) * inv;
    t->ch_amt = t->p.chorus; t->rsend = t->p.rev_send;
    const float ch_inc = t->p.chorus_hz / s_fs;
    const float ms = s_fs * 0.001f;
    const float dtarget = t->p.delay_s * s_fs;
    const float dmax = (float)(t->dl.len - 2);
    float peak = 0.0f;

    for (int i = 0; i < n; i++) {
        const float x = in->in[i];
        const float ca = ch0 + ch_step * (float)i;
        const float ds = in->dsend[i], rs = in->rsend[i];     /* already scaled by the part's sends (step 17) */
        const float rsend = rs0 + rs_step * (float)i;         /* its echoes into the reverb */

        /* ---- chorus: always written, so it starts cleanly. The sends go through it too, so the
         * delay and reverb hear what they did when the sends were taken after it (step 17). */
        push(&t->ch, x);
        push(&t->chd, ds);
        push(&t->chr, rs);
        const float xl = in->in_l ? in->in_l[i] : x, xr = in->in_r ? in->in_r[i] : x;   /* panned (step 22) */
        float l = xl, r = xr, dly_in = ds, rev_in = rs;
        if (ca > 0.0005f) {
            t->ch_ph += ch_inc;
            if (t->ch_ph >= 1.0f) t->ch_ph -= 1.0f;
            float tri = t->ch_ph < 0.5f ? 4.0f * t->ch_ph - 1.0f : 3.0f - 4.0f * t->ch_ph;   /* -1..1 */
            float depth = (0.4f + 1.6f * ca) * ms;           /* sweep: ±0.4 ms up to ±2 ms */
            float centre = 3.5f * ms;
            float wl = lp1(&t->ch_lpl, tapf(&t->ch, centre + depth * tri), s_ch_lpa);
            float wr = lp1(&t->ch_lpr, tapf(&t->ch, centre - depth * tri), s_ch_lpa);
            float wet = 0.8f * ca;
            float dry = 1.0f - 0.25f * ca;
            l = dry * xl + wet * wl;
            r = dry * xr + wet * wr;
            float a = centre + depth * tri, b = centre - depth * tri;
            float dl = lp1(&t->chd_lpl, tapf(&t->chd, a), s_ch_lpa), dr = lp1(&t->chd_lpr, tapf(&t->chd, b), s_ch_lpa);
            float rl = lp1(&t->chr_lpl, tapf(&t->chr, a), s_ch_lpa), rr = lp1(&t->chr_lpr, tapf(&t->chr, b), s_ch_lpa);
            dly_in = dry * ds + 0.5f * wet * (dl + dr);
            rev_in = dry * rs + 0.5f * wet * (rl + rr);
        }

        /* ---- delay: ping-pong, the left line feeding the right and back */
        t->dtime += (dtarget - t->dtime) * s_dglide;
        float dt = t->dtime < 1.0f ? 1.0f : t->dtime > dmax ? dmax : t->dtime;
        float el = tapf(&t->dl, dt), er = tapf(&t->dr, dt);
        float fl = lp1(&t->dlpl, el, s_dlpa), fr = lp1(&t->dlpr, er, s_dlpa);
        push(&t->dl, dly_in + t->dfb * fr);
        push(&t->dr, t->dfb * fl);
        l += el + 0.25f * er;                                 /* not quite hard left and right */
        r += er + 0.25f * el;
        float e = fabsf(el) + fabsf(er) + fabsf(x) + fabsf(ds) + fabsf(rs);   /* anything in or out */
        if (e > peak) peak = e;

        float v = rev_in + rsend * 0.625f * (el + er);        /* 0.5 x (1.25 el + 1.25 er) */
        if (first) { l_out[i] = l; r_out[i] = r; rev_out[i] = v; }
        else { l_out[i] += l; r_out[i] += r; rev_out[i] += v; }
    }
    if (fabsf(t->dlpl) < 1e-20f) t->dlpl = 0;
    if (fabsf(t->dlpr) < 1e-20f) t->dlpr = 0;
    t->quiet = peak < 1e-7f ? t->quiet + n : 0;
}

void fx_process(const fx_in_t *in, int parts, float *L, float *R, int n)
{
    if (parts > FX_STRIPS) parts = FX_STRIPS;
    if (!s_ok) {                                              /* no effects: the dry sound */
        for (int i = 0; i < n; i++) { L[i] = 0.0f; R[i] = 0.0f; }
        for (int k = 0; k < parts; k++)
            for (int i = 0; i < n; i++) {
                L[i] += in[k].in_l ? in[k].in_l[i] : in[k].in[i];
                R[i] += in[k].in_r ? in[k].in_r[i] : in[k].in[i];
            }
        return;
    }
    static float rev[FX_MAX_BLOCK];                           /* (static: the audio task's stack is small) */
    if (n > FX_MAX_BLOCK) n = FX_MAX_BLOCK;
    bool silent[FX_STRIPS] = { false };
    for (int k = 1; k < parts; k++)
        silent[k] = all_zero(in[k].in, n) && all_zero(in[k].in_l, n) && all_zero(in[k].in_r, n)
                 && all_zero(in[k].dsend, n) && all_zero(in[k].rsend, n);
    /* a part with no strip of its own (no room for it) goes through Part A's, mixed in */
    fx_in_t a = in[0];
    static float m_in[FX_MAX_BLOCK], m_l[FX_MAX_BLOCK], m_r[FX_MAX_BLOCK], m_d[FX_MAX_BLOCK], m_rs[FX_MAX_BLOCK];
    for (int k = 1; k < parts; k++) {
        if (s_st[k].ok || silent[k]) continue;
        for (int i = 0; i < n; i++) {
            m_l[i] = (a.in_l ? a.in_l[i] : a.in[i]) + (in[k].in_l ? in[k].in_l[i] : in[k].in[i]);
            m_r[i] = (a.in_r ? a.in_r[i] : a.in[i]) + (in[k].in_r ? in[k].in_r[i] : in[k].in[i]);
            m_in[i] = a.in[i] + in[k].in[i];
            m_d[i] = a.dsend[i] + in[k].dsend[i];
            m_rs[i] = a.rsend[i] + in[k].rsend[i];
        }
        a.in = m_in; a.in_l = m_l; a.in_r = m_r; a.dsend = m_d; a.rsend = m_rs;
    }
    strip_run(&s_st[0], &a, L, R, rev, true, n);              /* Part A's strip: always */
    for (int k = 1; k < parts; k++) {
        strip_t *t = &s_st[k];
        if (!t->ok) continue;
        /* nothing going in, and nothing out for longer than an echo takes: skipped */
        if (silent[k] && (float)t->quiet > t->dtime + (float)(CH_LEN + n)) continue;
        strip_run(t, &in[k], L, R, rev, false, n);
    }

    /* ---- the reverb, shared. A change of type fades the reverb out, changes, and
     * fades it back in over 50 ms (out over 8 ms first), so the tank's new shape never clicks. */
    const float lfo_inc = s_rlfo_hz / s_fs;                   /* the tank's slow movement */
    const bool changing = s_rtype_want != s_rtype;
    const float rdown = 1.0f / (0.008f * s_fs), rup = 1.0f / (0.05f * s_fs);   /* out over 8 ms, in over 50 */
    const float exc = s_exc * s_rexc;
    for (int i = 0; i < n; i++) {
        s_rlfo += lfo_inc;
        if (s_rlfo >= 1.0f) s_rlfo -= 1.0f;
        float m = sinf(TWO_PI_F * s_rlfo);
        float v = lp1(&s_rbw, rev[i], s_rbwa) + s_sh_back;   /* (the shimmer: last sample's, an octave up) */
        push(&s_pre, v);
        if (s_pre_d) v = tap(&s_pre, s_pre_d);                /* the hall's pre-delay */
        v = allpass(&s_rin[0], v, s_rdiff1);
        v = allpass(&s_rin[1], v, s_rdiff1);
        v = allpass(&s_rin[2], v, s_rdiff2);
        v = allpass(&s_rin[3], v, s_rdiff2);
        const float dec = s_rdecay;
        float a = v + dec * tap(&s_rd2, s_z_rd2);             /* left half, fed by the right */
        float b = v + dec * tap(&s_ld2, s_z_ld2);             /* right half, fed by the left */
        a = allpass_mod(&s_lap1, a, -0.7f, s_lap1_d * s_rsize + exc * m);
        b = allpass_mod(&s_rap1, b, -0.7f, s_rap1_d * s_rsize - exc * m);
        push(&s_ld1, a);
        push(&s_rd1, b);
        a = lp1(&s_rdl, tap(&s_ld1, s_z_ld1), s_rdampa) * dec;
        b = lp1(&s_rdr, tap(&s_rd1, s_z_rd1), s_rdampa) * dec;
        a = allpass_d(&s_lap2, a, 0.5f, s_z_lap2);
        b = allpass_d(&s_rap2, b, 0.5f, s_z_rap2);
        push(&s_ld2, a);
        push(&s_rd2, b);
        float ol = tap(&s_rd1, s_ztl[0]) + tap(&s_rd1, s_ztl[1]) - tap(&s_rap2, s_ztl[2]) + tap(&s_rd2, s_ztl[3])
                 - tap(&s_ld1, s_ztl[4]) - tap(&s_lap2, s_ztl[5]) - tap(&s_ld2, s_ztl[6]);
        float orr = tap(&s_ld1, s_ztr[0]) + tap(&s_ld1, s_ztr[1]) - tap(&s_lap2, s_ztr[2]) + tap(&s_ld2, s_ztr[3])
                  - tap(&s_rd1, s_ztr[4]) - tap(&s_rap2, s_ztr[5]) - tap(&s_rd2, s_ztr[6]);
        if (s_sh_fb > 0.0f) {                                  /* the shimmer: two heads, each an octave up */
            push(&s_sh, 0.5f * (ol + orr));
            s_sh_ph += 1.0f / (float)SH_W;
            if (s_sh_ph >= 1.0f) s_sh_ph -= 1.0f;
            float p2 = s_sh_ph + 0.5f;
            if (p2 >= 1.0f) p2 -= 1.0f;
            const float w1 = 1.0f - fabsf(2.0f * s_sh_ph - 1.0f);    /* each head loudest half way, silent as it jumps */
            float y = w1 * tapf(&s_sh, 1.0f + (float)SH_W * (1.0f - s_sh_ph))
                    + (1.0f - w1) * tapf(&s_sh, 1.0f + (float)SH_W * (1.0f - p2));
            y -= lp1(&s_sh_hp, y, 0.02f);                      /* no rumble (below ~150 Hz) ... */
            y = lp1(&s_sh_lp, y, 0.45f);                       /* ... and not too glassy */
            s_sh_back = s_sh_fb * y / (1.0f + fabsf(y));       /* (gently limited: it can't run away) */
        } else s_sh_back = 0.0f;
        if (changing) { s_rout -= rdown; if (s_rout < 0.0f) s_rout = 0.0f; }
        else if (s_rout < 1.0f) { s_rout += rup; if (s_rout > 1.0f) s_rout = 1.0f; }
        L[i] = L[i] + 0.6f * s_rout * ol;
        R[i] = R[i] + 0.6f * s_rout * orr;
    }
    if (changing && s_rout <= 0.0f) {                         /* faded out: the new type */
        rev_type(s_rtype_want);
        s_sh_back = s_sh_hp = s_sh_lp = 0.0f;
    }
    /* keep the filters' states out of the denormal range in silence */
    if (fabsf(s_rdl) < 1e-20f) s_rdl = 0;
    if (fabsf(s_rdr) < 1e-20f) s_rdr = 0;
    if (fabsf(s_rbw) < 1e-20f) s_rbw = 0;
    if (fabsf(s_sh_hp) < 1e-20f) s_sh_hp = 0;
    if (fabsf(s_sh_lp) < 1e-20f) s_sh_lp = 0;
}
