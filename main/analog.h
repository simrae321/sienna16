/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The analogue engine: Amber 16's voices, as a second kind of sound for any part. Plain C, so it can
 * be tested on a PC.
 *
 * Each voice: two oscillators (saw, pulse or triangle; the saw and pulse band-limited with PolyBLEP;
 * hard sync and ring modulation), a sub-oscillator an octave below and noise, mixed, through a
 * resonant filter (12 dB low-pass, 24 dB ladder, high-pass or band-pass) with drive before or after
 * it, shaped by the amp envelope and velocity. The filter's cutoff moves with its own envelope, the
 * keyboard, LFO 1, the mod wheel and aftertouch. LFO 2 (one for each voice) and a six-route
 * modulation matrix move almost anything. Poly, mono or legato, with glide and unison stacks.
 *
 * An analogue sound travels through Sienna like an FM one: in the same FM_VOICE_SIZE bytes, with a
 * mark that says which it is (an_patch_is). Its 81 settings are Amber 16's, in Amber's order, so
 * Amber's sounds and its backup files load as they are. What Amber's sounds keep for its own effects,
 * arpeggiator and XY pad is kept, but not used here: Sienna's effects are its own.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define AN_BLOCK 32                     /* samples a voice renders at a time (FM_BLOCK's size) */

/* The settings, each 0..127, in Amber 16's order (engine.h there, as P_*) */
enum {
    AN_CUTOFF, AN_RESO, AN_FENV, AN_KEYTRACK, AN_MIX, AN_DETUNE, AN_LFO_RATE, AN_LFO_FILTER, AN_GLIDE,
    AN_AMP_A, AN_AMP_D, AN_AMP_S, AN_AMP_R, AN_FLT_A, AN_FLT_D, AN_FLT_S, AN_FLT_R, AN_VOLUME,
    AN_LFO_SHAPE, AN_BEND_RANGE, AN_VEL_AMP, AN_VEL_FILTER, AN_OSC2_OCT, AN_VIB_DEPTH,
    AN_CHORUS, AN_CHORUS_RATE, AN_DLY_TIME, AN_DLY_FB, AN_DLY_LEVEL, AN_REV_TIME, AN_REV_TONE, AN_REV_LEVEL,
    AN_OSC1_WAVE, AN_OSC2_WAVE, AN_PW, AN_PWM, AN_SUB, AN_NOISE, AN_FILTER_TYPE,
    AN_WHEEL_FILTER, AN_WHEEL_WAH, AN_AT_VIB, AN_AT_FILTER, AN_AT_WAH,
    AN_ARP, AN_ARP_TEMPO, AN_ARP_DIV, AN_ARP_OCT, AN_ARP_GATE, AN_ARP_LATCH, AN_ARP_SYNC,
    AN_VOICE_MODE, AN_UNISON, AN_UNI_DETUNE,
    AN_LEVEL,
    AN_LFO2_RATE, AN_LFO2_SHAPE, AN_LFO2_SYNC, AN_LFO2_FADE,
    AN_MOD1_SRC, AN_MOD1_DST, AN_MOD1_AMT, AN_MOD2_SRC, AN_MOD2_DST, AN_MOD2_AMT,
    AN_MOD3_SRC, AN_MOD3_DST, AN_MOD3_AMT, AN_MOD4_SRC, AN_MOD4_DST, AN_MOD4_AMT,
    AN_MOD5_SRC, AN_MOD5_DST, AN_MOD5_AMT, AN_MOD6_SRC, AN_MOD6_DST, AN_MOD6_AMT,
    AN_SYNC, AN_RING, AN_DRIVE, AN_DRIVE_TYPE,
    AN_COUNT
};
#define AN_MOD_SLOTS 6
#define AN_MOD_SRC(i) (AN_MOD1_SRC + 3 * (i))
#define AN_MOD_DST(i) (AN_MOD1_DST + 3 * (i))
#define AN_MOD_AMT(i) (AN_MOD1_AMT + 3 * (i))
/* the matrix's sources and destinations (stored as these numbers, not spread over 0..127) */
enum { AN_MS_OFF, AN_MS_LFO1, AN_MS_LFO2, AN_MS_FENV, AN_MS_AENV, AN_MS_VEL, AN_MS_KEY, AN_MS_WHEEL, AN_MS_TOUCH,
       AN_MS_RANDOM, AN_MS_BEND, AN_MS_FIXED, AN_MS_PAD_X, AN_MS_PAD_Y, AN_MS_COUNT };
