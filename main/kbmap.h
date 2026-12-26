/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * Keyboards other than the KeyLab: their knobs turned into the KeyLab's CCs, so each knob sets the
 * setting wanted (the synth and the pages know their settings by the KeyLab's CCs).
 *
 * Akai MPK Mini Play mk3: four knobs in two banks. Out of the box they work its own sounds and send
 * General MIDI controllers: Bank A CC 74 (filter), 71 (resonance), 91 (reverb), 93 (chorus); Bank B
 * CC 73 (attack), 72 (release), then its EQ low and high as NRPN 55/0 and 55/3 (CC 99 55, CC 98 0 or
 * 3, then the value on CC 6, data entry), as the user's keyboard showed (26 Dec).
 *
 * Two layouts, chosen by the screen (kbmap_layout):
 *   KB_MAIN, everywhere but the Analogue editor (the sound's settings on the main screen):
 *     Bank A: Brightness, Attack, Decay, Release
 *     Bank B: Vibrato, Chorus, Delay level, Reverb level
 *     (the KeyLab's knobs 1, 2, 6, 3 and knob 4, faders 1, 3, 6; on the FM editor, Filter and Strings
 *     pages, whatever those do there)
 *   KB_ANALOG, while the Analogue editor is open (as on Amber 16):
 *     Bank A: Cutoff, Resonance, Filter env, LFO > filter
 *     Bank B: Amp attack, Amp decay, Amp sustain, Amp release
 * Everything else (notes, pads, the joystick, other CCs) passes through as it is.
 */
#pragma once
#include <stdbool.h>
#include "midi.h"

enum { KB_MAIN, KB_ANALOG };

/* The keyboard plugged in, by the product name it reports ("" when unplugged). True if it has a map. */
bool kbmap_select(const char *product);

/* Which layout (KB_MAIN, KB_ANALOG): from the screen, as pages open and close. */
void kbmap_layout(int layout);

/* Change a message from the keyboard in place, by the map chosen. */
void kbmap_msg(midi_msg_t *m);
