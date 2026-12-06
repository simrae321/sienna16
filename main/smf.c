/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* Standard MIDI Files for the loop recorder: see smf.h. */
#include "smf.h"
#include <string.h>

/* ------------------------------------------------------------ writing */
static bool put(FILE *f, const void *b, size_t n) { return fwrite(b, 1, n, f) == n; }
static bool put32(FILE *f, uint32_t v) { const uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; return put(f, b, 4); }
static bool put16(FILE *f, uint16_t v) { const uint8_t b[2] = { (uint8_t)(v >> 8), (uint8_t)v }; return put(f, b, 2); }
static bool vlq(FILE *f, uint32_t v, long *len)
{
    uint8_t b[5];
    int n = 0;
    b[4 - n++] = (uint8_t)(v & 0x7F);
    while ((v >>= 7) && n < 5) b[4 - n++] = (uint8_t)(0x80 | (v & 0x7F));
    *len += n;
    return put(f, b + 5 - n, (size_t)n);
}

#define DRUM_OFF_AFTER (LOOP_PPQ / 4)
#define PENDING 64

bool smf_write(FILE *f, const loop_event_t *ev, int n, int bars, int beats, float bpm)
{
    const uint32_t end = (uint32_t)(bars * beats * LOOP_PPQ);
    bool ok = put(f, "MThd", 4) && put32(f, 6) && put16(f, 0) && put16(f, 1) && put16(f, LOOP_PPQ);
    ok = ok && put(f, "MTrk", 4);
    const long len_at = ftell(f);
    ok = ok && put32(f, 0);                             /* (the track's length: filled in at the end) */
    long len = 0;
    uint32_t now = 0;
    /* the tempo, the time signature, a name */
    const uint32_t us = (uint32_t)(60000000.0f / (bpm > 1.0f ? bpm : 120.0f) + 0.5f);
    const uint8_t tempo[6] = { 0xFF, 0x51, 0x03, (uint8_t)(us >> 16), (uint8_t)(us >> 8), (uint8_t)us };
    const uint8_t sig[7] = { 0xFF, 0x58, 0x04, (uint8_t)beats, 2, 24, 8 };
    static const char name[] = "Sienna 16 loop";
    const uint8_t nm[3] = { 0xFF, 0x03, (uint8_t)(sizeof(name) - 1) };
    ok = ok && vlq(f, 0, &len) && put(f, tempo, 6) && vlq(f, 0, &len) && put(f, sig, 7)
            && vlq(f, 0, &len) && put(f, nm, 3) && put(f, name, sizeof(name) - 1);
    len += 6 + 7 + 3 + (long)sizeof(name) - 1;
    /* the events, with each drum hit's note off a sixteenth later (in its place among them) */
    uint32_t off_at[PENDING];
    uint8_t off_note[PENDING];
    int np = 0;
    for (int i = 0; i <= n && ok; i++) {
        const uint32_t t = i < n ? ev[i].tick : end;
        for (;;) {                                      /* the drum offs due by now, earliest first */
            int k = -1;
            for (int j = 0; j < np; j++) if (off_at[j] <= t && (k < 0 || off_at[j] < off_at[k])) k = j;
            if (k < 0) break;
            const uint8_t m[3] = { 0x89, off_note[k], 0 };
            ok = ok && vlq(f, off_at[k] - now, &len) && put(f, m, 3);
            len += 3;
            now = off_at[k];
            off_at[k] = off_at[--np];
            off_note[k] = off_note[np];
        }
        if (i == n) break;
        const loop_event_t *e = &ev[i];
        const uint8_t m[3] = { e->status, e->d1, e->d2 };
        ok = ok && vlq(f, e->tick - now, &len) && put(f, m, 3);
        len += 3;
        now = e->tick;
        if ((e->status & 0xF0) == 0x90 && (e->status & 0x0F) == LOOP_DRUM_CHANNEL && e->d2 && np < PENDING) {
            uint32_t at = e->tick + DRUM_OFF_AFTER;
            off_at[np] = at < end ? at : end;
            off_note[np++] = e->d1;
        }
    }
    static const uint8_t eot[3] = { 0xFF, 0x2F, 0x00 };   /* the end: the loop's end */
    ok = ok && vlq(f, end > now ? end - now : 0, &len) && put(f, eot, 3);
    len += 3;
    const long at_end = ftell(f);
    ok = ok && fseek(f, len_at, SEEK_SET) == 0 && put32(f, (uint32_t)len) && fseek(f, at_end, SEEK_SET) == 0;
    return ok;
}

/* ------------------------------------------------------------ reading */
typedef struct { const uint8_t *p, *end; bool bad; } rd_t;
static uint32_t rd_vlq(rd_t *r)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        if (r->p >= r->end) { r->bad = true; return 0; }
        const uint8_t b = *r->p++;
        v = (v << 7) | (b & 0x7F);
        if (!(b & 0x80)) return v;
    }
    r->bad = true;
    return v;
}
static uint32_t be32(const uint8_t *b) { return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }
static bool is_on(const loop_event_t *e) { return (e->status & 0xF0) == 0x90 && e->d2; }

