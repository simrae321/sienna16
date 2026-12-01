/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * The sound output: the same sound to two places at once.
 *   - the 7B's own ES8311 codec, to its speaker connector (16-bit);
 *   - a PCM5102A DAC board on the P3 header: 32-bit I2S, no master clock (its SCK pin
 *     to ground, so it makes its own). Nothing breaks if it isn't connected.
 *
 * PCM5102A board (GY-PCM5102)  ->  7B header P3 (PH2.0, 12 pins)
 *   VIN  -> pin 12  3.3 V
 *   GND  -> pin 11  ground (check it with a meter first)
 *   BCK  -> pin 6   GPIO28
 *   LCK  -> pin 5   GPIO29
 *   DIN  -> pin 4   GPIO30
 *   SCK  -> ground on the DAC board itself
 *   Back of the board: FLT and DEMP low, XSMT high (not muted), FMT low (I2S).
 *
 * 48 kHz. The synth is asked for 64 frames (1.3 ms) at a time, and only 3 such blocks wait in the
 * I2S queue, so a key is heard about 4 ms after its message arrives. The audio task runs on the
 * second core at high priority. (The BSP's own set-up queues about 30 ms: too slow for playing.)
 */
#pragma once
#include <stdbool.h>

#define AUDIO_RATE    48000
#define AUDIO_BLOCK   64
#define AUDIO_BLOCKS  3

#define DAC_PIN_BCK   28
#define DAC_PIN_LCK   29
#define DAC_PIN_DIN   30

bool audio_out_start(void);
void audio_out_volume(int percent);       /* the codec's output level, 0-100 */

typedef struct {
    float load;                           /* share of the time spent working out the sound, 0..1 */
    float load_peak;                      /* the highest block since the last call */
    unsigned long blocks;
    unsigned long late;                   /* blocks the I2S queue ran dry before (should stay 0) */
    float latency_ms;                     /* the output queue's length */
} audio_stats_t;

void audio_out_stats(audio_stats_t *out);

/* the DAC on the header: "PCM5102A", or "IQaudio DAC+ (PCM5122)" if one answered on I2C */
const char *audio_out_dac_name(void);
