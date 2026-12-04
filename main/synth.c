/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The synth: see synth.h. */
#include "synth.h"
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "fm.h"
#include "fx.h"
#include "looper.h"
#include "steps.h"

#define QLEN 256                                        /* a power of two */

static midi_msg_t s_q[QLEN];
static volatile uint32_t s_qw, s_qr;

/* The patch: the screen puts a new one in s_req and raises s_req_ready; the audio task copies it
 * into whichever of its two slots isn't in use, so notes still sounding keep the old one. */
static uint8_t s_req[FM_VOICE_SIZE];
static volatile int s_req_ready;
static uint8_t s_slot[2][FM_VOICE_SIZE];
static int s_cur;

/* edits to the patch playing (the editor): offset << 8 | value, one task in, the audio task out */
#define EQLEN 256
static uint32_t s_eq[EQLEN];
static volatile uint32_t s_eqw, s_eqr;

typedef struct {
    fm_voice_t fm;
    bool sus;                                           /* the key is up, but the pedal holds it */
    uint32_t age;                                       /* when it started, or was let go */
} voice_t;

static voice_t s_v[SYNTH_VOICES];
static float s_bend = 1.0f;                             /* the pitch bend, as a ratio */
static bool s_pedal;
static volatile int s_master = 100;
static float s_gain, s_gain_to;                         /* the master volume, smoothed */
static uint32_t s_clock;
static volatile int s_active;
static float s_rate = 48000.0f;

/* ------------------------------------------------------------ the settings (step 5) */
typedef struct { const char *name; uint8_t cc, initial; } set_def_t;
/* The KeyLab: knobs 1-9 (CC 74 71 76 77 93 18 19 16 17) are the macros and the stereo width; faders 1-8
 * (CC 73 75 79 72 80 81 82 83) are the effects. (Fader 9 is the volume; in the editor, the faders and
 * knobs follow its page instead.) */
static const set_def_t s_def[SET_COUNT] = {
    [SET_BRIGHT]      = { "Brightness",    74, 64 },   /* knob 1 */
    [SET_ATTACK]      = { "Attack",        71, 64 },   /* knob 2 */
    [SET_RELEASE]     = { "Release",       76, 64 },   /* knob 3 */
    [SET_VIBRATO]     = { "Vibrato",       77,  0 },   /* knob 4 */
    [SET_VIB_SPEED]   = { "Vibrato speed", 93, 64 },   /* knob 5 */
    [SET_DECAY]       = { "Decay",         18, 64 },   /* knob 6 */
    [SET_DETUNE]      = { "Detune",        19,  0 },   /* knob 7 */
    [SET_VELOCITY]    = { "Velocity",      16, 64 },   /* knob 8 */
    [SET_WIDTH]       = { "Stereo width",  17, 51 },   /* knob 9; 40 %: a modest spread */
    [SET_CHORUS]      = { "Chorus",        73,  0 },   /* fader 1 */
    [SET_CHORUS_RATE] = { "Chorus rate",   75, 52 },   /* fader 2; 0.5 Hz */
    [SET_DLY_LEVEL]   = { "Delay level",   79,  0 },   /* fader 3 */
    [SET_DLY_TIME]    = { "Delay time",    72, 90 },   /* fader 4; 0.43 s */
    [SET_DLY_FB]      = { "Delay repeats", 80, 50 },   /* fader 5 */
    [SET_REV_LEVEL]   = { "Reverb level",  81,  0 },   /* fader 6 */
    [SET_REV_TIME]    = { "Reverb time",   82, 60 },   /* fader 7; 1.6 s */
    [SET_REV_TONE]    = { "Reverb tone",   83, 70 },   /* fader 8; 4.7 kHz */
    [SET_CLICK_GUARD] = { "Click guard",    0, 127 },  /* on */
};
static volatile uint8_t s_set[SET_COUNT];
static volatile unsigned s_set_changes;
static unsigned s_set_applied = ~0u;
static bool s_fx_started;
static float s_dsend, s_rsend, s_dsend_now, s_rsend_now;

/* The stereo spread: each note's gains to the left and right, by where its key is. Width 100 % puts
 * the ends of a 49-key keyboard (C2 and C6, two octaves either side of middle C) hard left and right;
 * notes beyond them stay there. Constant power, with the middle at 1 to each side, as the mono mix was. */
#define PAN_SPAN 24.0f
static float s_pan[128][2];
static int s_pan_width = -1;

