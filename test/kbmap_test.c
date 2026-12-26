/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the MPK Mini Play mk3's knobs (kbmap.c): each layout to the KeyLab CCs of the settings
 * wanted (the main screen's: synth.c s_def; the Analogue editor's: analog_ui.c KNOB_CC, FADER_CC):
 *   cc -O2 -I../main kbmap_test.c ../main/kbmap.c -o kbmap_test && ./kbmap_test */
#include "kbmap.h"
#include <stdio.h>

static int fails;
static void check(bool ok, const char *what) { if (!ok) { printf("FAIL: %s\n", what); fails++; } }

static int mapped(int cc)
{
    midi_msg_t m = { .cable = 0, .status = 0xB0, .d1 = (uint8_t)cc, .d2 = 64 };
    kbmap_msg(&m);
    return m.d1;
}

int main(void)
{
    check(kbmap_select("MPK mini Play mk3"), "the MPK Mini Play mk3 is known");
    /* the main screen: Brightness, Attack, Decay, Release; Vibrato, Chorus, Delay level, Reverb level */
    kbmap_layout(KB_MAIN);
    static const int want[8] = { 74, 71, 18, 76, 77, 73, 79, 81 };
    for (int k = 0; k < 8; k++) check(mapped(70 + k) == want[k], "the main screen's layout");
    /* the Analogue editor: the KeyLab's knobs 1, 2, 3, 8 (Cutoff, Resonance, Filter env, LFO > filter)
     * and faders 1-4 (the amp envelope), as analog_ui.c has them */
    kbmap_layout(KB_ANALOG);
    static const int an[8] = { 74, 71, 76, 16, 73, 75, 79, 72 };
    for (int k = 0; k < 8; k++) check(mapped(70 + k) == an[k], "the Analogue editor's layout");
    /* passing through: other CCs, notes, the KeyLab, unplugged */
    check(mapped(1) == 1 && mapped(64) == 64 && mapped(78) == 78, "other CCs pass through");
    midi_msg_t n = { .status = 0x90, .d1 = 72, .d2 = 100 };
    kbmap_msg(&n);
    check(n.d1 == 72, "notes pass through");
    check(!kbmap_select("KeyLab Essential 49 mk3") && mapped(71) == 71 && mapped(74) == 74, "the KeyLab as it is");
    check(kbmap_select("MPK MINI PLAY") && !kbmap_select("") && !kbmap_select("MPK mini 3"), "names: any case; others not");
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
