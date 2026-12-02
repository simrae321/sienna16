/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The microSD card, mounted only while it's being used, so it can come and go.
 * Never formats a card: a card it can't read is left alone. */
#pragma once
#include <stdbool.h>

#ifndef SD_ROOT                         /* the PC tests use a folder of their own */
#define SD_ROOT "/sdcard"
#endif
#define SD_DIR  SD_ROOT "/sienna"

bool sd_mount(char *msg, int cap);      /* false: msg says why ("No card", ...) */
void sd_unmount(void);                 /* each mount, one unmount: the card goes when the last user is done */
