/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * One FM voice in the style of the Yamaha DX7 (steps 2 and 4). Plain C, so it can be tested on a PC.
 *
 * A voice is six operators (sine oscillators, each with its own envelope), joined by one of the
 * DX7's 32 algorithms. Each operator's output either goes to the output (a carrier) or shifts the
 * phase of another operator (a modulator). One operator in each algorithm feeds back on itself;
 * in algorithms 4 and 6 the feedback goes round a loop of three or two operators instead.
 *
 * Patches use the DX7's own single-voice layout: 155 bytes, in the order of its "VCED" SysEx data
 * (see FM_* below). Step 3 unpacks the 32-voice banks of .syx files into this.
 *
 * The voice, all of the DX7's:
 *   - frequency: ratio (coarse 0.5..31, fine) or fixed (1 Hz .. 9.772 kHz), and detune;
 *   - the output level, on the DX7's curve (0.75 dB a step from level 20 up; steeper below), with
 *     key velocity sensitivity and keyboard level scaling (break point, depths, linear or
 *     exponential curves either side);
 *   - the 4-rate, 4-level envelopes, with keyboard rate scaling;
 *   - the 32 algorithms and feedback 0..7; oscillator key sync; transpose;
 *   - the pitch envelope (4 rates, 4 levels; level 50 is no change);
 *   - the LFO: one for the whole synth, as on the DX7 (triangle, saw down, saw up, square, sine,
 *     sample and hold; speed, delay, key sync), giving vibrato (pitch modulation depth times each
 *     voice's sensitivity) and tremolo (amplitude modulation depth times each operator's). The mod
 *     wheel adds vibrato, as if the depth were turned up.
 * Fixed-frequency operators keep their frequency: bend, vibrato and the pitch envelope don't move them.
 *
 * Inside, the oscillators work in whole numbers (a 1024-point sine table, interpolated): a cycle
 * of phase is 2^32, and an operator's output is in cycles of phase shift, 2^24 to a cycle.
 *
 * Units, as on the DX7: an operator's amplitude is kept as a level on a log scale (256 steps to a
 * doubling). A modulator at full level shifts its carrier's phase by up to 2 cycles (4 pi radians).
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define FM_OPS        6
#define FM_BLOCK      32                /* samples worked out at a time (0.67 ms) */
#define FM_DX7_SIZE   155               /* a DX7 voice, unpacked (its single-voice SysEx) */
#define FM_VOICE_SIZE 161               /* ... and then each operator's wave (Sienna's own, below) */
#define FM_NAME_LEN   10

/* Each operator's 21 bytes, in the patch from operator 6 down to operator 1. */
enum {
    FM_OP_R1, FM_OP_R2, FM_OP_R3, FM_OP_R4,     /* envelope rates, 0..99 */
    FM_OP_L1, FM_OP_L2, FM_OP_L3, FM_OP_L4,     /* envelope levels, 0..99 */
    FM_OP_BP, FM_OP_LD, FM_OP_RD, FM_OP_LC, FM_OP_RC,   /* level scaling (step 4) */
    FM_OP_RS,                                   /* rate scaling, 0..7 */
    FM_OP_AMS,                                  /* amplitude modulation sensitivity (step 4) */
    FM_OP_KVS,                                  /* key velocity sensitivity (step 4) */
    FM_OP_OL,                                   /* output level, 0..99 */
    FM_OP_MODE,                                 /* 0 ratio, 1 fixed */
    FM_OP_FC, FM_OP_FF,                         /* frequency: coarse 0..31, fine 0..99 */
    FM_OP_DET,                                  /* detune 0..14, 7 = none */
    FM_OP_SIZE
};
/* ... then the voice's own settings. */
enum {
    FM_PR1 = FM_OPS * FM_OP_SIZE,               /* pitch envelope rates and levels (step 4) */
    FM_PL1 = FM_PR1 + 4,
    FM_ALG = FM_PL1 + 4,                        /* algorithm, 0..31 (shown as 1..32) */
    FM_FB,                                      /* feedback, 0..7 */
    FM_OKS,                                     /* oscillator key sync: restart the phases with each note */
    FM_LFS, FM_LFD, FM_LPMD, FM_LAMD, FM_LFKS, FM_LFW, FM_LPMS,    /* the LFO (step 4) */
    FM_TRNSP,                                   /* transpose, 0..48, 24 = none */
    FM_NAME,                                    /* 10 characters */
    FM_WAVES = FM_NAME + FM_NAME_LEN,           /* (155) each operator's wave, operator 6 first, as above */
};

