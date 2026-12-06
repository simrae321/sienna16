/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * Effects kept with a sound: the Sound & Effects page's settings (the sound controls, chorus, delay,
 * reverb, colour and motion; not the click guard, the parts' levels or the arpeggiator), and the
 * filter of the part it's on (filter.h), kept for one sound of one bank, so that choosing that sound
 * (on any part) brings them back, the filter to the part it's chosen on.
 *
 * They're kept in a text file on the card, sienna/Sound effects.txt, a section a sound, named by its
 * bank's path, its place and its name (so a bank changed since finds nothing for a different sound):
 *   # Sienna 16 sounds' effects
 *   [sienna/brass/ROM2A.syx 5 BRASS 1]
 *   brightness = 64
 *   reverb_type = 2
 *   ...
 * A setting left out stays as it is when the sound is chosen. The file is read once (sfx_load) and
 * written again whole on each change. Plain C, on the screen's task; testable on a PC.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "synth.h"
#include "filter.h"

#define SFX_PATH "sienna/Sound effects.txt"
#define SFX_MAX 256                             /* sounds with kept effects */

bool sfx_is_kept(int set_id);                   /* one of the settings kept with a sound */
const char *sfx_key(int set_id);                /* its name in the file ("reverb_level"), or NULL */

void sfx_load(void);                            /* (again) from the card */
/* bank: its path (bank_path(), "" for the built-in sounds); slot: 0-based; name: the sound's */
/* filt (may be NULL): the filter kept with it, if any (*has_filt) */
bool sfx_find(const char *bank, int slot, const char *name, uint8_t v[SET_COUNT], bool given[SET_COUNT],
              uint8_t filt[FP_COUNT], bool *has_filt);
bool sfx_keep(const char *bank, int slot, const char *name, const uint8_t v[SET_COUNT], const uint8_t filt[FP_COUNT],
              char *msg, int cap);
bool sfx_forget(const char *bank, int slot, const char *name, char *msg, int cap);
int sfx_count(void);