enum { AN_MD_OFF, AN_MD_PITCH, AN_MD_OSC2, AN_MD_PW, AN_MD_MIX, AN_MD_CUTOFF, AN_MD_RESO, AN_MD_LEVEL, AN_MD_NOISE,
       AN_MD_SUB, AN_MD_LFO2_RATE, AN_MD_FENV, AN_MD_DRIVE, AN_MD_RING, AN_MD_COUNT };

const char *an_param_name(int p);
uint8_t an_param_initial(int p);        /* Amber's starting sound */
/* what setting p means in the sound with settings raw: "1.2 kHz", "40 ms", "Ladder 24" (as Amber shows it) */
void an_param_text(int p, const uint8_t *raw, char *b, int cap);

/* ------------------------------------------------------------ an analogue sound in FM_VOICE_SIZE bytes */
#define AN_NAME_OFF 96                  /* 16 characters (Amber's), after the settings */
#define AN_NAME_LEN 16
#define AN_MARK_OFF 155                 /* "AN" and a version: where an FM sound keeps its waves (0..7) */
bool an_patch_is(const uint8_t *patch);
/* Make one: the settings (AN_COUNT bytes) and a name; size is the space (FM_VOICE_SIZE). */
void an_patch_make(uint8_t *patch, size_t size, const uint8_t raw[AN_COUNT], const char *name);
void an_patch_name(const uint8_t *patch, char *out, int cap);
void an_patch_describe(const uint8_t *patch, char *out, int cap);   /* "Saw + Pulse   Ladder 24   Mono" */

/* ------------------------------------------------------------ playing */
/* Sienna's sound controls (synth.h's macros), as they bend an analogue sound */
typedef struct {
    float bright_oct;                   /* the cutoff moved, octaves */
    float attack_mul, decay_mul, release_mul;   /* the envelopes' times, multiplied */
    float velocity_mul;                 /* velocity's effect, multiplied (1: the sound's own) */
    float detune_cents;                 /* osc 2 a little further from osc 1 */
} an_macros_t;

/* One sound, worked out from its settings and the macros, ready to play (an_prepare). Only read
 * while voices render. */
typedef struct {
    const uint8_t *raw;                 /* its settings (the patch's first AN_COUNT bytes) */
    float a_inc, a_dcoef, a_s, a_rcoef; /* the amp envelope (per sample) */
    float f_inc, f_dcoef, f_s, f_rcoef; /* the filter envelope (per block) */
    int w1, w2, ftype, mode, uni, lfo_shape, lfo2_shape;
    float pw, pwm, sub, noise, kl, k, reso, mixm, l1, l2;
    float cutoff, fenv, keytrack, detune_ratio, lfo_hz, lfo_filt, glide_coef, gain;
    float bend_semis, vib_max, vel_amp, vel_oct;
    float wheel_filt, wheel_wah, at_vib, at_filt, at_wah;
    float uni_semis;
    float lfo2_hz, lfo2_fade_inv;
    bool lfo2_key, sync, drive_hard;
    float ring, drive;
    int nmod;
    uint8_t mod_src[6], mod_dst[6];
    float mod_amt[6];
} an_sound_t;

void an_init(float sample_rate);
void an_prepare(an_sound_t *s, const uint8_t *patch, const an_macros_t *m);

/* A part's own playing state: LFO 1, the free-running LFO 2, the keys held (mono), the last pitch
 * (glide), and the controls it hears. */
