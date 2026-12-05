/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* DX7 SysEx files: see syx.h. The packed layout is the DX7's published bulk-dump format. */
#include "syx.h"
#include <string.h>

static uint8_t lim(uint8_t v, uint8_t max) { v &= 0x7F; return v > max ? max : v; }

static const uint8_t s_op_max[FM_OP_SIZE] = {
    99, 99, 99, 99,  99, 99, 99, 99,        /* rates, levels */
    99, 99, 99, 3, 3,                       /* break point, depths, curves */
    7, 3, 7,                                /* rate scaling, AMS, KVS */
    99, 1, 31, 99, 14,                      /* level, mode, coarse, fine, detune */
};
static const uint8_t s_voice_max[FM_NAME - FM_PR1] = {
    99, 99, 99, 99,  99, 99, 99, 99,        /* pitch envelope */
    31, 7, 1,                               /* algorithm, feedback, key sync */
    99, 99, 99, 99, 1, 5, 7,                /* LFO: speed, delay, PMD, AMD, sync, wave, PMS */
    48,                                     /* transpose */
};

void syx_sanitise(uint8_t *v)
{
    for (int op = 0; op < FM_OPS; op++)
        for (int p = 0; p < FM_OP_SIZE; p++) v[op * FM_OP_SIZE + p] = lim(v[op * FM_OP_SIZE + p], s_op_max[p]);
    for (int i = FM_PR1; i < FM_NAME; i++) v[i] = lim(v[i], s_voice_max[i - FM_PR1]);
    for (int op = 1; op <= FM_OPS; op++) v[fm_op_wave(op)] = lim(v[fm_op_wave(op)], FM_WAVE_TYPES - 1);
    for (int i = 0; i < FM_NAME_LEN; i++) {
        uint8_t c = v[FM_NAME + i] & 0x7F;
        v[FM_NAME + i] = (c >= 32 && c < 127) ? c : ' ';
    }
}

void syx_unpack(const uint8_t *b, uint8_t *v)
{
    for (int op = 0; op < FM_OPS; op++) {               /* operator 6 first, in both layouts */
        const uint8_t *s = b + op * 17;
        uint8_t *d = v + op * FM_OP_SIZE;
        for (int k = 0; k < 11; k++) d[k] = s[k];      /* rates, levels, break point, depths */
        d[FM_OP_LC] = s[11] & 3;
        d[FM_OP_RC] = (s[11] >> 2) & 3;
        d[FM_OP_RS] = s[12] & 7;
        d[FM_OP_DET] = (s[12] >> 3) & 15;
        d[FM_OP_AMS] = s[13] & 3;
        d[FM_OP_KVS] = (s[13] >> 2) & 7;
        d[FM_OP_OL] = s[14];
        d[FM_OP_MODE] = s[15] & 1;
        d[FM_OP_FC] = (s[15] >> 1) & 31;
        d[FM_OP_FF] = s[16];
    }
    /* the waves (Sienna's own): in the spare bits 4-6 of each operator's byte 11, but only if the voice
     * carries the mark Sienna writes with them (bits 4-6 of byte 111 set to 5), so stray bits in other
     * banks' spare places never change a sound */
    const bool waves = ((b[111] >> 4) & 7) == 5;
    for (int op = 0; op < FM_OPS; op++) v[FM_WAVES + op] = waves ? (b[op * 17 + 11] >> 4) & 7 : 0;
    for (int k = 0; k < 8; k++) v[FM_PR1 + k] = b[102 + k];   /* pitch envelope */
    v[FM_ALG] = b[110] & 31;
    v[FM_FB] = b[111] & 7;
    v[FM_OKS] = (b[111] >> 3) & 1;
    v[FM_LFS] = b[112];
    v[FM_LFD] = b[113];
    v[FM_LPMD] = b[114];
    v[FM_LAMD] = b[115];
    v[FM_LFKS] = b[116] & 1;
    v[FM_LFW] = (b[116] >> 1) & 7;
    v[FM_LPMS] = (b[116] >> 4) & 7;
    v[FM_TRNSP] = b[117];
    memcpy(v + FM_NAME, b + 118, FM_NAME_LEN);
    syx_sanitise(v);
}

