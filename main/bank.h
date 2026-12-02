/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The patch banks to choose from (step 3). Bank 0 is the built-in sounds; after it come the .syx
 * files on the microSD card, sorted by name: those at the top of the card, in /sienna, and in
 * folders inside /sienna (one level down).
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
int bank_count(void);                               /* the built-in bank, and the files */
const char *bank_name(int i);                       /* "Built-in", or the file's name without .syx */
const char *bank_path(int i);                       /* the file's path on the card, "" for the built-in */
int bank_find(const char *path);                    /* by path; -1 if it's not there now */
bool bank_load(int i, bank_t *out);                 /* false: out->problem says why */
