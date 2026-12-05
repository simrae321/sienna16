/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * Step pattern sets: the step sequencer's 8 patterns (steps.h) kept together under a name, 32 sets in
 * a text file on the card, sienna/Step patterns.txt, a section each:
 *   # Sienna 16 step pattern sets
 *   [set 1]
 *   name = Funk
 *   p1 = 16 50 58                    (length, note length %, swing %)
 *   p1_notes = A1a A1 A2a - G1t ...  (16 steps: a note, "a" accented, "t" tied; "-" a rest)
 *   p1_drums = 0011 0000 ...         (16 steps: which drums, a bit each, in hex)
 *   p1_accents = 0001 0000 ...       (... and which of those are accented)
 *   p2 = ...
 * A pattern left out comes back empty. Plain C, the screen's task.
 */
#pragma once
#include <stdbool.h>
#include "steps.h"

#define PATSET_PATH "sienna/Step patterns.txt"
#define PATSET_SLOTS 32
#define PATSET_NAME_LEN 16

typedef struct {
    bool used;
    char name[PATSET_NAME_LEN + 1];
    pattern_t p[STEPS_PATTERNS];
} patset_t;

bool patset_load(void);                         /* the file read (again); false if not there */
const patset_t *patset_get(int slot);           /* (never NULL) */
void patset_apply(int slot);                    /* its patterns in place of the sequencer's */
bool patset_store(int slot, const char *name, char *msg, int cap);   /* the sequencer's patterns as they are now */
bool patset_rename(int slot, const char *name, char *msg, int cap);
bool patset_clear(int slot, char *msg, int cap);
/* a step's note as the file writes it ("C#3", "A1"), and read back (-1 if it isn't one) */
void patset_note_name(int note, char *b, int cap);
int patset_note_parse(const char *s, const char **end);
