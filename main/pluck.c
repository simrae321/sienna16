/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The string engine: see pluck.h. */
#include "pluck.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define PK_RAM EXT_RAM_BSS_ATTR                 /* the lines in PSRAM: 256 KB, read a sample at a time */
#else
#define PK_RAM
#endif

#define MASK (PK_LINE - 1)
#define PK_OUT_GAIN 0.12f                       /* to sit with the FM and analogue sounds (pluck_test) */
#define BOW_GAIN 10.0f

static float s_fs = 48000.0f;
static PK_RAM float s_lines[PK_VOICES][2][PK_LINE];
static PK_RAM float s_exc[PK_LINE], s_tmp[PK_LINE];   /* an excitation being made (the audio task's) */

/* ------------------------------------------------------------ the settings */
static const char *const s_names[PK_COUNT] = {
    "Excite", "Brightness", "Position", "Decay", "Damping", "Release", "Body", "Body size",
    "Courses", "Detune", "Bow attack", "Velocity", "Level",
};
static const char *const s_excites[PK_EXCITES] = { "Pluck", "Pick", "Hammer", "Bow" };
static const char *const s_courses[PK_COURSE_KINDS] = { "Single", "Double", "Octave" };

const char *pk_param_name(int p) { return p >= 0 && p < PK_COUNT ? s_names[p] : ""; }
int pk_excite_of(const uint8_t *r) { return r[PK_EXCITE] * PK_EXCITES / 128; }
int pk_courses_of(const uint8_t *r) { return r[PK_COURSES] * PK_COURSE_KINDS / 128; }

static inline float x01(const uint8_t *r, int p) { return (r[p] > 127 ? 127 : r[p]) / 127.0f; }
static float bright_hz(const uint8_t *r) { return 200.0f * exp2f(7.0f * x01(r, PK_BRIGHT)); }
static float beta_of(const uint8_t *r) { return 0.03f + 0.47f * x01(r, PK_POSITION); }
static float decay_s(const uint8_t *r) { return 0.2f * exp2f(7.0f * x01(r, PK_DECAY)); }
static float release_s(const uint8_t *r) { return 0.03f * exp2f(7.0f * x01(r, PK_RELEASE)); }
static float body_hz(const uint8_t *r) { return 90.0f * exp2f(2.5f * x01(r, PK_BODY_SIZE)); }
static float detune_c(const uint8_t *r) { return 20.0f * x01(r, PK_DETUNE); }
static float attack_s(const uint8_t *r) { return 0.005f * exp2f(9.0f * x01(r, PK_ATTACK)); }

static void time_text(float s, char *b, int cap)
{
    if (s < 1.0f) snprintf(b, (size_t)cap, "%d ms", (int)(s * 1000.0f + 0.5f));
    else snprintf(b, (size_t)cap, "%.1f s", (double)s);
}
void pk_param_text(int p, const uint8_t *r, char *b, int cap)
{
    switch (p) {
    case PK_EXCITE: snprintf(b, (size_t)cap, "%s", s_excites[pk_excite_of(r)]); break;
    case PK_COURSES: snprintf(b, (size_t)cap, "%s", s_courses[pk_courses_of(r)]); break;
    case PK_BRIGHT: {
        const float hz = bright_hz(r);
        if (hz < 1000.0f) snprintf(b, (size_t)cap, "%d Hz", (int)(hz + 0.5f));
        else snprintf(b, (size_t)cap, "%.1f kHz", (double)(hz / 1000.0f));
        break;
    }
    case PK_POSITION: snprintf(b, (size_t)cap, "%d %%", (int)(beta_of(r) * 100.0f + 0.5f)); break;
    case PK_DECAY: time_text(decay_s(r), b, cap); break;
    case PK_RELEASE: time_text(release_s(r), b, cap); break;
    case PK_ATTACK: time_text(attack_s(r), b, cap); break;
    case PK_BODY_SIZE: snprintf(b, (size_t)cap, "%d Hz", (int)(body_hz(r) + 0.5f)); break;
    case PK_DETUNE: snprintf(b, (size_t)cap, "%.1f cents", (double)detune_c(r)); break;
    default: snprintf(b, (size_t)cap, "%d", r[p]); break;
    }
}

