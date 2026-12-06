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
#include "filter.h"
#include "mixfx.h"
#include "analog.h"
#include "pluck.h"
#include "chordmem.h"
#include "arp.h"
#include "drums.h"
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#endif

#define QLEN 256                                        /* a power of two */

static midi_msg_t s_q[QLEN];
static volatile uint32_t s_qw, s_qr;

/* The parts (Keys, Loop, Steps), each with its own sound. A part's patch: the screen puts a new one
 * in req and raises req_ready; the audio task copies it into whichever of the part's two slots isn't
 * in use, so notes still sounding keep the old one. Each part has its own LFO, pedal and bend. */
typedef struct {
    uint8_t req[FM_VOICE_SIZE];
    volatile int req_ready;
    uint8_t slot[2][FM_VOICE_SIZE];
    int cur;
    fm_lfo_t lfo;
    float bend;                                         /* the pitch bend, as a ratio */
    bool pedal;
    an_part_t ap;                                       /* the part's playing of an analogue sound (analog.h) */
    pk_part_t kp;                                       /* ... and of a strings sound (pluck.h) */
} part_t;
static part_t s_part[SYNTH_PARTS];
static int s_sel;                                       /* the part synth_set_patch and synth_edit change (the screen's) */
static int s_live = SYNTH_KEYS;                         /* the part the keyboard plays now (the audio task's) */
static uint8_t s_key_part[128];                         /* the part each key held went to, for its note off */
#define SLOT(pt) (s_part[pt].slot[s_part[pt].cur])
/* An analogue sound in a slot, worked out and ready to play. In PSRAM: only read while the voices
 * render (a block at a time), and the internal RAM is scarce. */
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define AN_RAM EXT_RAM_BSS_ATTR
#else
#define AN_RAM
#endif
static AN_RAM an_sound_t s_ans[SYNTH_PARTS][2];
#define ANALOGUE(pt) an_patch_is(SLOT(pt))                /* the part's sound now is analogue */
#define AN_SOUND(pt) (&s_ans[pt][s_part[pt].cur])
static AN_RAM pk_sound_t s_pks[SYNTH_PARTS][2];         /* a strings sound in a slot, likewise */
#define STRINGS(pt) pk_patch_is(SLOT(pt))
#define PK_SOUND(pt) (&s_pks[pt][s_part[pt].cur])
_Static_assert(PK_VOICES >= SYNTH_VOICES, "each voice its own strings");

/* edits to a part's patch (the editor): part << 24 | offset << 8 | value, one task in, the audio task out */
#define EQLEN 256
static uint32_t s_eq[EQLEN];
static volatile uint32_t s_eqw, s_eqr;

/* A voice plays any kind of sound: FM (fm), analogue (a, when an is set) or strings (k, when pk is). */
typedef struct {
    fm_voice_t fm;
    an_voice_t a;
    pk_voice_t k;
    bool an, pk;
    filt_voice_t filt;                                  /* its filter (filter.h), with its part's settings */
    int part;
    bool sus;                                           /* the key is up, but the pedal holds it */
    uint32_t age;                                       /* when it started, or was let go */
} voice_t;
static inline bool v_active(const voice_t *v) { return v->pk ? pk_voice_active(&v->k) : v->an ? an_voice_active(&v->a) : v->fm.active; }
static inline int v_note(const voice_t *v) { return v->pk ? v->k.note : v->an ? v->a.note : v->fm.note; }
static inline bool v_held(const voice_t *v) { return v->pk ? v->k.gate : v->an ? v->a.gate : v->fm.held; }
static inline const uint8_t *v_patch(const voice_t *v) { return v->pk ? v->k.patch : v->an ? v->a.patch : v->fm.patch; }
static inline void v_stop(voice_t *v) { v->fm.active = false; an_voice_stop(&v->a); pk_voice_stop(&v->k); }

/* each part's filter settings (filter.h): written by the screen, read a block at a time */
static uint8_t s_filt[SYNTH_PARTS][FP_COUNT];
static volatile unsigned s_filt_changes;
void synth_filter_set(int part, int p, int v)
{
    if (part < 0 || part >= SYNTH_PARTS || p < 0 || p >= FP_COUNT) return;
    const int max = p == FP_TYPE ? FILT_TYPES - 1 : 127;
    v = v < 0 ? 0 : v > max ? max : v;
    if (s_filt[part][p] == v) return;
    s_filt[part][p] = (uint8_t)v;
    s_filt_changes++;
}
int synth_filter_get(int part, int p)
{
    return part >= 0 && part < SYNTH_PARTS && p >= 0 && p < FP_COUNT ? s_filt[part][p] : 0;
}
unsigned synth_filter_changes(void) { return s_filt_changes; }

