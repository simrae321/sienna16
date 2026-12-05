/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of the operators' waves (fm.h): each sounds as it should, they're saved in a bank and read
 * back, other banks' stray bits don't turn them on, and the half waves' DC is taken out:
 *   cc -O2 -I../main waves_test.c ../main/fm.c ../main/syx.c ../main/synth.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c -lm -o waves_test && ./waves_test */
#include "fm.h"
#include "syx.h"
#include "synth.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
    fm_init(48000);
    /* each wave at A4: the sine is pure; the others have the harmonics they should */
    static const char *names[8] = { "sine", "peaked", "half", "half peaked", "double", "dbl peaked", "dbl half", "dbl half pk" };
    double H[8][4], DC[8];
    for (int w = 0; w < 8; w++) {
        uint8_t p[FM_VOICE_SIZE];
        fm_init_voice(p);
        p[fm_op_wave(1)] = (uint8_t)w;
        fm_voice_t v;
        memset(&v, 0, sizeof(v));
        fm_voice_on(&v, p, 69, 100);
        static float buf[FM_BLOCK * 600];
        memset(buf, 0, sizeof(buf));                                   /* (render adds into it) */
        for (int b = 0; b < 600; b++) fm_voice_render(&v, buf + b * FM_BLOCK);
        const int start = FM_BLOCK * 300, n = 9600;                       /* 0.2 s, past the attack */
        double dc = 0;
        for (int i = 0; i < n; i++) dc += buf[start + i];
        DC[w] = dc / n;
        for (int k = 1; k <= 4; k++) {
            double re = 0, im = 0;
            for (int i = 0; i < n; i++) {
                double a = 2.0 * M_PI * k * 440.0 * (i + start) / 48000.0;
                re += buf[start + i] * cos(a);
                im += buf[start + i] * sin(a);
            }
            H[w][k - 1] = 2.0 * sqrt(re * re + im * im) / n;
        }
        printf("%-12s DC %+.3f  harmonics 1-4: %.3f %.3f %.3f %.3f\n", names[w], DC[w], H[w][0], H[w][1], H[w][2], H[w][3]);
    }
    CHECK(H[0][1] < 0.002 * H[0][0] && H[0][2] < 0.002 * H[0][0]);     /* sine: pure */
    CHECK(H[1][2] > 0.1 * H[1][0] && H[1][1] < 0.01 * H[1][0]);      /* peaked: odd harmonics (a 3rd), no 2nd */
    CHECK(H[2][1] > 0.3 * H[2][0] && fabs(DC[2]) > 0.1 * H[2][0]);  /* half: a strong 2nd, and DC */
    CHECK(H[3][1] > 0.3 * H[3][0] && fabs(DC[3]) > 0.1 * H[3][0]);
    CHECK(H[4][1] > H[4][0] && fabs(DC[4]) < 0.01 * H[4][1]);      /* double: mostly the octave, no DC */
    CHECK(H[6][1] > 0.3 * H[6][0] && fabs(DC[6]) > 0.05 * H[6][1]);  /* double half: DC */
    for (int w = 1; w < 8; w++) CHECK(H[w][0] + H[w][1] > 0.02);    /* every wave sounds */

    /* saved and read back: in a bank, the waves come back */
    uint8_t v[FM_VOICE_SIZE], back[FM_VOICE_SIZE], packed[SYX_PACKED_SIZE];
    fm_init_voice(v);
    for (int op = 1; op <= 6; op++) v[fm_op_wave(op)] = (uint8_t)(op + 1);
    syx_pack(v, packed);
    syx_unpack(packed, back);
    CHECK(!memcmp(v, back, FM_VOICE_SIZE));
    for (int i = 0; i < SYX_PACKED_SIZE; i++) CHECK(packed[i] < 128);    /* still 7-bit MIDI data */
    /* a voice that's all sines packs exactly as a DX7's (no mark, no stray bits) */
    fm_init_voice(v);
    syx_pack(v, packed);
    CHECK((packed[111] >> 4) == 0);
    for (int op = 0; op < 6; op++) CHECK((packed[op * 17 + 11] >> 4) == 0);
    /* another bank's stray bits in those places, without Sienna's mark: still all sines */
    for (int op = 0; op < 6; op++) packed[op * 17 + 11] |= 0x70;
    packed[111] |= 3 << 4;                                             /* (not the mark, 5) */
    syx_unpack(packed, back);
    for (int op = 1; op <= 6; op++) CHECK(back[fm_op_wave(op)] == 0);

    /* the synth: a half wave's DC doesn't reach the output; a sine patch has nothing taken away */
    synth_init(48000);
    synth_set(SET_WIDTH, 0); synth_set(SET_REV_LEVEL, 0); synth_set(SET_DLY_LEVEL, 0); synth_set(SET_CHORUS, 0);
    fm_init_voice(v);
    v[fm_op_wave(1)] = 2;                                              /* half sine */
    float L[64], R[64];
    while (!synth_set_patch(v)) synth_render(L, R, 64);
    synth_render(L, R, 64);
    midi_msg_t on = { 0, 0x90, 69, 100 }, off = { 0, 0x80, 69, 0 };
    synth_midi(&on);
    for (int b = 0; b < 750; b++) synth_render(L, R, 64);             /* a second: the high-pass settles */
    double mean = 0, pk = 0;
    for (int b = 0; b < 750; b++) {
        synth_render(L, R, 64);
        for (int i = 0; i < 64; i++) { mean += L[i]; if (fabs(L[i]) > pk) pk = fabs(L[i]); }
    }
    mean /= 750 * 64;
    printf("half sine through the synth: mean %.5f, peak %.3f\n", mean, pk);
    CHECK(fabs(mean) < 0.002 * pk);
    synth_midi(&off);
    float last = 0;
    for (int b = 0; b < 3000; b++) { synth_render(L, R, 64); last = L[63]; }
    printf("after the note: %g\n", last);
    CHECK(fabsf(last) < 1e-9f);                                               /* and silence is silence again */

    printf(fails ? "%d failed\n" : "all passed\n", fails);
    return fails != 0;
}
