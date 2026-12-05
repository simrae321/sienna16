/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The string engine: plucked, picked, struck and bowed strings, a third kind of sound for any part
 * (after FM and analogue). Plain C, so it can be tested on a PC.
 *
 * Each voice is a string made the Karplus-Strong way: a delay line one period of the note long, fed
 * back on itself through a gentle low-pass, so whatever is put into it rings at the note and its
 * harmonics, the high ones dying away first, as a real string's do. The period is read between samples
 * (a 4-point Lagrange interpolation), so the tuning is exact, and the pitch can bend and wobble.
 *   - the excitation: what starts the string. Pluck: a burst of noise (a finger). Pick: the string
 *     pulled into a triangle and let go (a plectrum). Hammer: a short bump (a dulcimer or a piano's
 *     hammer). Bow: noise fed in for as long as the key is held, so the note sustains.
 *     Each is softened by Brightness (and velocity), and shaped by where the string is played:
 *     near the end bright and twangy, near the middle hollow and round.
 *   - the string: Decay (how long it rings, shorter up the keyboard), Damping (how fast its high
 *     harmonics die, against its low ones) and Release (how fast it stops once the key is up).
 *   - courses: a second string with each note, a little out of tune (a mandolin's pairs) or an
 *     octave up (a 12-string guitar's).
 *   - the body: two resonances (a guitar's or a violin's box) mixed in.
 *
 * A strings sound travels through Sienna in the same FM_VOICE_SIZE bytes as the others, with its own
 * mark (pk_patch_is). The delay lines are in PSRAM: 16 KB a voice, read a sample at a time.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "analog.h"                     /* an_macros_t: the sound controls, as the other engines get them */

#define PK_BLOCK 32                     /* samples a voice renders at a time (FM_BLOCK's size) */
#define PK_VOICES 16                    /* voices with lines of their own (synth.h's SYNTH_VOICES) */
#define PK_LINE 2048                    /* each string's delay line, samples: down to about C1 */

/* The settings, each 0..127 */
enum {
    PK_EXCITE,                          /* Pluck, Pick, Hammer, Bow (in four bands of 32) */
    PK_BRIGHT,                          /* the excitation, softened: 200 Hz .. 25 kHz */
    PK_POSITION,                        /* where it's played: the end (3 %) .. the middle (50 %) */
    PK_DECAY,                           /* how long it rings at middle C: 0.2 .. 25 s */
    PK_DAMP,                            /* the high harmonics dying faster: none .. a lot */
    PK_RELEASE,                         /* once the key is up: 30 ms .. 4 s */
    PK_BODY,                            /* the body's resonances, mixed in */
    PK_BODY_SIZE,                       /* their pitch: a big body (90 Hz) .. a small one (500 Hz) */
    PK_COURSES,                         /* Single, Double (detuned), Octave (in three bands) */
    PK_DETUNE,                          /* the second string, out of tune: 0 .. 20 cents */
    PK_ATTACK,                          /* Bow: how long it takes to speak, 5 ms .. 2.5 s */
    PK_VELOCITY,                        /* how much velocity changes the level and the brightness */
    PK_LEVEL,
    PK_COUNT
};
enum { PK_PLUCK, PK_PICK, PK_HAMMER, PK_BOW, PK_EXCITES };
enum { PK_SINGLE, PK_DOUBLE, PK_OCTAVE, PK_COURSE_KINDS };

const char *pk_param_name(int p);
/* what setting p means in the sound with settings raw: "Pick", "1.2 kHz", "15 %" */
void pk_param_text(int p, const uint8_t *raw, char *b, int cap);
int pk_excite_of(const uint8_t *raw);
int pk_courses_of(const uint8_t *raw);

/* ------------------------------------------------------------ a strings sound in FM_VOICE_SIZE bytes */
#define PK_NAME_OFF 96                  /* 16 characters, as an analogue sound's */
#define PK_NAME_LEN 16
#define PK_MARK_OFF 155                 /* "PK" and a version: where an FM sound keeps its waves */
bool pk_patch_is(const uint8_t *patch);
void pk_patch_make(uint8_t *patch, size_t size, const uint8_t raw[PK_COUNT], const char *name);
void pk_patch_name(const uint8_t *patch, char *out, int cap);
void pk_patch_describe(const uint8_t *patch, char *out, int cap);   /* "Strings   Pick   Octave   Body" */

int pk_factory_count(void);
void pk_factory_get(int i, uint8_t *patch, size_t size);
void pk_init_sound(uint8_t *patch, size_t size);           /* a plain picked string, "Init": the editor's start */

/* ------------------------------------------------------------ the user's strings sounds on the card
 * A text file, a section a sound, every setting by name (0..127):
 *   # Sienna 16 strings sounds
 *   [sound 1]
 *   name = Nylon Guitar
 *   excite = 40
 *   ...
 * A setting left out takes the Init sound's; one not known is passed over. */
#include <stdio.h>
#define PK_FILE_HEADER "# Sienna 16 strings sounds"
bool pk_file_is(FILE *f);                                  /* its first line says so (reads from the start) */
/* Read the sounds in file order: skip the first `skip`, then up to `max` into out (161 bytes each).
 * Returns how many the file holds in all. */
int pk_file_read(FILE *f, int skip, int max, uint8_t (*out)[161], int *got);
bool pk_file_write(FILE *f, const uint8_t (*patches)[161], int n);   /* false if writing failed */

/* ------------------------------------------------------------ playing */
/* One sound, worked out from its settings and the macros, ready to play (pk_prepare). */
typedef struct {
    const uint8_t *raw;
    int excite, courses;
    float bright_hz, beta, t60, damp, t60_rel, body, b1[5], b2[5];
    float detune_ratio, second_ratio, second_gain, attack_inc, vel_s, gain;
} pk_sound_t;

void pk_init(float sample_rate);
void pk_prepare(pk_sound_t *s, const uint8_t *patch, const an_macros_t *m);

/* A part's playing state: its vibrato, and the controls it hears */
typedef struct {
    float vib_ph;
    float wheel, bend;                  /* the mod wheel 0..1, bend -1..1 */
} pk_part_t;
void pk_part_reset(pk_part_t *p);

/* What every voice of a part hears in one block (pk_part_block, before the voices render) */
typedef struct { float ratio; } pk_ctrl_t;
/* vib_semis: Sienna's Vibrato macro (semitones; the wheel adds more), at 5 Hz times vib_speed */
void pk_part_block(pk_part_t *p, float vib_semis, float vib_speed, pk_ctrl_t *out);

typedef struct {
    float *line;                        /* PK_LINE samples (PSRAM) */
    uint32_t w;                         /* where the next sample goes */
    float prev;                         /* the loop's last sample (its low-pass's) */
} pk_string_t;

typedef struct {
    const uint8_t *patch;               /* the sound's bytes (which slot) */
    const pk_sound_t *s;
    uint8_t note;
    bool gate, on;                      /* key down; sounding */
    int strings;                        /* 1 or 2 */
    pk_string_t st[2];
    float vel_gain, bow, bow_lp;        /* Bow: its level now, and its noise's low-pass */
    float bz[4];                        /* the body's two filters' states */
    uint32_t nz;
    int quiet;                          /* blocks in a row that were silent */
} pk_voice_t;

void pk_voice_init(pk_voice_t *v, int index);           /* once: its own lines, its own noise */
bool pk_voice_active(const pk_voice_t *v);
void pk_voice_start(pk_voice_t *v, const uint8_t *patch, const pk_sound_t *s, int note, int vel);
void pk_voice_release(pk_voice_t *v);
void pk_voice_stop(pk_voice_t *v);                       /* silent at once */
/* Write PK_BLOCK samples into out (what was there is replaced). False once it has finished. */
bool pk_voice_render(pk_voice_t *v, const pk_ctrl_t *c, float *out);
