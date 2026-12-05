/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * DX7 SysEx files (.syx): patch banks and single voices (step 3). Plain C, tested on a PC.
 *
 * Read:
 *   - a 32-voice bank: F0 43 0n 09 20 00, 4096 bytes (32 packed voices of 128), a checksum, F7;
 *   - the same 4096 bytes on their own, with no SysEx wrapping (some collections are like that);
 *   - a single voice: F0 43 0n 00 01 1B, 155 bytes (unpacked), a checksum, F7.
 * The header may come after other bytes (a few files start with something else). A wrong checksum
 * is reported but the voices are loaded anyway, as many banks in circulation have one.
 *
 * Every value is masked and kept within its range on the way in, so a damaged or odd file can't
 * make the engine misbehave.
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "fm.h"

#define SYX_BANK_VOICES  32
#define SYX_PACKED_SIZE  128
#define SYX_BANK_DATA    (SYX_BANK_VOICES * SYX_PACKED_SIZE)    /* 4096 */
#define SYX_BANK_FILE    (6 + SYX_BANK_DATA + 2)                /* 4104 */

typedef enum {
    SYX_BAD = 0,            /* not a DX7 bank or voice */
    SYX_BANK,               /* 32 voices */
    SYX_VOICE,              /* one */
} syx_kind_t;

typedef struct {
    syx_kind_t kind;
    int voices;             /* how many were read into the caller's array */
    bool checksum_ok;       /* false: loaded anyway */
    bool wrapped;           /* false: a bare 4096-byte bank */
} syx_result_t;

/* Read a file's bytes into up to max voices (FM_VOICE_SIZE bytes each). */
syx_result_t syx_parse(const uint8_t *data, size_t len, uint8_t (*voices)[FM_VOICE_SIZE], int max);

/* One packed voice (128 bytes, as in a bank) to the engine's voice (FM_VOICE_SIZE bytes), and back. The
 * operators' waves (fm.h) ride in the packed voice's spare bits, marked, so other banks read as sines. */
void syx_unpack(const uint8_t *packed, uint8_t *voice);
void syx_pack(const uint8_t *voice, uint8_t *packed);
/* Keep each of a voice's values within its range (and the name printable). */
void syx_sanitise(uint8_t *voice);
/* A whole 4104-byte bank file from 32 voices (for the tests, and for saving later). */
void syx_make_bank(const uint8_t (*voices)[FM_VOICE_SIZE], uint8_t *out);
