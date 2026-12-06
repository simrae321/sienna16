/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The loop on the card: saved as a Standard MIDI File (smf.h) in sienna/Loops, named by the player,
 * and any .mid file there (Sienna's, or a DAW's) read back into the loop recorder, with its bars,
 * beats and tempo. The screen's task.
 */
#pragma once
#include <stdbool.h>

#define LOOPS_DIR "sienna/Loops"
#define LOOPFILE_MAX 200                        /* files listed */
#define LOOPFILE_NAME 48

bool loopfile_save(const char *name, char *msg, int cap);       /* the loop as it is now */
int loopfile_list(char (*names)[LOOPFILE_NAME], int max);       /* the .mid files, sorted; their names without .mid */
bool loopfile_load(const char *name, char *msg, int cap);       /* into the loop recorder (stopping it) */
bool loopfile_exists(const char *name);