static void set_pan(int width)
{
    if (width == s_pan_width) return;
    s_pan_width = width;
    const float w = width / 127.0f;
    for (int n = 0; n < 128; n++) {
        float p = (n - 60) / PAN_SPAN;
        p = (p < -1.0f ? -1.0f : p > 1.0f ? 1.0f : p) * w;          /* -1 left .. 1 right */
        const float a = (p + 1.0f) * 0.78539816f;                   /* 0 .. pi/2 */
        s_pan[n][0] = 1.41421356f * cosf(a);
        s_pan[n][1] = 1.41421356f * sinf(a);
    }
}

int synth_default(int id) { return id >= 0 && id < SET_COUNT ? s_def[id].initial : 0; }
const char *synth_set_name(int id) { return id >= 0 && id < SET_COUNT ? s_def[id].name : ""; }
int synth_set_cc(int id) { return id >= 0 && id < SET_COUNT ? s_def[id].cc : 0; }
int synth_get(int id) { return id >= 0 && id < SET_COUNT ? s_set[id] : 0; }
unsigned synth_settings_changed(void) { return s_set_changes; }

void synth_set(int id, int v)
{
    if (id < 0 || id >= SET_COUNT) return;
    v = v < 0 ? 0 : v > 127 ? 127 : v;
    if (s_set[id] == v) return;
    s_set[id] = (uint8_t)v;
    __atomic_add_fetch(&s_set_changes, 1, __ATOMIC_RELEASE);
}

static float x01(int id) { return s_set[id] / 127.0f; }
static float expo(int id, float lo, float hi) { return lo * powf(hi / lo, x01(id)); }
static float send_taper(int id) { float x = x01(id); return x * x; }
/* the macros: either side of 64 ("as the patch") */
static float bright_steps(void) { int v = s_set[SET_BRIGHT] - 64; return v < 0 ? v * 1024.0f / 64.0f : v * 512.0f / 63.0f; }
static int speed_q(int id) { int v = s_set[id] - 64; return v < 0 ? v * 24 / 64 : v * 12 / 63; }
static float vibrato_cents(void) { float x = x01(SET_VIBRATO); return 60.0f * x * x; }        /* 0 .. 60 cents */
static float vib_speed(void) { return exp2f((float)(s_set[SET_VIB_SPEED] - 64) / 32.0f); }    /* x0.25 .. x4 */
static float detune_cents(void) { return 12.0f * x01(SET_DETUNE); }                           /* 0 .. 12 cents */
static float velocity_mul(void) { return (float)s_set[SET_VELOCITY] / 64.0f; }                /* x0 .. x2 */

void synth_set_text(int id, char *b, int cap)
{
    switch (id) {
    case SET_BRIGHT: {
        float db = bright_steps() / 256.0f * 6.02f;
        if (s_set[id] == 64) snprintf(b, (size_t)cap, "as the patch");
        else snprintf(b, (size_t)cap, "%+.0f dB", (double)db);
        break;
    }
    case SET_ATTACK: case SET_RELEASE: {
        int q = speed_q(id);
        float f = powf(2.0f, (float)q / 4.0f);
        if (q == 0) snprintf(b, (size_t)cap, "as the patch");
        else if (q < 0) snprintf(b, (size_t)cap, "%.1fx slower", (double)(1.0f / f));
        else snprintf(b, (size_t)cap, "%.1fx faster", (double)f);
        break;
    }
    case SET_DECAY: {
        int q = speed_q(id);
        float f = powf(2.0f, (float)q / 4.0f);
        if (q == 0) snprintf(b, (size_t)cap, "as the patch");
        else if (q < 0) snprintf(b, (size_t)cap, "%.1fx longer", (double)(1.0f / f));
        else snprintf(b, (size_t)cap, "%.1fx shorter", (double)f);
        break;
    }
    case SET_VIBRATO:
        if (s_set[id] == 0) snprintf(b, (size_t)cap, "off");
        else snprintf(b, (size_t)cap, "%.0f cents", (double)vibrato_cents());
        break;
    case SET_VIB_SPEED:
        if (s_set[id] == 64) snprintf(b, (size_t)cap, "as the patch");
        else snprintf(b, (size_t)cap, "%.2fx", (double)vib_speed());
        break;
    case SET_DETUNE:
        if (s_set[id] == 0) snprintf(b, (size_t)cap, "off");
        else snprintf(b, (size_t)cap, "%.1f cents", (double)detune_cents());
        break;
    case SET_VELOCITY:
        if (s_set[id] == 64) snprintf(b, (size_t)cap, "as the patch");
        else if (s_set[id] == 0) snprintf(b, (size_t)cap, "none");
        else snprintf(b, (size_t)cap, "%.0f %%", (double)(100.0f * velocity_mul()));
        break;
    case SET_CHORUS_RATE: snprintf(b, (size_t)cap, "%.2f Hz", (double)expo(id, 0.1f, 5.0f)); break;
    case SET_DLY_TIME: snprintf(b, (size_t)cap, "%.0f ms", (double)(expo(id, 0.02f, FX_DELAY_MAX_S) * 1000.0f)); break;
    case SET_DLY_FB: snprintf(b, (size_t)cap, "%.0f %%", (double)(90.0f * x01(id))); break;
    case SET_REV_TIME: snprintf(b, (size_t)cap, "%.1f s", (double)expo(id, 0.3f, 10.0f)); break;
    case SET_REV_TONE: snprintf(b, (size_t)cap, "%.1f kHz", (double)(expo(id, 1200.0f, 12000.0f) / 1000.0f)); break;
    case SET_CLICK_GUARD: snprintf(b, (size_t)cap, "%s", s_set[id] ? "on" : "off"); break;
    default:
        if (s_set[id] == 0) snprintf(b, (size_t)cap, "off");
        else snprintf(b, (size_t)cap, "%.0f %%", (double)(100.0f * x01(id)));
        break;
    }
}