static voice_t s_v[SYNTH_VOICES];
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
    [SET_LVL_KEYS]    = { "Keys level",     0, 100 },  /* 0 dB */
    [SET_LVL_LOOP]    = { "Loop level",     0, 100 },
    [SET_LVL_STEPS]   = { "Steps level",    0, 100 },
    [SET_REV_TYPE]    = { "Reverb type",    0, FX_PLATE },
    [SET_DLY_SYNC]    = { "Delay sync",     0, 0 },     /* off */
    [SET_COL_TYPE]    = { "Colour",         0, COL_OFF },
    [SET_COL_AMOUNT]  = { "Amount",         0, 40 },
    [SET_COL_TONE]    = { "Tone",           0, 90 },
    [SET_MOT_TYPE]    = { "Motion",         0, MOT_OFF },
    [SET_MOT_RATE]    = { "Rate",           0, 50 },
    [SET_MOT_DEPTH]   = { "Depth",          0, 80 },
    [SET_ROT_FAST]    = { "Rotary speed",   0, 0 },     /* slow */
    [SET_ARP_MODE]    = { "Arpeggio",       0, ARP_OFF },
    [SET_ARP_DIV]     = { "Note value",     0, ARP_DIV_16 },
    [SET_ARP_OCT]     = { "Octaves",        0, 1 },
    [SET_ARP_GATE]    = { "Note length",    0, 50 },
    [SET_ARP_LATCH]   = { "Latch",          0, 0 },
    [SET_LVL_DRUMS]   = { "Drums level",    0, 100 },   /* 0 dB */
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
/* The delay synced to the loop's tempo: the Time setting chooses a note, from a sixteenth to a half */
static const struct { float beats; const char *name; } SYNC_NOTE[] = {
    { 0.25f, "1/16" }, { 1.0f / 3.0f, "1/8 triplet" }, { 0.375f, "1/16 dotted" }, { 0.5f, "1/8" },
    { 2.0f / 3.0f, "1/4 triplet" }, { 0.75f, "1/8 dotted" }, { 1.0f, "1/4" }, { 4.0f / 3.0f, "1/2 triplet" },
    { 1.5f, "1/4 dotted" }, { 2.0f, "1/2" },
};
#define SYNC_NOTES ((int)(sizeof(SYNC_NOTE) / sizeof(SYNC_NOTE[0])))
static int sync_note(void) { int k = s_set[SET_DLY_TIME] * SYNC_NOTES / 128; return k < SYNC_NOTES ? k : SYNC_NOTES - 1; }
static float delay_time(void)
{
    if (!s_set[SET_DLY_SYNC]) return expo(SET_DLY_TIME, 0.02f, FX_DELAY_MAX_S);
    float t = SYNC_NOTE[sync_note()].beats * 60.0f / looper_tempo();
    return t > FX_DELAY_MAX_S ? FX_DELAY_MAX_S : t;
}
static float s_delay_tempo;                             /* the tempo the delay was last set for (synced) */
static fx_params_t s_fxp;                               /* the effects' settings, as last given */
static float part_gain(int id) { float x = s_set[id] / 100.0f; return x * x; }                  /* 100: x1; 127: +4 dB; 50: -12 dB */
static float s_pg[SYNTH_PARTS], s_pg_now[SYNTH_PARTS];  /* the parts' gains: wanted, and at the end of the last block */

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
    case SET_DLY_TIME:
        if (s_set[SET_DLY_SYNC]) snprintf(b, (size_t)cap, "%s  %.0f ms", SYNC_NOTE[sync_note()].name, (double)(delay_time() * 1000.0f));
        else snprintf(b, (size_t)cap, "%.0f ms", (double)(delay_time() * 1000.0f));
        break;
    case SET_REV_TYPE: {
        static const char *const t[FX_REV_TYPES] = { "Room", "Plate", "Hall", "Shimmer" };
        snprintf(b, (size_t)cap, "%s", t[s_set[id] < FX_REV_TYPES ? s_set[id] : FX_PLATE]);
        break;
    }
    case SET_DLY_SYNC: snprintf(b, (size_t)cap, "%s", s_set[id] ? "on" : "off"); break;
    case SET_COL_TYPE: {
        static const char *const t[COL_TYPES] = { "Off", "Drive", "Lo-fi" };
        snprintf(b, (size_t)cap, "%s", t[s_set[id] < COL_TYPES ? s_set[id] : 0]);
        break;
    }
    case SET_MOT_TYPE: {
        static const char *const t[MOT_TYPES] = { "Off", "Ensemble", "Phaser", "Flanger", "Rotary" };
        snprintf(b, (size_t)cap, "%s", t[s_set[id] < MOT_TYPES ? s_set[id] : 0]);
        break;
    }
    case SET_ROT_FAST: snprintf(b, (size_t)cap, "%s", s_set[id] ? "fast" : "slow"); break;
    case SET_ARP_MODE: snprintf(b, (size_t)cap, "%s", arp_mode_name(s_set[id] < ARP_MODES ? s_set[id] : ARP_OFF)); break;
    case SET_ARP_DIV: snprintf(b, (size_t)cap, "%s", arp_div_name(s_set[id] < ARP_DIVS ? s_set[id] : ARP_DIV_16)); break;
    case SET_ARP_OCT: snprintf(b, (size_t)cap, "%d octave%s", s_set[id] < 1 ? 1 : s_set[id] > 4 ? 4 : s_set[id], s_set[id] > 1 ? "s" : ""); break;
    case SET_ARP_GATE: snprintf(b, (size_t)cap, "%d %%", s_set[id] < 10 ? 10 : s_set[id] > 100 ? 100 : s_set[id]); break;
    case SET_ARP_LATCH: snprintf(b, (size_t)cap, "%s", s_set[id] ? "on" : "off"); break;
    case SET_COL_AMOUNT: case SET_COL_TONE: case SET_MOT_RATE: case SET_MOT_DEPTH:
        snprintf(b, (size_t)cap, "%d %%", (s_set[id] * 100 + 63) / 127);
        break;
    case SET_DLY_FB: snprintf(b, (size_t)cap, "%.0f %%", (double)(90.0f * x01(id))); break;
    case SET_REV_TIME: snprintf(b, (size_t)cap, "%.1f s", (double)expo(id, 0.3f, 10.0f)); break;
    case SET_REV_TONE: snprintf(b, (size_t)cap, "%.1f kHz", (double)(expo(id, 1200.0f, 12000.0f) / 1000.0f)); break;
    case SET_CLICK_GUARD: snprintf(b, (size_t)cap, "%s", s_set[id] ? "on" : "off"); break;
    case SET_LVL_KEYS: case SET_LVL_LOOP: case SET_LVL_STEPS: case SET_LVL_DRUMS: {
        const float db = 20.0f * log10f(part_gain(id) + 1e-9f);
        if (s_set[id] == 0) snprintf(b, (size_t)cap, "off");
        else if (db > -0.5f && db < 0.5f) snprintf(b, (size_t)cap, "0 dB");
        else snprintf(b, (size_t)cap, "%+.0f dB", (double)db);
        break;
    }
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

/* The sound controls, as they bend an analogue sound (analog.h): the same knobs, in its own terms.
 * Brightness moves the cutoff (a 6 dB step of an FM sound's brightness is an octave); the speeds
 * multiply the envelopes' times; Velocity scales how much velocity does; Detune pulls osc 2 away. */