typedef struct {
    float lfo_ph, lfo_sh, lfo2_ph, lfo2_sh, lfo2_prev, last_pitch, vib_ph;
    uint32_t lfo_rand, lfo2_rand;
    uint8_t held[16], held_vel[16];
    int nheld;
    int8_t stack[8];                    /* mono and legato: the voices of the stack (synth.c's numbers), -1 none */
    float wheel, press, bend;           /* the mod wheel 0..1, channel pressure 0..1, bend -1..1 */
} an_part_t;
void an_part_reset(an_part_t *p);

/* What every voice of a part hears in one block: worked out once (an_part_block), before the voices
 * render, so voices on either core read the same. */
typedef struct {
    float lfo, pitch_mod, lfo_oct, pw, wheel, press, bend;
    bool touch;
} an_ctrl_t;
/* vib_semis: Sienna's Vibrato macro (semitones), at the sound's LFO rate times vib_speed */
void an_part_block(an_part_t *p, const an_sound_t *s, float vib_semis, float vib_speed, an_ctrl_t *out);

typedef struct {
    const uint8_t *patch;               /* the sound's bytes (which slot) */
    const an_sound_t *s;
    uint8_t note;
    bool gate;                          /* key down */
    float vel_gain, vel_oct, velx, press, rnd;
    float pitch, det;
    float ph1, ph2, phs;
    float ic1, ic2, ic3, ic4;
    uint32_t nz;
    int amp_stage, flt_stage;
    float amp, flt;
    float lfo2_ph, lfo2_sh, lfo2_prev, lfo2_age;
    uint32_t lfo2_rand;
    float mgain, o2_held, o2_dc;
} an_voice_t;

void an_voice_init(an_voice_t *v, int index);           /* once: its phases spread, its noise its own */
bool an_voice_active(const an_voice_t *v);
/* Start (or take over) a voice. det: its unison offset (semitones); gain: the unison's share; retrig:
 * the envelopes start again (legato: not); poly: in poly, a glide starts from the part's last note */
void an_voice_start(an_voice_t *v, const uint8_t *patch, const an_sound_t *s, an_part_t *p,
                    int note, int vel, float det, float gain, bool retrig);
void an_voice_release(an_voice_t *v);
void an_voice_stop(an_voice_t *v);                       /* silent at once */
/* Add AN_BLOCK samples into out. False once it has finished. */
bool an_voice_render(an_voice_t *v, const an_ctrl_t *c, float *out);
/* the unison stack's k-th offset and share */
float an_uni_det(const an_sound_t *s, int k);
float an_uni_gain(const an_sound_t *s);
enum { AN_POLY, AN_MONO, AN_LEGATO };

/* ------------------------------------------------------------ the built-in sounds (Amber 16's) */
int an_factory_count(void);
void an_factory_get(int i, uint8_t *patch, size_t size);   /* as an analogue patch */

/* ------------------------------------------------------------ Amber 16's backup files
 * Amber 16 backs its patches up to a text file on its card (synth/patches.txt): a "# Amber 16 patches"
 * line first, then a "[slot N]" section for each patch, "name = ..." and "cutoff = 66" and so on,
 * 0-127. A setting left out is the slot's factory sound's (or the starting sound's), as when Amber
 * restores it; sections that aren't patches (performances, patterns) are passed over. */
#include <stdio.h>
bool an_backup_is(FILE *f);                 /* its first line says it's one (reads from the start) */
/* Read the patches in the order they're in the file: skip the first `skip`, then up to `max` into
 * out (each FM_VOICE_SIZE bytes, an analogue patch). Returns how many patches the file holds in all. */
int an_backup_read(FILE *f, int skip, int max, uint8_t (*out)[161], int *got);
/* Write n analogue patches as a backup, slots 1..n, every setting given. False if writing failed. */
bool an_backup_write(FILE *f, const uint8_t (*patches)[161], int n);