void synth_set_short(int id, char *b, int cap)
{
    switch (id) {
    case SET_BRIGHT:
        if (s_set[id] == 64) snprintf(b, (size_t)cap, "patch");
        else snprintf(b, (size_t)cap, "%+.0f dB", (double)(bright_steps() / 256.0f * 6.02f));
        break;
    case SET_ATTACK: case SET_RELEASE: {
        int q = speed_q(id);
        float f = powf(2.0f, (float)(q < 0 ? -q : q) / 4.0f);
        if (q == 0) snprintf(b, (size_t)cap, "patch");
        else snprintf(b, (size_t)cap, f < 9.95f ? "%.1fx %s" : "%.0fx %s", (double)f, q < 0 ? "slow" : "fast");
        break;
    }
    case SET_DECAY: {
        int q = speed_q(id);
        float f = powf(2.0f, (float)(q < 0 ? -q : q) / 4.0f);
        if (q == 0) snprintf(b, (size_t)cap, "patch");
        else snprintf(b, (size_t)cap, f < 9.95f ? "%.1fx %s" : "%.0fx %s", (double)f, q < 0 ? "long" : "short");
        break;
    }
    case SET_VIB_SPEED: case SET_VELOCITY:
        if (s_set[id] == 64) snprintf(b, (size_t)cap, "patch");
        else synth_set_text(id, b, cap);
        break;
    case SET_DETUNE:
        if (s_set[id] == 0) snprintf(b, (size_t)cap, "off");
        else snprintf(b, (size_t)cap, "%.1f ct", (double)detune_cents());
        break;
    default: synth_set_text(id, b, cap); break;
    }
}

/* in the audio task: the settings into the voices and the effects */
static void apply_settings(void)
{
    unsigned c = __atomic_load_n(&s_set_changes, __ATOMIC_ACQUIRE);
    if (c == s_set_applied) return;
    s_set_applied = c;
    fm_macros(bright_steps(), speed_q(SET_ATTACK), speed_q(SET_RELEASE));
    fm_play_macros(speed_q(SET_DECAY), vibrato_cents(), vib_speed(), detune_cents(), velocity_mul());
    fm_click_guard(s_set[SET_CLICK_GUARD] != 0);
    set_pan(s_set[SET_WIDTH]);
    s_dsend = send_taper(SET_DLY_LEVEL);
    s_rsend = send_taper(SET_REV_LEVEL);
    fx_params_t p = { x01(SET_CHORUS), expo(SET_CHORUS_RATE, 0.1f, 5.0f), expo(SET_DLY_TIME, 0.02f, FX_DELAY_MAX_S),
                      0.9f * x01(SET_DLY_FB), s_dsend, expo(SET_REV_TIME, 0.3f, 10.0f),
                      expo(SET_REV_TONE, 1200.0f, 12000.0f), s_rsend };
    fx_set(0, &p);
}

/* the limiter (see limit() below) */
#define LIM_CEILING 0.89f                               /* -1 dB */
#define LIM_MAX_BLOCK 256
static float s_lim_buf[2][LIM_MAX_BLOCK];               /* the block heard next: one block behind */
static float s_lim_need = 1.0f;                         /* the most gain that block can have */
static float s_lim_gain = 1.0f;                         /* the gain at the end of the last block heard */
static float s_lim_least = 1.0f;                        /* the lowest gain since the screen last asked */