/* The operators' waves, beyond the DX7 (which has only the sine): the eight of Yamaha's later
 * four-operator synths (the TX81Z, DX11). 1 is the DX7's sine, and a DX7 patch has every operator on it.
 *   1 sine            2 peaked: sine x |sine|, narrower peaks, fewer high harmonics
 *   3 half sine       the positive halves only (silent between): brighter, with even harmonics
 *   4 half peaked     ditto from 2
 *   5..8              1..4 played twice as fast in the first half of the cycle, silent in the second:
 *                     hollow, reedy and nasal colours */
#define FM_WAVE_TYPES 8
static inline int fm_op_wave(int op) { return FM_WAVES + (FM_OPS - op); }

/* the offset of operator op's parameter p (op 1..6, as the DX7 numbers them) */
static inline int fm_op_offset(int op, int p) { return (FM_OPS - op) * FM_OP_SIZE + p; }

typedef struct {
    float level;                        /* where the envelope is now: log scale, 256 to a doubling */
    float target;                       /* where this stage is heading */
    int stage;                          /* 0..3: rates 1..4 (3 is the release); 4: finished */
    bool rising;
    float rate;                         /* how fast, in level steps a sample */
    int qrate_add;                      /* rate scaling for this note */
    float out_level;                    /* the operator's output level (with velocity and level scaling) */
} fm_env_t;

typedef struct {
    uint32_t phase, inc;                /* a full cycle is 2^32 */
    float base_inc;                     /* inc before bend, vibrato and the pitch envelope */
    int32_t gain;                       /* the amplitude at the end of the last block: 2^26 to a cycle */
    fm_env_t env;
} fm_op_t;

typedef struct {
    float level, target, rate;          /* octaves; octaves a sample */
    int stage;                          /* as the operators' envelopes */
    bool rising;
} fm_pitch_env_t;

/* An LFO: one for each part (the synth's), each following its part's patch. */
typedef struct {
    uint32_t phase, inc;                /* a block's worth */
    uint32_t delay1, delay2;            /* per block, before and after half way through the delay */
    uint8_t wave, sync, rnd;
    float pmd, amd;                     /* depths, 0..127 */
    float value;                        /* 0..1, this block */
    float sine;                         /* -1..1, a sine at the same speed (the Vibrato macro) */
    float wheel;                        /* the mod wheel, as a depth 0..127 */
} fm_lfo_t;

typedef struct {
    const uint8_t *patch;               /* FM_VOICE_SIZE bytes; must stay put while the voice sounds */
    fm_lfo_t *lfo;                      /* the LFO it follows (NULL: the shared one below); set before fm_voice_on */
    fm_op_t op[FM_OPS];                 /* [0] is operator 1 */
    int32_t fb1, fb2;                   /* the last two outputs of the operator fed back */
    fm_pitch_env_t penv;
    uint32_t lfo_delay;                 /* how far through the LFO's delay (2^32: all the way) */
    float bend;                         /* pitch bend, as a ratio */
    int note;                           /* the key played, before transpose */
    int vel;                            /* and how hard */
    bool held;                          /* the key, or the pedal, is holding it */
    bool active;
} fm_voice_t;

void fm_init(float sample_rate);

/* Start a note, velocity 1..127. A voice already sounding carries on from where its envelopes are. */
void fm_voice_on(fm_voice_t *v, const uint8_t *patch, int note, int vel);
void fm_voice_off(fm_voice_t *v);                       /* the key let go: the envelopes' 4th stage */
void fm_voice_pitch(fm_voice_t *v, float ratio);        /* pitch bend: ratio-mode operators only */
/* The voice's patch has been edited while it sounds: work out its frequencies, levels and where its
 * envelopes are heading again, carrying on from where they are (step 6, the editor). */
void fm_voice_refresh(fm_voice_t *v);

