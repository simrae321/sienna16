/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* One MIDI message, as it arrives from the keyboard. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t cable;      /* the keyboard's virtual MIDI port (0 = the first; the KeyLab's DAW port is 1) */
    uint8_t status;     /* 0x80 note off ... 0xE0 pitch bend, with the channel in the low 4 bits */
    uint8_t d1, d2;     /* the data bytes (d2 is 0 for 2-byte messages) */
} midi_msg_t;

#define MIDI_NOTE_OFF     0x80
#define MIDI_NOTE_ON      0x90
#define MIDI_POLY_PRESS   0xA0
#define MIDI_CC           0xB0
#define MIDI_PROGRAM      0xC0
#define MIDI_CHAN_PRESS   0xD0
#define MIDI_BEND         0xE0
#define MIDI_CLOCK        0xF8                  /* real-time: 24 a beat */
#define MIDI_START        0xFA
#define MIDI_CONTINUE     0xFB
#define MIDI_STOP         0xFC

#define MIDI_TYPE(m)      ((m)->status & 0xF0)
#define MIDI_CHAN(m)      ((m)->status & 0x0F)

/* A 4-byte USB-MIDI event packet (USB MIDI 1.0, section 4) as a message. False for packets that
 * aren't channel messages or clock (SysEx, empty padding...): those are ignored. */
static inline bool midi_from_usb(const uint8_t p[4], midi_msg_t *m)
{
    uint8_t cin = p[0] & 0x0F;
    if (cin == 0xF && (p[1] == MIDI_CLOCK || p[1] == MIDI_START || p[1] == MIDI_CONTINUE || p[1] == MIDI_STOP)) {
        m->cable = p[0] >> 4;                               /* a single-byte real-time message */
        m->status = p[1];
        m->d1 = m->d2 = 0;
        return true;
    }
    if (cin < 0x8 || cin > 0xE) return false;               /* only channel voice messages */
    if ((p[1] & 0xF0) != (cin << 4)) return false;          /* the status must match its code */
    m->cable = p[0] >> 4;
    m->status = p[1];
    m->d1 = p[2] & 0x7F;
    m->d2 = (cin == 0xC || cin == 0xD) ? 0 : (p[3] & 0x7F);
    return true;
}