static an_macros_t s_anm = { 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f };
static void an_macros_now(void)
{
    s_anm.bright_oct = bright_steps() / 256.0f;
    s_anm.attack_mul = exp2f(-(float)speed_q(SET_ATTACK) / 4.0f);
    s_anm.decay_mul = exp2f(-(float)speed_q(SET_DECAY) / 4.0f);
    s_anm.release_mul = exp2f(-(float)speed_q(SET_RELEASE) / 4.0f);
    s_anm.velocity_mul = velocity_mul();
    s_anm.detune_cents = detune_cents();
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
    an_macros_now();
    for (int pt = 0; pt < SYNTH_PARTS; pt++)            /* the analogue sounds, worked out again with them */
        for (int k = 0; k < 2; k++)
            if (an_patch_is(s_part[pt].slot[k])) an_prepare(&s_ans[pt][k], s_part[pt].slot[k], &s_anm);
            else if (pk_patch_is(s_part[pt].slot[k])) pk_prepare(&s_pks[pt][k], s_part[pt].slot[k], &s_anm);
    set_pan(s_set[SET_WIDTH]);
    for (int pt = 0; pt < SYNTH_PARTS; pt++) s_pg[pt] = part_gain(SET_LVL_KEYS + pt);
    s_dsend = send_taper(SET_DLY_LEVEL);
    s_rsend = send_taper(SET_REV_LEVEL);
    fx_params_t p = { x01(SET_CHORUS), expo(SET_CHORUS_RATE, 0.1f, 5.0f), delay_time(),
                      0.9f * x01(SET_DLY_FB), s_dsend, expo(SET_REV_TIME, 0.3f, 10.0f),
                      expo(SET_REV_TONE, 1200.0f, 12000.0f), s_rsend,
                      s_set[SET_REV_TYPE] < FX_REV_TYPES ? s_set[SET_REV_TYPE] : FX_PLATE };
    s_fxp = p;
    s_delay_tempo = looper_tempo();
    fx_set(0, &p);
    const mixfx_params_t mp = { s_set[SET_COL_TYPE] < COL_TYPES ? s_set[SET_COL_TYPE] : COL_OFF, x01(SET_COL_AMOUNT), x01(SET_COL_TONE),
                                s_set[SET_MOT_TYPE] < MOT_TYPES ? s_set[SET_MOT_TYPE] : MOT_OFF, x01(SET_MOT_RATE), x01(SET_MOT_DEPTH),
                                s_set[SET_ROT_FAST] != 0 };
    mixfx_set(&mp);
    const arp_params_t ap = { s_set[SET_ARP_MODE], s_set[SET_ARP_DIV], s_set[SET_ARP_OCT], s_set[SET_ARP_GATE], s_set[SET_ARP_LATCH] != 0 };
    arp_set(&ap);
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

static void helper_create(void);

void synth_init(float fs)
{
    static bool helper;                                 /* (once: the helper task lives on) */
    if (!helper) { helper_create(); helper = true; }
    fm_init(fs);
    an_init(fs);
    pk_init(fs);
    filter_init(fs);
    mixfx_init(fs);
    for (int pt = 0; pt < SYNTH_PARTS; pt++) memcpy(s_filt[pt], FILT_DEFAULTS, FP_COUNT);
    s_filt_changes++;
    looper_init(fs);
    steps_init();
    chordmem_init();
    steps_set_drum_out(drum_hit);                       /* the steps' drum parts */
    arp_init(fs);
    drum_init(fs);
    s_rate = fs;
    memset(s_v, 0, sizeof(s_v));
    for (int i = 0; i < SYNTH_VOICES; i++) { an_voice_init(&s_v[i].a, i); pk_voice_init(&s_v[i].k, i); s_v[i].pk = false; }
    s_qw = s_qr = 0;
    memset(s_part, 0, sizeof(s_part));
    for (int pt = 0; pt < SYNTH_PARTS; pt++) {
        part_t *P = &s_part[pt];
        fm_init_voice(P->slot[0]);
        fm_init_voice(P->slot[1]);
        fm_lfo_patch_of(&P->lfo, P->slot[0]);
        P->bend = 1.0f;
        an_part_reset(&P->ap);
        pk_part_reset(&P->kp);
    }
    s_sel = SYNTH_KEYS;
    s_live = SYNTH_KEYS;
    memset(s_key_part, 0, sizeof(s_key_part));
    s_eqw = s_eqr = 0;
    s_gain = s_gain_to = master_gain(s_master);
    s_clock = 0;
    s_active = 0;
    if (!s_fx_started) { fx_init(fs); s_fx_started = true; }   /* once: its lines stay allocated */
    for (int i = 0; i < SET_COUNT; i++) s_set[i] = s_def[i].initial;
    s_set_changes++;
    s_set_applied = ~0u;
    apply_settings();
    s_dsend_now = s_dsend;
    for (int pt = 0; pt < SYNTH_PARTS; pt++) s_pg_now[pt] = s_pg[pt];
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

bool synth_set_patch_part(int part, const uint8_t *voice)
{
    if (part < 0 || part >= SYNTH_PARTS) return false;
    part_t *P = &s_part[part];
    if (__atomic_load_n(&P->req_ready, __ATOMIC_ACQUIRE)) return false;
    memcpy(P->req, voice, FM_VOICE_SIZE);
    __atomic_store_n(&P->req_ready, 1, __ATOMIC_RELEASE);
    return true;
}
bool synth_set_patch(const uint8_t *voice) { return synth_set_patch_part(s_sel, voice); }
void synth_select_part(int part) { if (part >= 0 && part < SYNTH_PARTS) s_sel = part; }
int synth_selected_part(void) { return s_sel; }
int synth_live_part(void) { return s_live; }

bool synth_edit(int offset, int value)
{
    if (offset < 0 || offset >= FM_VOICE_SIZE) return false;
    uint32_t w = s_eqw;
    if (w - __atomic_load_n(&s_eqr, __ATOMIC_ACQUIRE) >= EQLEN) return false;
    s_eq[w & (EQLEN - 1)] = (uint32_t)s_sel << 24 | (uint32_t)offset << 8 | (uint8_t)value;
    __atomic_store_n(&s_eqw, w + 1, __ATOMIC_RELEASE);
    return true;
}

/* in the audio task: the edits into a part's patch, and the notes on it brought up to date */
static void take_edits(void)
{
    unsigned ops = 0, lfo = 0, ans = 0;                 /* (a bit for each part) */
    while (s_eqr != __atomic_load_n(&s_eqw, __ATOMIC_ACQUIRE)) {
        uint32_t e = s_eq[s_eqr & (EQLEN - 1)];
        const int pt = (int)(e >> 24) % SYNTH_PARTS, off = (int)((e >> 8) & 0xFFFF);
        SLOT(pt)[off] = (uint8_t)(e & 0xFF);
        __atomic_store_n(&s_eqr, s_eqr + 1, __ATOMIC_RELEASE);
        if (ANALOGUE(pt) || STRINGS(pt)) { ans |= 1u << pt; continue; }   /* (analogue or strings: worked out again below) */
        if (off < FM_PR1 || off == FM_TRNSP || (off >= FM_PR1 && off < FM_ALG)) ops |= 1u << pt;
        if (off >= FM_LFS && off <= FM_LFW) lfo |= 1u << pt;
    }
    for (int pt = 0; pt < SYNTH_PARTS; pt++) {
        if ((ans & (1u << pt)) && ANALOGUE(pt)) an_prepare(AN_SOUND(pt), SLOT(pt), &s_anm);   /* its notes hear it at once */
        if ((ans & (1u << pt)) && STRINGS(pt)) pk_prepare(PK_SOUND(pt), SLOT(pt), &s_anm);
        if (lfo & (1u << pt)) fm_lfo_patch_of(&s_part[pt].lfo, SLOT(pt));
        if (ops & (1u << pt))
            for (int i = 0; i < SYNTH_VOICES; i++)
                if (!s_v[i].an && s_v[i].fm.active && s_v[i].fm.patch == SLOT(pt)) fm_voice_refresh(&s_v[i].fm);
    }
}

void synth_set_master(int v) { s_master = v < 0 ? 0 : v > 127 ? 127 : v; }
int synth_master(void) { return s_master; }
/* how busy the helper keeps core 0: its time on each block against the block's length, smoothed,
 * and the highest since the screen last asked (synth_core0_load) */
static volatile uint32_t s_help_us;                     /* the last block's work, in microseconds */
static float s_c0_avg, s_c0_peak;
int synth_active_voices(void) { return s_active; }
void synth_core0_load(float *avg, float *peak)
{
    if (avg) *avg = s_c0_avg;
    if (peak) { *peak = s_c0_peak; s_c0_peak = 0.0f; }  /* (from now on: a fresh highest) */
}

static void take_patch(int pt)
{
    part_t *P = &s_part[pt];
    const int slot = P->cur ^ 1;
    for (int i = 0; i < SYNTH_VOICES; i++)              /* anything still on that slot's old patch stops */
        if (v_active(&s_v[i]) && v_patch(&s_v[i]) == P->slot[slot]) v_stop(&s_v[i]);
    memcpy(P->slot[slot], P->req, FM_VOICE_SIZE);
    P->cur = slot;
    if (an_patch_is(P->slot[slot])) {                   /* analogue: worked out, and its keys held forgotten */
        an_prepare(&s_ans[pt][slot], P->slot[slot], &s_anm);
        P->ap.nheld = 0;
        for (int k = 0; k < 8; k++) P->ap.stack[k] = -1;
    } else if (pk_patch_is(P->slot[slot])) {            /* strings: worked out */
        pk_prepare(&s_pks[pt][slot], P->slot[slot], &s_anm);
    } else {
        fm_lfo_patch_of(&P->lfo, P->slot[slot]);        /* the part's LFO follows its patch */
    }
    __atomic_store_n(&P->req_ready, 0, __ATOMIC_RELEASE);
}

/* taken: voices not to be picked (a unison stack's, already given to this note) */
static voice_t *pick_voice(int pt, int note, uint32_t taken)
{
#define FREE(i) (!(taken & (1u << (i))))
    for (int i = 0; i < SYNTH_VOICES; i++)              /* the same note again, on the same sound: its own voice */
        if (FREE(i) && v_active(&s_v[i]) && v_note(&s_v[i]) == note && v_patch(&s_v[i]) == SLOT(pt)) return &s_v[i];
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (FREE(i) && !v_active(&s_v[i])) return &s_v[i];
    voice_t *best = NULL;                               /* all busy: the one released longest ago ... */
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (FREE(i) && !v_held(&s_v[i]) && !s_v[i].sus && (!best || s_clock - s_v[i].age > s_clock - best->age)) best = &s_v[i];
    if (best) return best;
    for (int i = 0; i < SYNTH_VOICES; i++)              /* ... or the oldest */
        if (FREE(i) && (!best || s_clock - s_v[i].age > s_clock - best->age)) best = &s_v[i];
    return best ? best : &s_v[0];
#undef FREE
}

/* ------------------------------------------------------------ analogue notes (analog.h)
 * Poly: each note takes as many voices as the sound's unison. Mono and legato: one stack of voices
 * for the part, the newest key held playing (legato: without a new attack while one is held). */
static void an_start(voice_t *v, int pt, int note, int vel, float det, float gain, bool retrig)
{
    const bool other = !v->an || v->a.patch != SLOT(pt) || !an_voice_active(&v->a);
    if (other) { v->fm.active = false; if (v->an && v->a.patch != SLOT(pt)) an_voice_stop(&v->a); }
    if (v->pk) { pk_voice_stop(&v->k); v->pk = false; }
    filter_note_on(&v->filt, note, vel, !other && v->a.note == note);
    v->an = true;
    v->part = pt;
    an_voice_start(&v->a, SLOT(pt), AN_SOUND(pt), &s_part[pt].ap, note, vel, det, gain, retrig);
    v->sus = false;
    v->age = s_clock;
}

static void an_mono_play(int pt, int note, int vel, bool retrig)
{
    an_part_t *ap = &s_part[pt].ap;
    const an_sound_t *s = AN_SOUND(pt);
    uint32_t taken = 0;
    for (int k = 0; k < s->uni; k++) {
        const int i = ap->stack[k];                     /* the stack's own voice, if it's still this part's */
        voice_t *v = i >= 0 && s_v[i].an && s_v[i].part == pt && s_v[i].a.patch == SLOT(pt) && !(taken & (1u << i))
                         ? &s_v[i] : pick_voice(pt, -1, taken);
        ap->stack[k] = (int8_t)(v - s_v);
        taken |= 1u << (v - s_v);
        an_start(v, pt, note, vel, an_uni_det(s, k), an_uni_gain(s), retrig);
    }
    ap->last_pitch = (float)note;
}

static void an_note_on(int pt, int note, int vel)
{
    an_part_t *ap = &s_part[pt].ap;
    const an_sound_t *s = AN_SOUND(pt);
    if (s->mode != AN_POLY) {
        const bool held = ap->nheld > 0;
        for (int i = 0; i < ap->nheld; i++)             /* the same key again: to the top */
            if (ap->held[i] == note) {
                memmove(&ap->held[i], &ap->held[i + 1], (size_t)(ap->nheld - i - 1));
                memmove(&ap->held_vel[i], &ap->held_vel[i + 1], (size_t)(ap->nheld - i - 1));
                ap->nheld--;
                break;
            }
        if (ap->nheld == 16) { memmove(ap->held, ap->held + 1, 15); memmove(ap->held_vel, ap->held_vel + 1, 15); ap->nheld--; }
        ap->held[ap->nheld] = (uint8_t)note;
        ap->held_vel[ap->nheld++] = (uint8_t)vel;
        an_mono_play(pt, note, vel, s->mode == AN_MONO || !held);
        return;
    }
    uint32_t taken = 0;
    for (int k = 0; k < s->uni; k++) {
        voice_t *v = pick_voice(pt, note, taken);
        taken |= 1u << (v - s_v);
        an_start(v, pt, note, vel, an_uni_det(s, k), an_uni_gain(s), true);
    }
    ap->last_pitch = (float)note;
}

static void release(voice_t *v);
/* false: a mono key let go that leaves another sounding (nothing more to do) */
static bool an_note_off(int pt, int note)
{
    an_part_t *ap = &s_part[pt].ap;
    if (AN_SOUND(pt)->mode == AN_POLY) return true;
    int i;
    for (i = 0; i < ap->nheld && ap->held[i] != note; i++) {}
    if (i == ap->nheld) return true;                    /* not held: let any of its voices go */
    const bool top = i == ap->nheld - 1;
    memmove(&ap->held[i], &ap->held[i + 1], (size_t)(ap->nheld - i - 1));
    memmove(&ap->held_vel[i], &ap->held_vel[i + 1], (size_t)(ap->nheld - i - 1));
    ap->nheld--;
    if (!top) return false;                             /* an older key: the note sounding stays */
    if (ap->nheld) {                                    /* back to the key still held, without a new attack */
        an_mono_play(pt, ap->held[ap->nheld - 1], ap->held_vel[ap->nheld - 1], false);
        return false;
    }
    return true;
}

/* ------------------------------------------------------------ strings notes (pluck.h): one voice a note */
static void pk_note_on(int pt, int note, int vel)
{
    voice_t *v = pick_voice(pt, note, 0);
    if (!v->pk || v->k.patch != SLOT(pt)) {             /* taken from another sound: start afresh */
        v->fm.active = false;
        an_voice_stop(&v->a);
        v->an = false;
        pk_voice_stop(&v->k);
    }
    filter_note_on(&v->filt, note, vel, pk_voice_active(&v->k) && v->k.note == note);
    v->pk = true;
    v->part = pt;
    pk_voice_start(&v->k, SLOT(pt), PK_SOUND(pt), note, vel);
    v->sus = false;
    v->age = s_clock;
}

static void note_on(int pt, int note, int vel)
{
    if (ANALOGUE(pt)) { an_note_on(pt, note, vel); return; }
    if (STRINGS(pt)) { pk_note_on(pt, note, vel); return; }
    voice_t *v = pick_voice(pt, note, 0);
    if (v->pk) { pk_voice_stop(&v->k); v->pk = false; v->fm.active = false; }   /* (was strings: start afresh) */
    if (v->an) { an_voice_stop(&v->a); v->an = false; v->fm.active = false; }   /* (was analogue: start afresh) */
    if (v->fm.active && v->fm.patch != SLOT(pt)) v->fm.active = false;   /* taken from another sound: start afresh */
    filter_note_on(&v->filt, note, vel, v->fm.active && v->fm.note == note);   /* (the same note again: its filter carries on) */
    v->part = pt;
    v->fm.lfo = &s_part[pt].lfo;
    fm_voice_on(&v->fm, SLOT(pt), note, vel);
    fm_voice_pitch(&v->fm, s_part[pt].bend);
    v->sus = false;
    v->age = s_clock;
}

static void release(voice_t *v)
{
    v->sus = false;
    v->age = s_clock;
    if (v->pk) pk_voice_release(&v->k);
    else if (v->an) an_voice_release(&v->a);
    else fm_voice_off(&v->fm);
    filter_note_off(&v->filt);
}

static void note_off(int pt, int note)
{
    if (ANALOGUE(pt) && !an_note_off(pt, note)) return;
    for (int i = 0; i < SYNTH_VOICES; i++) {
        voice_t *v = &s_v[i];
        if (!v_active(v) || !v_held(v) || v->sus || v->part != pt || v_note(v) != note) continue;
        if (s_part[pt].pedal) v->sus = true;            /* the pedal keeps it held */
        else release(v);
    }
}

static void pedal(int pt, bool down)
{
    s_part[pt].pedal = down;
    if (!down)
        for (int i = 0; i < SYNTH_VOICES; i++)
            if (s_v[i].sus && s_v[i].part == pt) release(&s_v[i]);
}

/* the pitch bend: b -1..1 (FM sounds bend 2 semitones; an analogue sound by its own range) */
static void bend(int pt, float b)
{
    const float ratio = exp2f(2.0f * b / 12.0f);
    s_part[pt].bend = ratio;
    s_part[pt].ap.bend = b;
    s_part[pt].kp.bend = b;
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (!s_v[i].an && s_v[i].fm.active && s_v[i].part == pt) fm_voice_pitch(&s_v[i].fm, ratio);
}

static void wheel(int pt, int v)                        /* the mod wheel */
{
    fm_lfo_wheel_of(&s_part[pt].lfo, v);
    s_part[pt].ap.wheel = (float)v / 127.0f;
    s_part[pt].kp.wheel = (float)v / 127.0f;
}

static void all_off(void)
{
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (v_active(&s_v[i]) && v_held(&s_v[i])) release(&s_v[i]);
    for (int pt = 0; pt < SYNTH_PARTS; pt++) s_part[pt].ap.nheld = 0;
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

static void handle_part(int pt, const midi_msg_t *m)
{
    switch (MIDI_TYPE(m)) {
    case MIDI_NOTE_ON:
        if (m->d2) { note_on(pt, m->d1, m->d2); break; }
        __attribute__((fallthrough));                   /* velocity 0 is a note off */
    case MIDI_NOTE_OFF:
        note_off(pt, m->d1);
        break;
    case MIDI_CC:
        if (m->d1 == 64) pedal(pt, m->d2 >= 64);
        else if (m->d1 == 1) wheel(pt, m->d2);          /* the mod wheel: vibrato (and what an analogue sound gives it) */
        else if (knob(m->d1, m->d2)) break;             /* knobs 1-9: the macros and effects (every part's) */
        else if (m->d1 == 7 || m->d1 == 85) synth_set_master(m->d2);
        else if (m->d1 == 120 || m->d1 == 123) all_off();
        break;
    case MIDI_BEND:
        bend(pt, (float)(((m->d2 << 7) | m->d1) - 8192) / 8192.0f);
        break;
    case MIDI_CHAN_PRESS:                               /* aftertouch: what an analogue sound gives it */
        s_part[pt].ap.press = (float)m->d1 / 127.0f;
        break;
    case MIDI_POLY_PRESS:
        for (int i = 0; i < SYNTH_VOICES; i++)
            if (s_v[i].an && s_v[i].part == pt && s_v[i].a.gate && s_v[i].a.note == m->d1) s_v[i].a.press = (float)m->d2 / 127.0f;
        break;
    default:
        break;
    }
}

/* what the loop and the steps play: their own parts */
static void handle_loop(const midi_msg_t *m)
{
    if (MIDI_CHAN(m) == LOOP_DRUM_CHANNEL) { drum_midi(m->status, m->d1, m->d2); return; }   /* a drum hit the loop recorded */
    handle_part(SYNTH_LOOP, m);
}
static void handle_steps(const midi_msg_t *m) { handle_part(SYNTH_STEPS, m); }

/* The keyboard: the part chosen on the screen, or the Loop part while the loop counts in or records,
 * or the Steps part while the steps' Rec is on (so what you hear is what goes in; the loop first). A note off goes where its note on went; the pedal, the wheel and the bend
 * move across when the keyboard changes part. */
static bool s_live_pedal;
static int s_live_wheel, s_live_press;
static float s_live_bend;
static void follow_live(void)
{
    const int want = looper_capturing() ? SYNTH_LOOP : steps_recording() ? SYNTH_STEPS : s_sel;
    if (want == s_live) return;
    if (s_live_pedal) { pedal(s_live, false); pedal(want, true); }
    if (s_live_wheel) { wheel(s_live, 0); wheel(want, s_live_wheel); }
    if (s_live_bend != 0.0f) { bend(s_live, 0.0f); bend(want, s_live_bend); }
    if (s_live_press) { s_part[s_live].ap.press = 0.0f; s_part[want].ap.press = (float)s_live_press / 127.0f; }
    s_live = want;
}
static void handle_keys(const midi_msg_t *m);
static void keys_out(const midi_msg_t *m);
static void chord_out(const midi_msg_t *m) { arp_input(m, keys_out); }   /* chord memory's notes, to the arpeggiator */
/* what the keyboard plays (directly, or the arpeggiator's notes): recorded if the loop records, and played */
static void keys_out(const midi_msg_t *m)
{
    looper_input(m);
    handle_keys(m);
}

static void handle_keys(const midi_msg_t *m)
{
    const int t = MIDI_TYPE(m);
    if (t == MIDI_NOTE_ON && m->d2) { s_key_part[m->d1 & 127] = (uint8_t)s_live; handle_part(s_live, m); return; }
    if (t == MIDI_NOTE_ON || t == MIDI_NOTE_OFF) { handle_part(s_key_part[m->d1 & 127], m); return; }
    if (t == MIDI_CC && m->d1 == 64) s_live_pedal = m->d2 >= 64;
    else if (t == MIDI_CC && m->d1 == 1) s_live_wheel = m->d2;
    else if (t == MIDI_BEND) s_live_bend = (float)(((m->d2 << 7) | m->d1) - 8192) / 8192.0f;
    else if (t == MIDI_CHAN_PRESS) s_live_press = m->d1;
    handle_part(s_live, m);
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

/* ------------------------------------------------------------ the voices on two cores
 * The busiest work, the voices, is shared between the two cores: the audio task's (1) renders half of
 * them while a helper task on core 0 renders the other half, each into its own mixes with its own
 * working space, then the audio task adds them up. Each voice is only ever touched by one core in a
 * block, and everything they read (the patches, the macros, the LFO snapshots) is fixed while they run.
 * On the PC there's no helper: one thread renders both halves, through the same code. */
#define SUBS_MAX (SYNTH_MAX_BLOCK / FM_BLOCK)
typedef struct {
    fm_scratch_t w;                                     /* the engine's working space */
    float one[FM_BLOCK];                                /* a voice on its own, for its filter */
    unsigned used;                                      /* the parts with voices in m, l and r */
    float m[SYNTH_PARTS][SYNTH_MAX_BLOCK], l[SYNTH_PARTS][SYNTH_MAX_BLOCK], r[SYNTH_PARTS][SYNTH_MAX_BLOCK];
} render_ctx_t;
static render_ctx_t s_ctx[2];                           /* [0] the audio task's, [1] the helper's */
static struct {
    fm_lfo_t (*snap)[SUBS_MAX];                         /* each part's LFO for each 32 samples */
    an_ctrl_t (*actl)[SUBS_MAX];                        /* ... and what its analogue voices hear */
    pk_ctrl_t (*pctl)[SUBS_MAX];                        /* ... and its strings voices */
    uint8_t filt[SYNTH_PARTS][FP_COUNT];                /* each part's filter settings, for this block */
    int subs, nb;
    uint8_t a[SYNTH_VOICES], b[SYNTH_VOICES];           /* the voices for the audio task, and for the helper */
} s_job;

static void render_voices(render_ctx_t *x, const uint8_t *list, int count)
{
    x->used = 0;
    for (int k = 0; k < count; k++) {
        voice_t *v = &s_v[list[k]];
        const int pt = v->part;
        if (!(x->used & (1u << pt))) {
            x->used |= 1u << pt;
            memset(x->m[pt], 0, sizeof(x->m[pt]));
            memset(x->l[pt], 0, sizeof(x->l[pt]));
            memset(x->r[pt], 0, sizeof(x->r[pt]));
        }
        const float *g = s_pan[v_note(v) & 127];        /* (placed by its key: the stereo spread) */
        const uint8_t *fp = s_job.filt[pt];
        if (v->an || v->pk) {                           /* analogue or strings: the voice alone, (filtered,) then placed */
            for (int sb = 0; sb < s_job.subs; sb++) {
                memset(x->one, 0, sizeof(x->one));
                if (v->pk ? !pk_voice_render(&v->k, &s_job.pctl[pt][sb], x->one)
                          : !an_voice_render(&v->a, &s_job.actl[pt][sb], x->one)) break;
                if (fp[FP_TYPE] != FILT_OFF) filter_run(&v->filt, fp, x->one, FM_BLOCK);
                float *m = x->m[pt] + sb * FM_BLOCK, *l = x->l[pt] + sb * FM_BLOCK, *r = x->r[pt] + sb * FM_BLOCK;
                for (int i = 0; i < FM_BLOCK; i++) {
                    const float y = x->one[i];
                    m[i] += y;
                    l[i] += g[0] * y;
                    r[i] += g[1] * y;
                }
            }
            continue;
        }
        for (int sb = 0; sb < s_job.subs; sb++) {
            v->fm.lfo = &s_job.snap[pt][sb];            /* its part's LFO as it was for these 32 samples */
            float *m = x->m[pt] + sb * FM_BLOCK, *l = x->l[pt] + sb * FM_BLOCK, *r = x->r[pt] + sb * FM_BLOCK;
            if (fp[FP_TYPE] == FILT_OFF) {              /* no filter: straight into the mixes, as ever */
                fm_voice_render_with(&v->fm, &x->w, m, l, r, g[0], g[1]);
                continue;
            }
            memset(x->one, 0, sizeof(x->one));          /* the voice alone, through its filter, then placed */
            if (!fm_voice_render_with(&v->fm, &x->w, x->one, NULL, NULL, 0, 0)) continue;
            filter_run(&v->filt, fp, x->one, FM_BLOCK);
            for (int i = 0; i < FM_BLOCK; i++) {
                const float y = x->one[i];
                m[i] += y;
                l[i] += g[0] * y;
                r[i] += g[1] * y;
            }
        }
        v->fm.lfo = &s_part[pt].lfo;                    /* (back to the live one: a new note may restart it) */
    }
}

#ifdef ESP_PLATFORM
#include "esp_timer.h"
static SemaphoreHandle_t s_go, s_done;
static void helper_task(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_go, portMAX_DELAY);
        const int64_t t0 = esp_timer_get_time();
        render_voices(&s_ctx[1], s_job.b, s_job.nb);
        s_help_us = (uint32_t)(esp_timer_get_time() - t0);
        xSemaphoreGive(s_done);
    }
}
static void helper_create(void)
{
    static StaticSemaphore_t go, done;
    s_go = xSemaphoreCreateBinaryStatic(&go);
    s_done = xSemaphoreCreateBinaryStatic(&done);
    /* core 0, above the screen and USB: it must finish its half within the audio block. Its stack is
     * static (not from the heap after the effects have taken their share), so the internal RAM left at
     * the end stays in one piece. */
    static StackType_t stack[3072 / sizeof(StackType_t)];
    static StaticTask_t tcb;
    if (!xTaskCreateStaticPinnedToCore(helper_task, "voices", sizeof(stack), NULL, 21, stack, &tcb, 0)) s_go = NULL;
}
static bool helper_start(void) { if (!s_go) return false; xSemaphoreGive(s_go); return true; }
static void helper_wait(void) { xSemaphoreTake(s_done, portMAX_DELAY); }
#else
static void helper_create(void) {}
static bool helper_start(void) { render_voices(&s_ctx[1], s_job.b, s_job.nb); return true; }   /* (the same work, in turn) */
static void helper_wait(void) {}
#endif

void synth_render(float *L, float *R, int n)
{
    for (int pt = 0; pt < SYNTH_PARTS; pt++)
        if (__atomic_load_n(&s_part[pt].req_ready, __ATOMIC_ACQUIRE)) take_patch(pt);
    take_edits();
    apply_settings();                                   /* before the notes: they start with the settings as they are now */
    if (s_set[SET_DLY_SYNC] && looper_tempo() != s_delay_tempo) {    /* synced: the tempo moved, so the delay follows */
        s_delay_tempo = looper_tempo();
        s_fxp.delay_s = delay_time();
        fx_set(0, &s_fxp);
    }
    follow_live();                                      /* (Rec on the Steps page may have come on or off) */
    while (s_qr != __atomic_load_n(&s_qw, __ATOMIC_ACQUIRE)) {
        const midi_msg_t *m = &s_q[s_qr & (QLEN - 1)];
        if (m->cable == 0 && drum_midi(m->status, m->d1, m->d2)) {   /* the pads, on channel 10: the drums' */
            looper_input(m);                            /* (recorded, if the loop is recording) */
            if (MIDI_TYPE(m) == MIDI_NOTE_ON && m->d2) steps_drum_rec(drum_for_note(m->d1), m->d2);   /* (and the steps, with Rec on) */
        }
        else if (m->cable == 0 && !steps_input(m))      /* not the KeyLab's DAW port, nor a key transposing the steps */
            chordmem_input(m, chord_out);               /* (a key its chord, when one's remembered; then the arpeggiator) */
        __atomic_store_n(&s_qr, s_qr + 1, __ATOMIC_RELEASE);
    }
    looper_block(n, handle_loop);                       /* the loop: what's due in this block, on its part */
    follow_live();                                      /* (the loop may have started or stopped recording) */
    {
        double from, to;                                /* the step sequencer, on the loop's clock */
        const bool running = looper_transport(&from, &to);
        steps_block(from, to, running, handle_steps);
        arp_block(n, looper_tempo(), running, from, to, LOOP_PPQ, keys_out);   /* the arpeggiator's steps, on the same clock */
    }
    s_gain_to = master_gain(s_master);
    int active = 0;
    static float mono[FM_BLOCK], left[FM_BLOCK], right[FM_BLOCK], ds[FM_BLOCK], rs[FM_BLOCK];
    if (n > SYNTH_MAX_BLOCK) n = SYNTH_MAX_BLOCK;
    const int subs = n / FM_BLOCK;

    /* Each part's LFO for each 32 samples of this block, worked out first, so the voices can then be
     * rendered a whole block at a time, half of them on the other core (see render_voices). */
    static fm_lfo_t snap[SYNTH_PARTS][SUBS_MAX];
    static an_ctrl_t actl[SYNTH_PARTS][SUBS_MAX];
    static pk_ctrl_t pctl[SYNTH_PARTS][SUBS_MAX];
    const float vsemi = vibrato_cents() / 100.0f, vspeed = vib_speed();
    for (int sb = 0; sb < subs; sb++)
        for (int pt = 0; pt < SYNTH_PARTS; pt++) {
            fm_lfo_block_of(&s_part[pt].lfo);
            snap[pt][sb] = s_part[pt].lfo;
            if (ANALOGUE(pt)) an_part_block(&s_part[pt].ap, AN_SOUND(pt), vsemi, vspeed, &actl[pt][sb]);
            else if (STRINGS(pt)) pk_part_block(&s_part[pt].kp, vsemi, vspeed, &pctl[pt][sb]);
        }
    s_job.snap = snap;
    s_job.actl = actl;
    s_job.pctl = pctl;
    s_job.subs = subs;
    memcpy(s_job.filt, s_filt, sizeof(s_filt));        /* (the same settings on both cores for the whole block) */
    int nb = 0, na = 0;
    for (int i = 0; i < SYNTH_VOICES; i++)              /* the sounding voices, shared out alternately */
        if (v_active(&s_v[i])) { if ((na + nb) & 1) s_job.b[nb++] = (uint8_t)i; else s_job.a[na++] = (uint8_t)i; }
    s_job.nb = nb;
    const bool helped = nb > 0 && helper_start();       /* the other core takes the b list ... */
    if (!helped) {                                      /* ... or there's no other core (the PC): this one does both */
        for (int k = 0; k < nb; k++) s_job.a[na++] = s_job.b[k];
        s_job.nb = 0;
        s_ctx[1].used = 0;
    }
    render_voices(&s_ctx[0], s_job.a, na);
    if (helped) helper_wait();
    {                                                   /* core 0's share of this block */
        const float x = helped ? (float)s_help_us / (1e6f * (float)n / s_rate) : 0.0f;
        s_help_us = 0;
        s_c0_avg += 0.01f * (x - s_c0_avg);
        if (x > s_c0_peak) s_c0_peak = x;
    }

    for (int k = 0, sb = 0; k + FM_BLOCK <= n; k += FM_BLOCK, sb++) {
        memset(mono, 0, sizeof(mono));
        memset(left, 0, sizeof(left));
        memset(right, 0, sizeof(right));
        for (int pt = 0; pt < SYNTH_PARTS; pt++) {      /* each part's voices (from both cores), at the part's level (gliding across) */
            const float g0 = s_pg_now[pt], dg = (s_pg[pt] - g0) / FM_BLOCK;
            s_pg_now[pt] = s_pg[pt];
            for (int c = 0; c < 2; c++) {
                const render_ctx_t *x = &s_ctx[c];
                if (!(x->used & (1u << pt))) continue;
                const float *cm = x->m[pt] + sb * FM_BLOCK, *cl = x->l[pt] + sb * FM_BLOCK, *cr = x->r[pt] + sb * FM_BLOCK;
                for (int i = 0; i < FM_BLOCK; i++) {
                    const float g = g0 + dg * (float)i;
                    mono[i] += cm[i] * g;
                    left[i] += cl[i] * g;
                    right[i] += cr[i] * g;
                }
            }
        }
        /* the volume, then what goes to the delay and the reverb (their sends glide across the block) */
        const float d0 = s_dsend_now, dd = (s_dsend - d0) / FM_BLOCK, r0 = s_rsend_now, dr = (s_rsend - r0) / FM_BLOCK;
        s_dsend_now = s_dsend;
        s_rsend_now = s_rsend;
        /* No DC: the half waves (3, 4, 7 and 8) have some, so while a part's sound uses one, and until
         * what it left has gone, a 5 Hz high-pass. Otherwise nothing at all: the DX7's sounds as they are. */
        static float dcx[3], dcy[3];
        bool dc = false;
        for (int pt = 0; pt < SYNTH_PARTS && !dc; pt++)
            if (!ANALOGUE(pt) && !STRINGS(pt))
                for (int op = 1; op <= FM_OPS; op++) if ((SLOT(pt)[fm_op_wave(op)] & 7) % 4 >= 2) dc = true;
        if (dc || dcy[0] != 0.0f || dcy[1] != 0.0f || dcy[2] != 0.0f) {
            float *const dch[3] = { mono, left, right };
            for (int c = 0; c < 3; c++) {
                for (int i = 0; i < FM_BLOCK; i++) {
                    const float x = dch[c][i];
                    dcy[c] = x - dcx[c] + 0.99935f * dcy[c];
                    dcx[c] = x;
                    dch[c][i] = dcy[c];
                }
                /* no longer needed and all but settled (what's left is below -140 dB): off, without a step */
                if (!dc && fabsf(dcy[c] - dcx[c]) < 1e-7f) dcx[c] = dcy[c] = 0.0f;
                if (fabsf(dcy[c]) < 1e-20f && fabsf(dcx[c]) < 1e-20f) dcx[c] = dcy[c] = 0.0f;   /* (no denormals) */
            }
        }
        if (mixfx_active()) {                           /* colour and motion (mixfx.h), on the stereo, before the effects */
            mixfx_process(left, right, FM_BLOCK);
            for (int i = 0; i < FM_BLOCK; i++) mono[i] = 0.5f * (left[i] + right[i]);   /* (what goes on to them) */
        }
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
    for (int i = 0; i < SYNTH_VOICES; i++) active += v_active(&s_v[i]);
    /* the drums, after the effects (dry, centred, as on Amber 16), at their level and the volume's, then
     * through the limiter with the rest. Amber's drums against Amber's voices: Sienna's voices are made
     * 0.34 as loud, so its drums are too. */
    drum_set_gain(0.34f * master_gain(s_master) / master_gain(100) * part_gain(SET_LVL_DRUMS));
    drum_render_add(L, R, n);
    limit(L, R, n > LIM_MAX_BLOCK ? LIM_MAX_BLOCK : n);
    looper_click(L, R, n);                              /* the metronome, after the limiter: it never ducks the music */
    s_active = active;
    s_clock += (uint32_t)n;
}