/* ------------------------------------------------------------ a strings sound in FM_VOICE_SIZE bytes */
bool pk_patch_is(const uint8_t *p) { return p[PK_MARK_OFF] == 'P' && p[PK_MARK_OFF + 1] == 'K' && p[PK_MARK_OFF + 2] == 1; }

void pk_patch_make(uint8_t *p, size_t size, const uint8_t raw[PK_COUNT], const char *name)
{
    memset(p, 0, size);
    for (int i = 0; i < PK_COUNT; i++) p[i] = raw[i] > 127 ? 127 : raw[i];
    const size_t nl = name ? strlen(name) : 0;
    for (int i = 0; i < PK_NAME_LEN; i++) {                   /* padded with spaces, as an FM name */
        const char c = (size_t)i < nl ? name[i] : ' ';
        p[PK_NAME_OFF + i] = (uint8_t)(c >= 32 && c < 127 ? c : ' ');
    }
    for (int i = 0; i < 10; i++) p[145 + i] = p[PK_NAME_OFF + i];   /* (and where an FM sound's name is) */
    p[PK_MARK_OFF] = 'P';
    p[PK_MARK_OFF + 1] = 'K';
    p[PK_MARK_OFF + 2] = 1;
}

void pk_patch_name(const uint8_t *p, char *out, int cap)
{
    int n = 0;
    for (int i = 0; i < PK_NAME_LEN && n < cap - 1; i++) {
        const char c = (char)p[PK_NAME_OFF + i];
        out[n++] = c >= 32 && c < 127 ? c : ' ';
    }
    while (n > 0 && out[n - 1] == ' ') n--;
    if (cap > 0) out[n] = 0;
}

void pk_patch_describe(const uint8_t *p, char *out, int cap)
{
    const int c = pk_courses_of(p);
    snprintf(out, (size_t)cap, "Strings   %s   %s%s", s_excites[pk_excite_of(p)],
             c == PK_SINGLE ? "Single" : c == PK_DOUBLE ? "Double" : "Octave", p[PK_BODY] >= 16 ? "   Body" : "");
}

