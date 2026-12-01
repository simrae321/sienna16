/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * USB host start-up, for the MIDI keyboard (usb_midi).
 */
#pragma once
#include "esp_err.h"

/* Installs the USB host library on the high-speed port and starts the task
 * that services it. Blocks until the host is installed. Call once, before
 * usb_midi_start(). */
esp_err_t usb_core_start(void);