int smf_read(const uint8_t *buf, size_t len, loop_event_t *out, int max, smf_info_t *info, char *msg, int cap)
{
    memset(info, 0, sizeof(*info));
    info->beats = 4;
    if (len < 14 || memcmp(buf, "MThd", 4) || be32(buf + 4) < 6) { snprintf(msg, (size_t)cap, "Not a MIDI file"); return -1; }
    const int ntrk = buf[10] << 8 | buf[11];
    const int div = buf[12] << 8 | buf[13];
    if (div & 0x8000 || !div) { snprintf(msg, (size_t)cap, "A MIDI file timed in frames: not read"); return -1; }
    size_t at = 8 + be32(buf + 4);
    int n = 0;
    uint64_t last = 0, eot = 0;                         /* the last event's tick, and the latest track end */
    bool full = false, tempo_set = false, sig_set = false;
    for (int t = 0; t < ntrk && at + 8 <= len; t++) {
        const uint32_t tl = be32(buf + at + 4);
        if (memcmp(buf + at, "MTrk", 4)) { at += 8 + tl; t--; if (at > len) break; continue; }   /* (another kind of chunk) */
        rd_t r = { buf + at + 8, buf + at + 8 + (tl < len - at - 8 ? tl : len - at - 8), false };
        at += 8 + tl;
        uint64_t tick = 0;
        uint8_t run = 0;
        while (r.p < r.end && !r.bad) {
            tick += rd_vlq(&r);
            if (r.p >= r.end) break;
            uint8_t st = *r.p;
            if (st & 0x80) { r.p++; if (st < 0xF0) run = st; }
            else if (run) st = run;
            else { r.bad = true; break; }
            const uint64_t tk = tick * LOOP_PPQ / (uint64_t)div;
            if (st == 0xFF) {                           /* meta */
                if (r.p >= r.end) break;
                const uint8_t type = *r.p++;
                const uint32_t ml = rd_vlq(&r);
                if (r.bad || r.p + ml > r.end) break;
                if (type == 0x51 && ml == 3 && !tempo_set) {
                    const uint32_t us = (uint32_t)r.p[0] << 16 | (uint32_t)r.p[1] << 8 | r.p[2];
                    if (us) info->bpm = 60000000.0f / (float)us;
                    tempo_set = true;
                }
                if (type == 0x58 && ml >= 2 && !sig_set) {
                    if (r.p[1] == 2 && r.p[0] >= 2 && r.p[0] <= 7) info->beats = r.p[0];   /* (beats as quarter notes) */
                    sig_set = true;
                }
                if (type == 0x2F) { if (tk > eot) eot = tk; r.p = r.end; break; }
                r.p += ml;
                continue;
            }
            if (st == 0xF0 || st == 0xF7) {             /* sysex */
                const uint32_t sl = rd_vlq(&r);
                if (r.bad || r.p + sl > r.end) break;
                r.p += sl;
                continue;
            }
            const int kind = st & 0xF0, ch = st & 0x0F;
            const int nd = kind == 0xC0 || kind == 0xD0 ? 1 : 2;
            if (r.p + nd > r.end) break;
            const uint8_t d1 = r.p[0], d2 = nd > 1 ? r.p[1] : 0;
            r.p += nd;
            loop_event_t e = { (uint32_t)tk, 1, 0, d1, d2 };
            if (kind == 0x90 || kind == 0x80) {
                if (ch == LOOP_DRUM_CHANNEL) {          /* the drums: their hits only */
                    if (kind != 0x90 || !d2) continue;
                    e.status = 0x90 | LOOP_DRUM_CHANNEL;
                } else e.status = (uint8_t)kind;
            } else if (kind == 0xB0 && (d1 == 64 || d1 == 1)) e.status = 0xB0;
            else if (kind == 0xE0) e.status = 0xE0;
            else continue;
            if (tk > last) last = tk;
            if (n >= max) { full = true; continue; }
            /* into its place: after everything earlier, offs before ons at the same tick */
            int i = n;
            while (i > 0 && (out[i - 1].tick > e.tick || (out[i - 1].tick == e.tick && !is_on(&e) && is_on(&out[i - 1])))) i--;
            memmove(&out[i + 1], &out[i], (size_t)(n - i) * sizeof(out[0]));
            out[i] = e;
            n++;
        }
    }
    if (!n) { snprintf(msg, (size_t)cap, "No notes in it"); return -1; }
    /* the loop's length: whole bars, 1, 2, 4 or 8 */
    const uint64_t bar = (uint64_t)info->beats * LOOP_PPQ;
    uint64_t L = last + 1 > eot ? last + 1 : eot;      /* (a track ending at the loop's end: that long) */
    int bars = (int)((L + bar - 1) / bar);
    info->bars = bars <= 1 ? 1 : bars <= 2 ? 2 : bars <= 4 ? 4 : 8;
    const uint32_t cut = (uint32_t)(info->bars * bar);
    if (bars > 8 || full) {                             /* longer than a loop: its first 8 bars, notes ended there */
        info->cut = true;
        bool held[128] = { false };
        int k = 0;
        for (int i = 0; i < n; i++) {
            if (out[i].tick >= cut) continue;
            if ((out[i].status & 0x0F) != LOOP_DRUM_CHANNEL && (out[i].status & 0xE0) == 0x80) held[out[i].d1] = is_on(&out[i]);
            out[k++] = out[i];
        }
        n = k;
        for (int note = 0; note < 128 && n < max; note++)
            if (held[note]) out[n++] = (loop_event_t){ cut - 1, 1, 0x80, (uint8_t)note, 0 };
    }
    snprintf(msg, (size_t)cap, "%d bar%s of %d beats%s", info->bars, info->bars == 1 ? "" : "s", info->beats,
             info->cut ? ", cut short" : "");
    return n;
}
