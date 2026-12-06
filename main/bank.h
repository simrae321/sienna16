/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The patch banks to choose from (step 3). Bank 0 is the built-in sounds, bank 1 the built-in analogue
 * sounds (Amber 16's), bank 2 the built-in strings sounds (pluck.h); after them come the banks
 * on the microSD card, sorted by name, from .syx files at the top of the card, in /sienna, and in
 * folders inside /sienna (one level down):
 *   - a .syx file holding a 32-voice bank is a bank, named after the file ("Brass/ROM2A");
 *   - the .syx files of single voices in a folder make one bank together, named after the folder
 *     ("Organ"), their voices sorted by file name; 32 to a bank, so a folder of more makes
 *     "Organ (1)", "Organ (2)" and so on. Single voices directly in /sienna are "Single voices", and
 *     at the top of the card, "Card";
 *   - Amber 16's backup of its analogue sounds (analog.h): synth/patches.txt, where Amber 16 makes it
 *     (so Amber's card works here), named "Amber 16"; and any such .txt file in /sienna or its
 *     folders, named after the file. 32 patches to a bank, like a folder.
 *
 * The card stays mounted once a scan has found it, so moving between banks is quick. If a read
 * fails (the card taken out and put back, say), the card is mounted again and the read tried once
 * more. All of this runs on the screen's task.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "fm.h"
#include "syx.h"

#define BANK_MAX_FILES 1000

typedef struct {
    int voices;                                     /* 0: couldn't be read */
    uint8_t voice[SYX_BANK_VOICES][FM_VOICE_SIZE];
    syx_result_t info;
    char problem[64];                               /* why it couldn't be read, or a warning */
} bank_t;

/* Look at the card again. Returns the number of .syx files (0 with msg saying why, if no card). */
int bank_scan(char *msg, int cap);
int bank_count(void);                               /* the built-in banks, and the files */
bool bank_card(char *msg, int cap);                 /* the card mounted (it stays so): false, and why, if not */
#define BANK_ANALOGUE 1                             /* the built-in analogue sounds (Amber 16's, analog.h) */
#define BANK_ANALOGUE_PATH "*analogue"              /* how it's remembered (no file has a name like it) */
#define BANK_STRINGS 2                              /* the built-in strings sounds (pluck.h) */
#define BANK_STRINGS_PATH "*strings"
#define BANK_BUILT_IN 3                             /* the banks before the card's */
const char *bank_name(int i);                       /* "Built-in", or the file's name without .syx */
const char *bank_path(int i);                       /* the file's path on the card, "" for the built-in */
int bank_find(const char *path);                    /* by path; -1 if it's not there now */
bool bank_load(int i, bank_t *out);                 /* false: out->problem says why */

/* The user bank (step 6, the editor): a normal 32-voice .syx file, so it opens elsewhere too. */
#define BANK_USER_PATH "sienna/User.syx"
/* Read the bank at a path (from the top of the card). False, with out->problem, if it can't be read. */
bool bank_read_path(const char *path, bank_t *out);
/* Put one voice into slot 0..31 of the bank at path, keeping the rest. A missing file starts as 32
 * INIT VOICEs. Written to a new file first, then swapped in, so a failed write leaves the old one. */
bool bank_save_voice(const char *path, int slot, const uint8_t *voice, char *msg, int cap);

/* The user's analogue sounds (the analogue editor): 32 slots in a backup file of Amber 16's kind
 * (analog.h), so Amber 16 can read it too. A missing file starts as 32 "Init" sounds. */
#define BANK_ANALOGUE_USER_PATH "sienna/User analogue.txt"
bool bank_read_analogue(const char *path, bank_t *out);
bool bank_save_analogue(const char *path, int slot, const uint8_t *voice, char *msg, int cap);
/* The user's strings sounds (the strings editor): 32 slots in a text file of sounds (pluck.h) */
#define BANK_STRINGS_USER_PATH "sienna/User strings.txt"
bool bank_read_strings(const char *path, bank_t *out);
bool bank_save_strings(const char *path, int slot, const uint8_t *voice, char *msg, int cap);