static float master_gain(int v)
{
    float x = v / 127.0f;
    return x * x;                                       /* 127: 0 dB; 100: -4 dB; 64: -12 dB */
}

void synth_init(float fs)
{
    fm_init(fs);
    looper_init(fs);
    steps_init();
    s_rate = fs;
    memset(s_v, 0, sizeof(s_v));
    s_qw = s_qr = 0;
    fm_init_voice(s_slot[0]);
    fm_init_voice(s_slot[1]);
    s_cur = 0;
    s_req_ready = 0;
    s_eqw = s_eqr = 0;
    s_bend = 1.0f;
    s_pedal = false;
    s_gain = s_gain_to = master_gain(s_master);
    s_clock = 0;
    s_active = 0;
    if (!s_fx_started) { fx_init(fs); s_fx_started = true; }   /* once: its lines stay allocated */
    for (int i = 0; i < SET_COUNT; i++) s_set[i] = s_def[i].initial;
    s_set_changes++;
    s_set_applied = ~0u;
    apply_settings();
    s_dsend_now = s_dsend;
    s_rsend_now = s_rsend;
    memset(s_lim_buf, 0, sizeof(s_lim_buf));
    s_lim_need = s_lim_gain = s_lim_least = 1.0f;
}

void synth_midi(const midi_msg_t *m)
{
    uint32_t w = s_qw;
    if (w - __atomic_load_n(&s_qr, __ATOMIC_ACQUIRE) >= QLEN) return;   /* full: drop (can't happen in practice) */
    s_q[w & (QLEN - 1)] = *m;
    __atomic_store_n(&s_qw, w + 1, __ATOMIC_RELEASE);
}

bool synth_set_patch(const uint8_t *voice)
{
    if (__atomic_load_n(&s_req_ready, __ATOMIC_ACQUIRE)) return false;
    memcpy(s_req, voice, FM_VOICE_SIZE);
    __atomic_store_n(&s_req_ready, 1, __ATOMIC_RELEASE);
    return true;
}

bool synth_edit(int offset, int value)
{
    if (offset < 0 || offset >= FM_VOICE_SIZE) return false;
    uint32_t w = s_eqw;
    if (w - __atomic_load_n(&s_eqr, __ATOMIC_ACQUIRE) >= EQLEN) return false;
    s_eq[w & (EQLEN - 1)] = (uint32_t)offset << 8 | (uint8_t)value;
    __atomic_store_n(&s_eqw, w + 1, __ATOMIC_RELEASE);
    return true;
}

/* in the audio task: the edits into the patch playing, and the notes on it brought up to date */
static void take_edits(void)
{
    bool ops = false, lfo = false;
    while (s_eqr != __atomic_load_n(&s_eqw, __ATOMIC_ACQUIRE)) {
        uint32_t e = s_eq[s_eqr & (EQLEN - 1)];
        int off = (int)(e >> 8);
        s_slot[s_cur][off] = (uint8_t)(e & 0xFF);
        if (off < FM_PR1 || off == FM_TRNSP || (off >= FM_PR1 && off < FM_ALG)) ops = true;
        if (off >= FM_LFS && off <= FM_LFW) lfo = true;
        __atomic_store_n(&s_eqr, s_eqr + 1, __ATOMIC_RELEASE);
    }
    if (lfo) fm_lfo_patch(s_slot[s_cur]);
    if (ops)
        for (int i = 0; i < SYNTH_VOICES; i++)
            if (s_v[i].fm.active && s_v[i].fm.patch == s_slot[s_cur]) fm_voice_refresh(&s_v[i].fm);
}

void synth_set_master(int v) { s_master = v < 0 ? 0 : v > 127 ? 127 : v; }
int synth_master(void) { return s_master; }
int synth_active_voices(void) { return s_active; }

static void take_patch(void)
{
    int slot = s_cur ^ 1;
    for (int i = 0; i < SYNTH_VOICES; i++)              /* anything still on that slot's old patch stops */
        if (s_v[i].fm.active && s_v[i].fm.patch == s_slot[slot]) s_v[i].fm.active = false;
    memcpy(s_slot[slot], s_req, FM_VOICE_SIZE);
    s_cur = slot;
    fm_lfo_patch(s_slot[slot]);                         /* the LFO is the synth's: it follows the patch chosen */
    __atomic_store_n(&s_req_ready, 0, __ATOMIC_RELEASE);
}