/* ------------------------------------------------------------ the built-in sounds */
#define EX_PLUCK 0
#define EX_PICK 40
#define EX_HAMMER 72
#define EX_BOW 104
#define C1 0
#define C2 64
#define CO 110
typedef struct { const char *name; uint8_t v[PK_COUNT]; } factory_t;
static const factory_t s_factory[] = {
    /*                   excite     brt  pos  dec  dmp  rel body size  crs  det  att  vel lvl */
    { "Nylon Guitar",  { EX_PICK,   58,  34,  72,  72,  45,  70,  38,  C1,   0,   0,  80,  93 } },
    { "Steel Guitar",  { EX_PICK,   92,  24,  86,  38,  45,  50,  50,  C1,   0,   0,  80,  90 } },
    { "12-String",     { EX_PICK,   90,  24,  86,  38,  45,  50,  50,  CO,  20,   0,  80,  84 } },
    { "Harp",          { EX_PICK,   52,  52,  96,  58,  75,  40,  28,  C1,   0,   0,  85,  85 } },
    { "Dream Harp",    { EX_PLUCK,  74,  42, 118,  42, 100,  20,  30,  C2,  60,   0,  70,  98 } },
    { "Koto",          { EX_PICK,  100,  14,  76,  30,  40,  30,  70,  C1,   0,   0,  80,  90 } },
    { "Banjo",         { EX_PICK,  114,  12,  52,  26,  30,  90, 105,  C1,   0,   0,  80,  98 } },
    { "Mandolin",      { EX_PICK,  104,  20,  62,  30,  35,  60,  80,  C2,  50,   0,  80,  73 } },
    { "Harpsichord",   { EX_PICK,  120,  10,  76,  20,  18,  40,  60,  CO,  10,   0,  20,  78 } },
    { "Clav String",   { EX_PICK,  110,   8,  46,  30,  10,   0,  64,  C1,   0,   0,  90, 122 } },
    { "Dulcimer",      { EX_HAMMER,100,  20,  96,  26,  70,  50,  60,  C2,  40,   0,  80,  87 } },
    { "Music Box",     { EX_HAMMER, 84,  10,  82,   6,  50,   0,  64,  C1,   0,   0,  70, 100 } },
    { "Bell String",   { EX_HAMMER,127,   5, 112,   0,  90,   0,  64,  CO,  30,   0,  70, 105 } },
    { "Soft Mallet",   { EX_HAMMER, 40,  50,  52,  95,  40,  60,  20,  C1,   0,   0,  80, 100 } },
    { "Upright Bass",  { EX_PLUCK,  36,  40,  72,  90,  30,  80,   8,  C1,   0,   0,  80, 102 } },
    { "Picked Bass",   { EX_PICK,   70,  15,  72,  62,  25,  20,  18,  C1,   0,   0,  80,  97 } },
    { "Pizzicato",     { EX_PLUCK,  50,  45,  36,  80,  20,  85,  45,  C1,   0,   0,  85, 127 } },
    { "Synth Pluck",   { EX_PLUCK,  86,  30,  42,  50,  30,   0,  64,  C2,  80,   0,  80, 127 } },
    { "Viola Bow",     { EX_BOW,    70,  20,  62,  50,  55,  70,  40,  C2,  40,  60,  60, 101 } },
    { "Cello Bow",     { EX_BOW,    50,  15,  52,  60,  50,  85,  14,  C1,   0,  50,  60,  88 } },
    { "Glass Bow",     { EX_BOW,   100,  30,  92,  10,  70,   0,  64,  C1,   0,  40,  50, 127 } },
};
#define NFACTORY (int)(sizeof(s_factory) / sizeof(s_factory[0]))

int pk_factory_count(void) { return NFACTORY; }
void pk_factory_get(int i, uint8_t *patch, size_t size)
{
    if (i < 0 || i >= NFACTORY) i = 0;
    pk_patch_make(patch, size, s_factory[i].v, s_factory[i].name);
}

static const uint8_t s_init[PK_COUNT] = { EX_PICK, 64, 30, 70, 50, 45, 40, 40, C1, 0, 0, 80, 100 };
void pk_init_sound(uint8_t *patch, size_t size) { pk_patch_make(patch, size, s_init, "Init"); }

/* ------------------------------------------------------------ the user's file */
static const char *const s_key[PK_COUNT] = {
    "excite", "brightness", "position", "decay", "damping", "release", "body", "body_size",
    "courses", "detune", "bow_attack", "velocity", "level",
};

static char *trim(char *t)
{
    while (*t && isspace((unsigned char)*t)) t++;
    char *e = t + strlen(t);
    while (e > t && isspace((unsigned char)e[-1])) *--e = 0;
    return t;
}

bool pk_file_is(FILE *f)
{
    char line[64];
    rewind(f);
    return fgets(line, sizeof line, f) && !strncmp(line, PK_FILE_HEADER, strlen(PK_FILE_HEADER));
}

