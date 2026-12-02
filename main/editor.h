/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The patch editor (step 6): a full-screen page over the main one.
 *
 *   Left:  the algorithm, drawn; tap an operator to edit it. The algorithm and feedback steppers.
 *   Right: tabs: Operator (frequency, level, sensitivities, the envelope to drag, level scaling),
 *          Pitch EG (dragged the same way), LFO and Voice (transpose, key sync, name).
 *   Top:   the name, Compare (the voice as it was), Revert, Save (to a slot of the user bank) and Done.
 *
 * Every change is heard at once, on held notes too (synth_edit). The voice being edited is the
 * caller's: it's changed in place, and the caller is told when the page closes and when it's saved.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    void (*closed)(bool changed);                   /* the page has gone; changed: the voice differs from before */
    void (*saved)(const char *path, int slot);      /* saved into a bank file (the caller rescans and shows it) */
} editor_hooks_t;

/* voice: FM_VOICE_SIZE bytes, the voice playing now (edited in place). */
void editor_open(uint8_t *voice, const editor_hooks_t *hooks);
bool editor_is_open(void);
void editor_tick(void);                             /* from the screen's refresh: retries handing over a whole voice */