static voice_t *pick_voice(int note)
{
    for (int i = 0; i < SYNTH_VOICES; i++)              /* the same note again, on the same sound: its own voice */
        if (s_v[i].fm.active && s_v[i].fm.note == note && s_v[i].fm.patch == s_slot[s_cur]) return &s_v[i];
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (!s_v[i].fm.active) return &s_v[i];
    voice_t *best = NULL;                               /* all busy: the one released longest ago ... */
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (!s_v[i].fm.held && !s_v[i].sus && (!best || s_clock - s_v[i].age > s_clock - best->age)) best = &s_v[i];
    if (best) return best;
    best = &s_v[0];                                     /* ... or the oldest */
    for (int i = 1; i < SYNTH_VOICES; i++)
        if (s_clock - s_v[i].age > s_clock - best->age) best = &s_v[i];
    return best;
}

static void note_on(int note, int vel)
{
    voice_t *v = pick_voice(note);
    if (v->fm.active && v->fm.patch != s_slot[s_cur]) v->fm.active = false;   /* taken from the old sound: start afresh */
    fm_voice_on(&v->fm, s_slot[s_cur], note, vel);
    fm_voice_pitch(&v->fm, s_bend);
    v->sus = false;
    v->age = s_clock;
}

static void release(voice_t *v)
{
    v->sus = false;
    v->age = s_clock;
    fm_voice_off(&v->fm);
}

static void note_off(int note)
{
    for (int i = 0; i < SYNTH_VOICES; i++) {
        voice_t *v = &s_v[i];
        if (!v->fm.active || !v->fm.held || v->sus || v->fm.note != note) continue;
        if (s_pedal) v->sus = true;                     /* the pedal keeps it held */
        else release(v);
    }
}

static void all_off(void)
{
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (s_v[i].fm.active && s_v[i].fm.held) release(&s_v[i]);
}

static volatile bool s_knobs_elsewhere;
void synth_knobs_elsewhere(bool yes) { s_knobs_elsewhere = yes; }
int synth_set_for_cc(int cc)
{
    for (int i = 0; cc && i < SET_COUNT; i++) if (s_def[i].cc == cc) return i;
    return -1;
}

static bool knob(int cc, int v)
{
    if (!cc || s_knobs_elsewhere) return false;
    for (int i = 0; i < SET_COUNT; i++)
        if (s_def[i].cc == cc) { synth_set(i, v); apply_settings(); return true; }   /* at once: for a note right after */
    return false;
}

static void handle(const midi_msg_t *m)
{
    switch (MIDI_TYPE(m)) {
    case MIDI_NOTE_ON:
        if (m->d2) { note_on(m->d1, m->d2); break; }
        __attribute__((fallthrough));                   /* velocity 0 is a note off */
    case MIDI_NOTE_OFF:
        note_off(m->d1);
        break;
    case MIDI_CC:
        if (m->d1 == 64) {
            s_pedal = m->d2 >= 64;
            if (!s_pedal)
                for (int i = 0; i < SYNTH_VOICES; i++)
                    if (s_v[i].sus) release(&s_v[i]);
        } else if (m->d1 == 1) fm_lfo_wheel(m->d2);     /* the mod wheel: vibrato */
        else if (knob(m->d1, m->d2)) break;             /* knobs 1-9: the macros and effects */
        else if (m->d1 == 7 || m->d1 == 85) synth_set_master(m->d2);
        else if (m->d1 == 120 || m->d1 == 123) all_off();
        break;
    case MIDI_BEND: {
        int b = ((m->d2 << 7) | m->d1) - 8192;
        s_bend = exp2f(2.0f * b / 8192.0f / 12.0f);
        for (int i = 0; i < SYNTH_VOICES; i++) fm_voice_pitch(&s_v[i].fm, s_bend);
        break;
    }
    default:
        break;
    }
}

/* The limiter. Sixteen voices of a patch with several loud carriers can add up to several times
 * full scale, so the mix goes through a limiter that looks one block (1.3 ms) ahead: the gain is
 * brought down smoothly before a loud block is heard, so no sample goes over the ceiling and the
 * waveform is never bent, then it comes back up over about 150 ms. Anything below the ceiling
 * passes untouched. */