int pk_file_read(FILE *f, int skip, int max, uint8_t (*out)[161], int *got)
{
    *got = 0;
    if (!pk_file_is(f)) return 0;
    uint8_t v[PK_COUNT];
    char name[PK_NAME_LEN + 1] = "";
    int n = 0;
    bool in = false;
    char line[128];
    for (;;) {
        const bool more = fgets(line, sizeof line, f) != NULL;
        char *l = more ? trim(line) : NULL;
        if (!more || *l == '[') {                       /* a sound ends (and perhaps another starts) */
            if (in) {
                if (n - 1 >= skip && *got < max) pk_patch_make(out[(*got)++], 161, v, name);
            }
            if (!more) break;
            int slot;
            in = sscanf(l, "[sound %d]", &slot) == 1;
            if (in) {
                n++;
                memcpy(v, s_init, sizeof(v));
                snprintf(name, sizeof(name), "Init");
            }
            continue;
        }
        if (!in || !*l || *l == '#') continue;
        char *eq = strchr(l, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = trim(l), *val = trim(eq + 1);
        if (!strcmp(k, "name")) { snprintf(name, sizeof(name), "%s", val); continue; }
        for (int p = 0; p < PK_COUNT; p++)
            if (!strcmp(k, s_key[p])) {
                const long x = strtol(val, NULL, 10);
                v[p] = (uint8_t)(x < 0 ? 0 : x > 127 ? 127 : x);
            }
    }
    return n;
}

bool pk_file_write(FILE *f, const uint8_t (*patches)[161], int n)
{
    bool ok = fprintf(f, "%s\n# A section a sound; every setting 0-127. Made by Sienna 16's strings editor.\n", PK_FILE_HEADER) > 0;
    for (int i = 0; i < n && ok; i++) {
        char nm[PK_NAME_LEN + 1];
        pk_patch_name(patches[i], nm, sizeof(nm));
        ok = fprintf(f, "\n[sound %d]\nname = %s\n", i + 1, nm) > 0;
        for (int p = 0; p < PK_COUNT && ok; p++) ok = fprintf(f, "%s = %d\n", s_key[p], patches[i][p]) > 0;
    }
    return ok;
}

/* ------------------------------------------------------------ a sound, ready to play */
void pk_init(float fs) { s_fs = fs; }

static void bandpass(float *c, float hz, float q)        /* b0, b1, b2, a1, a2 (a constant 0 dB peak) */
{
    const float w = 6.2831853f * hz / s_fs, al = sinf(w) / (2.0f * q), a0 = 1.0f + al;
    c[0] = al / a0;
    c[1] = 0.0f;
    c[2] = -al / a0;
    c[3] = -2.0f * cosf(w) / a0;
    c[4] = (1.0f - al) / a0;
}

void pk_prepare(pk_sound_t *s, const uint8_t *r, const an_macros_t *m)
{
    memset(s, 0, sizeof(*s));
    s->raw = r;
    s->excite = pk_excite_of(r);
    s->courses = pk_courses_of(r);
    s->bright_hz = bright_hz(r) * exp2f(m->bright_oct);
    s->beta = beta_of(r);
    s->t60 = decay_s(r) * m->decay_mul;
    const float d = (0.01f + 0.47f * x01(r, PK_DAMP)) * exp2f(-0.5f * m->bright_oct);
    s->damp = d < 0.003f ? 0.003f : d > 0.49f ? 0.49f : d;
    s->t60_rel = release_s(r) * m->release_mul;
    s->body = x01(r, PK_BODY);
    const float bh = body_hz(r);
    bandpass(s->b1, bh, 2.5f);
    bandpass(s->b2, bh * 2.2f, 3.0f);
    const float cents = detune_c(r) + m->detune_cents;
    s->detune_ratio = exp2f(cents / 2400.0f);               /* half each way */
    s->second_ratio = s->courses == PK_OCTAVE ? 2.0f * s->detune_ratio : s->detune_ratio;
    s->second_gain = s->courses == PK_OCTAVE ? 0.5f : 0.85f;
    s->attack_inc = 1.0f / fmaxf(attack_s(r) * m->attack_mul * s_fs, 1.0f);
    const float vs = x01(r, PK_VELOCITY) * m->velocity_mul;
    s->vel_s = vs < 0.0f ? 0.0f : vs > 1.0f ? 1.0f : vs;
    const float lv = (float)r[PK_LEVEL] / 100.0f;
    s->gain = PK_OUT_GAIN * lv * lv;
}

void pk_part_reset(pk_part_t *p) { memset(p, 0, sizeof(*p)); }

void pk_part_block(pk_part_t *p, float vib_semis, float vib_speed, pk_ctrl_t *out)
{
    p->vib_ph += 6.2831853f * 5.0f * vib_speed * PK_BLOCK / s_fs;
    if (p->vib_ph > 6.2831853f) p->vib_ph -= 6.2831853f;
    const float depth = vib_semis + 0.4f * p->wheel;
    out->ratio = exp2f((2.0f * p->bend + depth * sinf(p->vib_ph)) / 12.0f);
}

/* ------------------------------------------------------------ the voices */
static inline float noise(uint32_t *z)
{
    uint32_t x = *z;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *z = x;
    return (float)(int32_t)x * (1.0f / 2147483648.0f);
}

void pk_voice_init(pk_voice_t *v, int index)
{
    memset(v, 0, sizeof(*v));
    const int i = ((index % PK_VOICES) + PK_VOICES) % PK_VOICES;
    v->st[0].line = s_lines[i][0];
    v->st[1].line = s_lines[i][1];
    v->nz = 0x9E3779B9u * (uint32_t)(index + 1) | 1u;
}
bool pk_voice_active(const pk_voice_t *v) { return v->on; }
void pk_voice_release(pk_voice_t *v) { v->gate = false; }
void pk_voice_stop(pk_voice_t *v) { v->on = false; v->gate = false; }

static float note_hz(int note) { return 440.0f * exp2f(((float)note - 69.0f) / 12.0f); }

/* the excitation for one string of period P samples, into s_exc (one period, pn samples); its RMS 1 */
static int make_excitation(pk_voice_t *v, const pk_sound_t *s, float P, float hz)
{
    int pn = (int)lrintf(P);
    if (pn < 2) pn = 2;
    if (pn > PK_LINE - 16) pn = PK_LINE - 16;
    int m = (int)lrintf(s->beta * (float)pn);
    if (m < 1) m = 1;
    if (m > pn - 1) m = pn - 1;
    const float c = 1.0f - expf(-6.2831853f * hz / s_fs);    /* the softening low-pass */
    float *e = s_exc;
    switch (s->excite) {
    case PK_PICK:                                           /* pulled into a triangle, a little rough */
        for (int k = 0; k < pn; k++) e[k] = (k < m ? (float)k / (float)m : (float)(pn - k) / (float)(pn - m)) + 0.1f * noise(&v->nz);
        break;
    case PK_HAMMER: {                                       /* a bump, narrower when brighter */
        float wd = 3.0f * s_fs / hz;
        if (wd < 2.0f) wd = 2.0f;
        if (wd > 0.5f * (float)pn) wd = 0.5f * (float)pn;
        for (int k = 0; k < pn; k++) {
            const float x = ((float)k - (float)m + 0.5f * wd) / wd;
            e[k] = x > 0.0f && x < 1.0f ? sinf(3.1415927f * x) : 0.0f;
        }
        break;
    }
    default:                                                /* Pluck (and Bow's first touch): noise */
        for (int k = 0; k < pn; k++) e[k] = noise(&v->nz);
        break;
    }
    if (s->excite != PK_HAMMER) {                           /* softened, round the period twice (no start-up step) */
        float y = 0.0f;
        for (int t = 0; t < 2; t++)
            for (int k = 0; k < pn; k++) { y += c * (e[k] - y); if (t) e[k] = y; }
    }
    if (s->excite == PK_PLUCK || s->excite == PK_HAMMER || s->excite == PK_BOW) {   /* where it's played: a comb */
        float *o = s_tmp;                                   /* (round the period: from a copy) */
        memcpy(o, e, (size_t)pn * sizeof(float));
        for (int k = 0; k < pn; k++) e[k] = o[k] - o[k >= m ? k - m : k - m + pn];
    }
    float mean = 0.0f, sq = 0.0f, pk = 0.0f;
    for (int k = 0; k < pn; k++) mean += e[k];
    mean /= (float)pn;
    for (int k = 0; k < pn; k++) { e[k] -= mean; sq += e[k] * e[k]; if (fabsf(e[k]) > pk) pk = fabsf(e[k]); }
    const float r = sqrtf(sq / (float)pn), lvl = fmaxf(r, pk / 3.0f);   /* (a narrow bump: by its peak) */
    const float g = lvl > 1e-6f ? 1.0f / lvl : 0.0f;
    for (int k = 0; k < pn; k++) e[k] *= g;
    return pn;
}

void pk_voice_start(pk_voice_t *v, const uint8_t *patch, const pk_sound_t *s, int note, int vel)
{
    const bool again = v->on && v->patch == patch && v->note == note;   /* the same string again: it rings on */
    v->patch = patch;
    v->s = s;
    v->note = (uint8_t)note;
    v->gate = true;
    v->on = true;
    v->quiet = 0;
    v->strings = s->courses == PK_SINGLE ? 1 : 2;
    const float v01 = (float)(vel < 1 ? 1 : vel > 127 ? 127 : vel) / 127.0f;
    v->vel_gain = (1.0f - s->vel_s) + s->vel_s * powf(v01, 1.6f);
    float hz = s->bright_hz * exp2f(s->vel_s * (v01 - 0.8f) * 2.5f);
    hz = hz < 50.0f ? 50.0f : hz > 20000.0f ? 20000.0f : hz;
    if (!again) {
        v->bow = 0.0f;
        v->bow_lp = 0.0f;
        memset(v->bz, 0, sizeof(v->bz));
    }
    const float f0 = note_hz(note);
    for (int i = 0; i < v->strings; i++) {
        pk_string_t *st = &v->st[i];
        const float f = i == 0 ? (s->courses == PK_DOUBLE ? f0 / s->detune_ratio : f0) : f0 * s->second_ratio;
        const float P = s_fs / f;
        int n = (int)ceilf(P) + 4;
        if (n > PK_LINE - 8) n = PK_LINE - 8;
        if (again) {                                        /* a touch on the string first: it rings half as loud */
            for (int k = 1; k <= n; k++) st->line[(st->w - (uint32_t)k) & MASK] *= 0.5f;
        } else {                                            /* fresh: what it may read cleared (bends down included) */
            int z = (int)(1.35f * (float)n) + 8;
            if (z > PK_LINE) z = PK_LINE;
            for (int k = 1; k <= z; k++) st->line[(st->w - (uint32_t)k) & MASK] = 0.0f;
            st->prev = 0.0f;
        }
        if (s->excite == PK_BOW && !again) continue;        /* the bow starts it from silence */
        const int pn = make_excitation(v, s, P, hz);
        const float g = 0.6f * v->vel_gain * (i == 0 ? 1.0f : s->second_gain) * (s->excite == PK_BOW ? 0.3f : 1.0f);
        for (int k = 0; k < n; k++) st->line[(st->w - (uint32_t)n + (uint32_t)k) & MASK] += g * s_exc[k % pn];
    }
}

bool pk_voice_render(pk_voice_t *v, const pk_ctrl_t *c, float *out)
{
    if (!v->on) return false;
    const pk_sound_t *s = v->s;
    const float key = exp2f(-((float)v->note - 60.0f) / 24.0f);   /* higher strings ring shorter */
    float t60 = s->t60 * key;
    if (!v->gate && s->t60_rel < t60) t60 = s->t60_rel;
    float *buf = out;                                       /* (the strings into out, then the body in place:
                                                               no block on the audio task's small stack) */
    memset(buf, 0, PK_BLOCK * sizeof(float));
    const bool bow = s->excite == PK_BOW;
    float bc = 0.0f, bnorm = 0.0f;
    if (bow) {
        float hz = s->bright_hz;
        hz = hz < 50.0f ? 50.0f : hz > 20000.0f ? 20000.0f : hz;
        bc = 1.0f - expf(-6.2831853f * hz / s_fs);
        bnorm = sqrtf((2.0f - bc) / bc);                    /* (the low-passed noise back to the noise's level) */
    }
    const float f0 = note_hz(v->note) * c->ratio;
    for (int i = 0; i < v->strings; i++) {
        pk_string_t *st = &v->st[i];
        const float f = i == 0 ? (s->courses == PK_DOUBLE ? f0 / s->detune_ratio : f0) : f0 * s->second_ratio;
        const float a = s->damp, w = 6.2831853f * f / s_fs;
        const float pd = atan2f(a * sinf(w), (1.0f - a) + a * cosf(w)) / w;   /* the low-pass's own delay */
        float D = s_fs / f - pd;
        D = D < 2.0f ? 2.0f : D > (float)(PK_LINE - 8) ? (float)(PK_LINE - 8) : D;
        const int n0 = (int)floorf(D) - 1;
        const float d = D - (float)n0;                      /* 1..2: the Lagrange taps' sweet spot */
        const float h0 = -(d - 1.0f) * (d - 2.0f) * (d - 3.0f) / 6.0f, h1 = d * (d - 2.0f) * (d - 3.0f) / 2.0f;
        const float h2 = -d * (d - 1.0f) * (d - 3.0f) / 2.0f, h3 = d * (d - 1.0f) * (d - 2.0f) / 6.0f;
        const float g = expf(-6.9078f / (t60 * f));         /* down 60 dB in t60, a pass at a time */
        const float bg = bow ? BOW_GAIN * (1.0f - g) * bnorm * v->vel_gain * (i == 0 ? 1.0f : s->second_gain) : 0.0f;
        float *L = st->line, prev = st->prev, bow_lp = v->bow_lp, bw = v->bow;
        uint32_t wp = st->w;
        for (int k = 0; k < PK_BLOCK; k++) {
            const uint32_t b = wp - (uint32_t)n0;
            const float x = h0 * L[b & MASK] + h1 * L[(b - 1) & MASK] + h2 * L[(b - 2) & MASK] + h3 * L[(b - 3) & MASK];
            float e = 0.0f;
            if (bow) {
                if (v->gate) { bw += s->attack_inc; if (bw > 1.0f) bw = 1.0f; }
                else { bw -= 1.0f / (0.03f * s_fs); if (bw < 0.0f) bw = 0.0f; }
                bow_lp += bc * (noise(&v->nz) - bow_lp);
                e = bg * bw * bow_lp;
            }
            L[wp & MASK] = g * ((1.0f - a) * x + a * prev) + e;
            prev = x;
            wp++;
            buf[k] += x;
        }
        st->prev = prev;
        st->w = wp;
        if (i == v->strings - 1) { v->bow = bw; v->bow_lp = bow_lp; }
    }
    /* the body, and out */
    const float *c1 = s->b1, *c2 = s->b2, body = 2.0f * s->body, gain = s->gain;
    float z0 = v->bz[0], z1 = v->bz[1], z2 = v->bz[2], z3 = v->bz[3], peak = 0.0f;
    for (int k = 0; k < PK_BLOCK; k++) {
        const float x = buf[k];
        const float y1 = c1[0] * x + z0;
        z0 = c1[1] * x - c1[3] * y1 + z1;
        z1 = c1[2] * x - c1[4] * y1;
        const float y2 = c2[0] * x + z2;
        z2 = c2[1] * x - c2[3] * y2 + z3;
        z3 = c2[2] * x - c2[4] * y2;
        const float y = gain * (x + body * (y1 + 0.6f * y2));
        out[k] = y;
        const float ay = fabsf(y);
        if (ay > peak) peak = ay;
    }
    v->bz[0] = z0; v->bz[1] = z1; v->bz[2] = z2; v->bz[3] = z3;
    /* silent for longer than its longest period: finished (a bow held keeps going; and a long string's
     * first time round can be silent for a while, before its bump comes by) */
    if (peak < 2e-5f && !(bow && v->gate)) {
        if (++v->quiet >= PK_LINE / PK_BLOCK) { v->on = false; return false; }
    } else v->quiet = 0;
    if (!(peak < 1e6f)) { v->on = false; return false; }    /* (never, but never a NaN in the mix) */
    return true;
}