void syx_pack(const uint8_t *v, uint8_t *b)
{
    memset(b, 0, SYX_PACKED_SIZE);
    for (int op = 0; op < FM_OPS; op++) {
        const uint8_t *s = v + op * FM_OP_SIZE;
        uint8_t *d = b + op * 17;
        for (int k = 0; k < 11; k++) d[k] = s[k];
        d[11] = (uint8_t)((s[FM_OP_RC] & 3) << 2 | (s[FM_OP_LC] & 3));
        d[12] = (uint8_t)((s[FM_OP_DET] & 15) << 3 | (s[FM_OP_RS] & 7));
        d[13] = (uint8_t)((s[FM_OP_KVS] & 7) << 2 | (s[FM_OP_AMS] & 3));
        d[14] = s[FM_OP_OL];
        d[15] = (uint8_t)((s[FM_OP_FC] & 31) << 1 | (s[FM_OP_MODE] & 1));
        d[16] = s[FM_OP_FF];
    }
    for (int k = 0; k < 8; k++) b[102 + k] = v[FM_PR1 + k];
    b[110] = v[FM_ALG] & 31;
    b[111] = (uint8_t)((v[FM_OKS] & 1) << 3 | (v[FM_FB] & 7));
    bool waves = false;                                 /* the waves, if any isn't the sine (see syx_unpack) */
    for (int op = 0; op < FM_OPS; op++) if (v[FM_WAVES + op] & 7) waves = true;
    if (waves) {
        b[111] |= 5 << 4;
        for (int op = 0; op < FM_OPS; op++) b[op * 17 + 11] |= (uint8_t)((v[FM_WAVES + op] & 7) << 4);
    }
    b[112] = v[FM_LFS];
    b[113] = v[FM_LFD];
    b[114] = v[FM_LPMD];
    b[115] = v[FM_LAMD];
    b[116] = (uint8_t)((v[FM_LPMS] & 7) << 4 | (v[FM_LFW] & 7) << 1 | (v[FM_LFKS] & 1));
    b[117] = v[FM_TRNSP];
    memcpy(b + 118, v + FM_NAME, FM_NAME_LEN);
}

static uint8_t checksum(const uint8_t *d, size_t n)
{
    unsigned s = 0;
    for (size_t i = 0; i < n; i++) s += d[i] & 0x7F;
    return (uint8_t)((128 - (s & 0x7F)) & 0x7F);
}

void syx_make_bank(const uint8_t (*voices)[FM_VOICE_SIZE], uint8_t *out)
{
    static const uint8_t head[6] = { 0xF0, 0x43, 0x00, 0x09, 0x20, 0x00 };
    memcpy(out, head, 6);
    for (int i = 0; i < SYX_BANK_VOICES; i++) syx_pack(voices[i], out + 6 + i * SYX_PACKED_SIZE);
    out[6 + SYX_BANK_DATA] = checksum(out + 6, SYX_BANK_DATA);
    out[7 + SYX_BANK_DATA] = 0xF7;
}

syx_result_t syx_parse(const uint8_t *d, size_t len, uint8_t (*voices)[FM_VOICE_SIZE], int max)
{
    syx_result_t r = { SYX_BAD, 0, false, true };
    if (!d || max <= 0) return r;
    for (size_t i = 0; i + 6 <= len; i++) {             /* a Yamaha SysEx header, wherever it is */
        if (d[i] != 0xF0 || d[i + 1] != 0x43 || (d[i + 2] & 0xF0) != 0x00) continue;
        if (d[i + 3] == 0x09 && d[i + 4] == 0x20 && d[i + 5] == 0x00) {        /* 32 voices */
            size_t have = len - (i + 6);
            if (have < SYX_BANK_DATA) continue;         /* cut short: look on */
            const uint8_t *p = d + i + 6;
            r.kind = SYX_BANK;
            r.checksum_ok = have > SYX_BANK_DATA && p[SYX_BANK_DATA] == checksum(p, SYX_BANK_DATA);
            for (int v = 0; v < SYX_BANK_VOICES && v < max; v++) syx_unpack(p + v * SYX_PACKED_SIZE, voices[v]);
            r.voices = SYX_BANK_VOICES < max ? SYX_BANK_VOICES : max;
            return r;
        }
        if (d[i + 3] == 0x00 && d[i + 4] == 0x01 && d[i + 5] == 0x1B) {        /* one voice */
            size_t have = len - (i + 6);
            if (have < FM_DX7_SIZE) continue;
            const uint8_t *p = d + i + 6;
            r.kind = SYX_VOICE;
            r.checksum_ok = have > FM_DX7_SIZE && p[FM_DX7_SIZE] == checksum(p, FM_DX7_SIZE);
            memset(voices[0], 0, FM_VOICE_SIZE);        /* (the DX7's 155 bytes: every operator a sine) */
            memcpy(voices[0], p, FM_DX7_SIZE);
            syx_sanitise(voices[0]);
            r.voices = 1;
            return r;
        }
    }
    if (len == SYX_BANK_DATA) {                         /* a bare bank: 32 packed voices and nothing else */
        r.kind = SYX_BANK;
        r.wrapped = false;
        r.checksum_ok = true;                           /* nothing to check */
        for (int v = 0; v < SYX_BANK_VOICES && v < max; v++) syx_unpack(d + v * SYX_PACKED_SIZE, voices[v]);
        r.voices = SYX_BANK_VOICES < max ? SYX_BANK_VOICES : max;
    }
    return r;
}
