/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * Performances: a whole set-up kept under a name, to come back in one go. Each keeps
 *   - the three parts' sounds: each by its bank's path, its place and its name (so a sound that has
 *     moved in its bank is still found by name);
 *   - every setting (synth.h's: the sound controls, the effects, the parts' and drums' levels, the
 *     arpeggiator, the click guard);
 *   - the three parts' filters, the chord memory, and the tempo.
 * 32 of them, in a text file on the card, sienna/Performances.txt, a section each:
 *   # Sienna 16 performances
 *   [performance 1]
 *   name = Jazz Trio
 *   keys = *built-in 1 TINE PIANO
 *   reverb_level = 60
 *   filter_keys = 0 70 30 100 0 70 40 60 64 64
 *   chord = on 0 4 7
 *   tempo = 96
 *   ...
 * A setting left out stays as it is when the performance comes back. Plain C, the screen's task.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "synth.h"
#include "filter.h"
#include "chordmem.h"

#define PERF_PATH "sienna/Performances.txt"
#define PERF_SLOTS 32
#define PERF_NAME_LEN 16

typedef struct {
    char bank[192];                             /* bank_path(); "" for the built-in sounds */
    int slot;                                   /* 0-based */
    char name[20];                              /* the sound's */
} perf_part_t;

typedef struct {
    bool used;
    char name[PERF_NAME_LEN + 1];
    perf_part_t part[SYNTH_PARTS];
    bool has_part[SYNTH_PARTS];
    uint8_t set[SET_COUNT];
    bool has_set[SET_COUNT];
    uint8_t filt[SYNTH_PARTS][FP_COUNT];
    bool has_filt[SYNTH_PARTS];
    int8_t chord[CHORDMEM_MAX];
    int chord_n;                                /* 0: none (or not given) */
    bool chord_on, has_chord;
    float tempo;                                /* 0: not given */
} perf_t;

const char *perf_set_key(int set_id);           /* a setting's name in the file */

bool perf_load(void);                           /* the file read (again); false if not there (all empty) */
const perf_t *perf_get(int slot);               /* (never NULL) */
/* take the settings, filters, chord and tempo as they are now into p (the parts: the screen's to fill) */
void perf_capture(perf_t *p);
/* put back the settings, filters, chord and tempo (the parts: the screen's to put back) */
void perf_apply(const perf_t *p);
bool perf_store(int slot, const perf_t *p, char *msg, int cap);     /* into the file */
bool perf_rename(int slot, const char *name, char *msg, int cap);
bool perf_clear(int slot, char *msg, int cap);
