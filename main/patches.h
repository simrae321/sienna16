/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The built-in sounds (step 2), so there's something to play before patch banks can be loaded
 * from the card (step 3). All are original to this project, made in the DX7's voice format.
 */
#pragma once
#include <stdint.h>

int patches_count(void);
void patches_get(int i, uint8_t *voice);        /* FM_VOICE_SIZE bytes */
