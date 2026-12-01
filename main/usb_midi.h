/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * A USB MIDI keyboard on the board's USB-A port (USB MIDI 1.0 class: almost every keyboard,
 * including the Arturia KeyLab Essential mk3). Plug it in or out at any time.
 *
 * Every channel message (notes, controls, wheels, pressure, program changes) is passed to the
 * function given to usb_midi_start(), on the USB task, as it arrives. SysEx and clock are ignored.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "midi.h"

typedef void (*usb_midi_cb_t)(const midi_msg_t *m, void *arg);

/* Start looking for a keyboard (after usb_core_start). */
void usb_midi_start(usb_midi_cb_t cb, void *arg);

/* What's plugged in, for the screen. */
typedef struct {
    bool connected;
    bool high_speed;          /* false: full speed (12 Mbit/s), as MIDI keyboards are */
    char name[48];            /* the product name it reports, e.g. "KeyLab Essential 49 mk3" */
    unsigned vid, pid;
    unsigned cables;          /* how many virtual MIDI ports it has (from its descriptors; 0 if unknown) */
    unsigned long packets;    /* USB-MIDI packets received since it was plugged in */
    unsigned long sysex[4];   /* SysEx messages received on ports 1-4 (not used yet, only counted) */
    char problem[64];         /* why a device plugged in isn't being used, "" if none */
} usb_midi_status_t;

void usb_midi_status(usb_midi_status_t *out);