/* The LFO, shared by all the voices. fm_lfo_patch takes its settings (speed, delay, wave, depths,
 * key sync) from the patch now chosen; fm_lfo_block moves it on by one block, before the voices
 * are worked out; fm_lfo_wheel is the mod wheel, 0..127. */
void fm_lfo_patch(const uint8_t *patch);
void fm_lfo_block(void);
void fm_lfo_wheel(int v);
float fm_lfo_value(void);                               /* 0..1, for the tests */
/* The same for an LFO of one's own (the synth's parts) */
void fm_lfo_patch_of(fm_lfo_t *l, const uint8_t *patch);
void fm_lfo_block_of(fm_lfo_t *l);
void fm_lfo_wheel_of(fm_lfo_t *l, int v);

/* The macros (step 5), applied to every patch: brightness_steps is added to every modulator's level
 * (256 to a doubling of its depth); attack_q and release_q to its envelope's rate 1 and rate 4 (four
 * to a doubling of speed; negative: slower). From the audio task. */
void fm_macros(float brightness_steps, int attack_q, int release_q);
/* The performance macros (the knobs): decay_q is added to rates 2 and 3 as attack_q is to rate 1; a
 * vibrato of so many cents on top of the patch's, at the LFO's speed times vibrato_speed; operators
 * detuned by up to detune_cents, alternately sharp and flat; the velocity's effect times velocity. */
void fm_play_macros(int decay_q, float vibrato_cents, float vibrato_speed, float detune_cents, float velocity);
/* The click guard: a carrier's level may change by at most full scale in 3 ms, so notes can't start
 * or stop with a click (modulators are left alone). Off after fm_init, as the DX7 is; the synth
 * turns it on unless the setting is off. */
void fm_click_guard(bool on);
float fm_lfo_hz(int speed);                             /* speed 0..99, for the tests */

/* Add FM_BLOCK samples to out. Returns false once the voice has finished (and sets active false). */
bool fm_voice_render(fm_voice_t *v, float *out);
/* The same, and also adds it times gl to left and times gr to right (the synth's stereo spread). */
bool fm_voice_render_pan(fm_voice_t *v, float *restrict out, float *restrict left, float *restrict right, float gl, float gr);
/* The same with working space of the caller's own, so two cores can each render voices at the same
 * time (each voice on one core only). fm_voice_render_pan uses a working space of its own. */
typedef struct { int32_t buf[FM_OPS][FM_BLOCK], in[FM_BLOCK], mix[FM_BLOCK]; } fm_scratch_t;
bool fm_voice_render_with(fm_voice_t *v, fm_scratch_t *w, float *restrict out, float *restrict left,
                          float *restrict right, float gl, float gr);

/* A carrier at full level, as a sample (each voice is this much at most per carrier). */
#define FM_CARRIER_GAIN (1.0f / 32.0f)

/* For the screen and the tests: what each algorithm joins (op 1..6; alg 0..31). */
bool fm_alg_carrier(int alg, int op);
unsigned fm_alg_mods(int alg, int op);          /* bit k-1 set: operator k modulates op */
int fm_alg_fb_op(int alg);                      /* the operator whose input takes the feedback */
int fm_alg_fb_src(int alg);                     /* the operator whose output is fed back */

/* The DX7's output level curve, 0..99 to 0..127 (in 0.75 dB steps). */
int fm_scale_level(int level);
/* For the tests: an envelope rate, 0..99, with rate scaling added, to level steps a second; and
 * the DX7's velocity and keyboard level scaling, in level steps (32 to an output level step). */
float fm_rate_per_s(int rate, int qrate_add);
int fm_velocity_offset(int vel, int sensitivity);
int fm_level_scaling(const uint8_t *op_params, int note);   /* in output level steps (0..127 scale) */
float fm_penv_octaves(int level);                          /* a pitch envelope level, 0..99 */
/* A voice's name, as a C string (cap at least FM_NAME_LEN + 1). */
void fm_patch_name(const uint8_t *patch, char *out, int cap);
/* The DX7's INIT VOICE: algorithm 1, operator 1 alone at full level. */
void fm_init_voice(uint8_t *patch);