static void limit(float *x, float *y, int n)
{
    float pk = 0.0f;                                    /* the block just made: how loud, either side? */
    for (int i = 0; i < n; i++) {
        float a = fabsf(x[i]), b = fabsf(y[i]);
        if (a > pk) pk = a;
        if (b > pk) pk = b;
    }
    const float need_next = pk > LIM_CEILING ? LIM_CEILING / pk : 1.0f;
    /* the block to be heard now is the one made last time */
    float end = s_lim_gain + (1.0f - s_lim_gain) * (1.0f - expf(-(float)n / (0.15f * s_rate)));
    if (end > s_lim_need) end = s_lim_need;             /* never more than this block allows ... */
    if (end > need_next) end = need_next;               /* ... and already down for the next one */
    const float g0 = s_lim_gain, dg = (end - g0) / (float)n;
    for (int i = 0; i < n; i++) {                       /* both sides by the same gain: the image stays put */
        const float g = g0 + dg * (float)(i + 1);
        const float l = s_lim_buf[0][i] * g, r = s_lim_buf[1][i] * g;
        s_lim_buf[0][i] = x[i];
        s_lim_buf[1][i] = y[i];
        x[i] = l;
        y[i] = r;
    }
    s_lim_gain = end;
    s_lim_need = need_next;
    if (end < s_lim_least) s_lim_least = end;
}

float synth_limiting(void)
{
    float g = s_lim_least;
    s_lim_least = s_lim_gain;
    return g;
}

void synth_render(float *L, float *R, int n)
{
    if (__atomic_load_n(&s_req_ready, __ATOMIC_ACQUIRE)) take_patch();
    take_edits();
    apply_settings();                                   /* before the notes: they start with the settings as they are now */
    while (s_qr != __atomic_load_n(&s_qw, __ATOMIC_ACQUIRE)) {
        const midi_msg_t *m = &s_q[s_qr & (QLEN - 1)];
        if (m->cable == 0 && !steps_input(m)) {         /* not the KeyLab's DAW port, nor a key transposing the steps */
            looper_input(m);                            /* (recorded, if the loop is recording) */
            handle(m);
        }
        __atomic_store_n(&s_qr, s_qr + 1, __ATOMIC_RELEASE);
    }
    looper_block(n, handle);                            /* the loop: what's due in this block */
    {
        double from, to;                                /* the step sequencer, on the loop's clock */
        const bool running = looper_transport(&from, &to);
        steps_block(from, to, running, handle);
    }
    s_gain_to = master_gain(s_master);
    int active = 0;
    static float mono[FM_BLOCK], left[FM_BLOCK], right[FM_BLOCK], ds[FM_BLOCK], rs[FM_BLOCK];   /* (static: the audio task's stack is small) */
    for (int k = 0; k + FM_BLOCK <= n; k += FM_BLOCK) {
        memset(mono, 0, sizeof(mono));
        memset(left, 0, sizeof(left));
        memset(right, 0, sizeof(right));
        fm_lfo_block();
        for (int i = 0; i < SYNTH_VOICES; i++) {     /* each voice placed by its key (the stereo spread) */
            if (!s_v[i].fm.active) continue;
            const float *g = s_pan[s_v[i].fm.note & 127];
            fm_voice_render_pan(&s_v[i].fm, mono, left, right, g[0], g[1]);
        }
        /* the volume, then what goes to the delay and the reverb (their sends glide across the block) */
        const float d0 = s_dsend_now, dd = (s_dsend - d0) / FM_BLOCK, r0 = s_rsend_now, dr = (s_rsend - r0) / FM_BLOCK;
        s_dsend_now = s_dsend;
        s_rsend_now = s_rsend;
        for (int i = 0; i < FM_BLOCK; i++) {
            s_gain += (s_gain_to - s_gain) * 0.002f;    /* about 10 ms */
            mono[i] *= s_gain;
            left[i] *= s_gain;
            right[i] *= s_gain;
            ds[i] = mono[i] * (d0 + dd * (float)i);     /* (the delay and reverb take the sound unpanned) */
            rs[i] = mono[i] * (r0 + dr * (float)i);
        }
        const fx_in_t in = { mono, left, right, ds, rs };
        fx_process(&in, 1, L + k, R + k, FM_BLOCK);     /* chorus, delay, reverb: stereo out */
    }
    for (int i = 0; i < SYNTH_VOICES; i++) active += s_v[i].fm.active;
    limit(L, R, n > LIM_MAX_BLOCK ? LIM_MAX_BLOCK : n);
    looper_click(L, R, n);                              /* the metronome, after the limiter: it never ducks the music */
    s_active = active;
    s_clock += (uint32_t)n;
}
