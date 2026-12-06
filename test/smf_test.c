/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of loops as MIDI files (smf.c, loopfile.c) and the loop recorder taking one in
 * (looper_load). See the README for the build line. */
#include "smf.h"
#include "loopfile.h"
#include "looper.h"
#include "sd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

bool sd_mount(char *msg, int cap) { (void)msg; (void)cap; return true; }
void sd_unmount(void) {}

static loop_event_t ev[64], back[LOOP_EVENTS];
static uint8_t file[65536];

static midi_msg_t s_heard[256];
static int s_nheard;
static void emit(const midi_msg_t *m) { if (s_nheard < 256) s_heard[s_nheard++] = *m; }

/* a hand-made file: bytes as given */
static size_t mk(uint8_t *b, const uint8_t *hdr, size_t hl, const uint8_t *t1, size_t l1, const uint8_t *t2, size_t l2)
{
    size_t n = 0;
    memcpy(b, hdr, hl); n += hl;
    memcpy(b + n, "MTrk", 4); n += 4;
    b[n++] = 0; b[n++] = 0; b[n++] = (uint8_t)(l1 >> 8); b[n++] = (uint8_t)l1;
    memcpy(b + n, t1, l1); n += l1;
    if (t2) {
        memcpy(b + n, "MTrk", 4); n += 4;
        b[n++] = 0; b[n++] = 0; b[n++] = (uint8_t)(l2 >> 8); b[n++] = (uint8_t)l2;
        memcpy(b + n, t2, l2); n += l2;
    }
    return n;
}

int main(void)
{
    /* ---- a loop written and read back: every event as it was, its bars, beats and tempo */
    int n = 0;
    ev[n++] = (loop_event_t){ 0, 1, 0x90, 60, 100 };
    ev[n++] = (loop_event_t){ 0, 1, 0x99, 36, 120 };      /* a kick */
    ev[n++] = (loop_event_t){ 240, 1, 0xB0, 64, 127 };
    ev[n++] = (loop_event_t){ 480, 1, 0x80, 60, 0 };
    ev[n++] = (loop_event_t){ 480, 1, 0x90, 64, 90 };
    ev[n++] = (loop_event_t){ 700, 1, 0xE0, 0, 80 };
    ev[n++] = (loop_event_t){ 960, 1, 0x99, 38, 100 };    /* a snare */
    ev[n++] = (loop_event_t){ 1400, 1, 0x80, 64, 0 };
    ev[n++] = (loop_event_t){ 1400, 1, 0xB0, 64, 0 };
    ev[n++] = (loop_event_t){ 2830, 1, 0x99, 42, 80 };    /* a hat near the end: its off cut at the end */
    FILE *f = tmpfile();
    CHECK(smf_write(f, ev, n, 2, 3, 96.0f));
    const long len = ftell(f);
    rewind(f);
    CHECK(fread(file, 1, sizeof(file), f) == (size_t)len);
    fclose(f);
    CHECK(!memcmp(file, "MThd", 4) && file[9] == 0 && file[12] == 480 >> 8);   /* format 0, 480 ticks */
    smf_info_t info;
    char msg[96];
    int got = smf_read(file, (size_t)len, back, LOOP_EVENTS, &info, msg, sizeof(msg));
    printf("written and read back: %d events (%d went in), %s, %.1f BPM\n", got, n, msg, (double)info.bpm);
    CHECK(got == n && info.bars == 2 && info.beats == 3 && info.bpm > 95.9f && info.bpm < 96.1f && !info.cut);
    bool same = got == n;
    for (int i = 0; i < n && same; i++)
        same = back[i].tick == ev[i].tick && back[i].status == ev[i].status && back[i].d1 == ev[i].d1 && back[i].d2 == ev[i].d2;
    CHECK(same);

    /* ---- a DAW's file: format 1, 96 ticks a beat, two tracks, running status, a note on of 0 as an
     *      off, channel 3 (to the keys), channel 10 (drums), a program change and sysex (left out),
     *      3/4 at 90 BPM, a little over five bars (so 8) */
    static const uint8_t hdr[] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 2, 0, 96 };
    static const uint8_t t1[] = { 0, 0xFF, 0x51, 3, 0x0A, 0x2C, 0x2A,     /* 666666 us: 90 BPM */
                                  0, 0xFF, 0x58, 4, 3, 2, 24, 8,
                                  0x83, 0x60, 0xFF, 0x2F, 0 };            /* the end at 480 (5 bars of 3 x 96 = 1440: later) */
    static const uint8_t t2[] = { 0, 0xC2, 5,                              /* program change: left out */
                                  0, 0xF0, 3, 1, 2, 0xF7,                  /* sysex: left out */
                                  0, 0x92, 60, 100,
                                  48, 62, 100,                             /* (running status) */
                                  48, 60, 0,                               /* a note on of 0: an off */
                                  0, 0x99, 36, 110,
                                  10, 0x89, 36, 0,                         /* the drum's off: left out */
                                  0x0A, 0xB2, 7, 100,                      /* volume: left out */
                                  0x8A, 0x4C, 0x82, 62, 0,                 /* off in bar 6 (tick 1472) */
                                  0, 0xFF, 0x2F, 0 };
    size_t fl = mk(file, hdr, sizeof(hdr), t1, sizeof(t1), t2, sizeof(t2));
    got = smf_read(file, fl, back, LOOP_EVENTS, &info, msg, sizeof(msg));
    printf("a DAW's file: %d events, %s, %.0f BPM; first %u %02X %d, last at %u\n", got, msg, (double)info.bpm,
           back[0].tick, back[0].status, back[0].d1, got > 0 ? back[got - 1].tick : 0);
    CHECK(got == 5 && info.beats == 3 && info.bars == 8 && info.bpm > 89.9f && info.bpm < 90.1f);
    CHECK(back[0].tick == 0 && back[0].status == 0x90 && back[0].d1 == 60);
    CHECK(back[1].tick == 240 && back[1].d1 == 62 && back[2].tick == 480 && back[2].status == 0x90 && back[2].d2 == 0);
    CHECK(back[3].status == 0x99 && back[3].d1 == 36);
    CHECK(back[4].tick == (uint32_t)(1472 * 5) && back[4].status == 0x80 && back[4].d1 == 62);

    /* ---- longer than 8 bars: its first 8, the note held across the cut ended there */
    static const uint8_t hdr0[] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0 };   /* 480 */
    static const uint8_t t3[] = { 0, 0x90, 50, 90,
                                  0x81, 0xF0, 0, 0x80, 50, 0,             /* off at 30720: bar 17 of 4/4 */
                                  0, 0xFF, 0x2F, 0 };
    fl = mk(file, hdr0, sizeof(hdr0), t3, sizeof(t3), NULL, 0);
    got = smf_read(file, fl, back, LOOP_EVENTS, &info, msg, sizeof(msg));
    printf("16 bars: %s; %d events, the off at %u\n", msg, got, got > 1 ? back[1].tick : 0);
    CHECK(info.cut && info.bars == 8 && got == 2 && back[1].tick == 8 * 4 * 480 - 1 && back[1].status == 0x80);

    /* ---- not a MIDI file */
    CHECK(smf_read((const uint8_t *)"hello there, not midi", 21, back, LOOP_EVENTS, &info, msg, sizeof(msg)) < 0);
    printf("not one: %s\n", msg);

    /* ---- into the loop recorder: it takes it whole, stopped, and plays it */
    looper_init(48000);
    looper_set_tempo(120);
    looper_set_beats(3);
    looper_set_bars(2);
    looper_load(ev, n);
    CHECK(looper_loading());
    looper_block(64, emit);
    CHECK(!looper_loading());
    loop_status_t st;
    looper_status(&st);
    CHECK(st.events == n && st.state == LOOP_STOPPED && st.passes == 1);
    CHECK(looper_copy(back, LOOP_EVENTS) == n && back[4].d1 == 64);
    looper_play_stop();
    for (int b = 0; b < 48000 * 3 / 64; b++) looper_block(64, emit);
    int ons = 0;
    for (int i = 0; i < s_nheard; i++) if ((s_heard[i].status & 0xF0) == 0x90 && s_heard[i].d2) ons++;
    printf("played: %d note ons and drum hits in 3 s (expected 5 a time round)\n", ons);
    CHECK(ons >= 5);
    looper_undo();                              /* (one layer: undo takes it) */
    looper_block(64, emit);
    looper_status(&st);
    CHECK(st.events == 0);

    /* ---- on the card: saved, listed, loaded back */
    if (system("rm -rf " SD_ROOT " && mkdir -p " SD_ROOT)) return 1;
    looper_play_stop();
    looper_block(64, emit);
    looper_load(ev, n);
    looper_block(64, emit);
    looper_set_tempo(104);
    CHECK(loopfile_save("Groove 1", msg, sizeof(msg)));
    printf("%s\n", msg);
    CHECK(loopfile_exists("Groove 1") && !loopfile_exists("Groove 2"));
    static char names[LOOPFILE_MAX][LOOPFILE_NAME];
    f = fopen(SD_ROOT "/" LOOPS_DIR "/a daw's.mid", "wb");     /* another's file there too */
    fl = mk(file, hdr, sizeof(hdr), t1, sizeof(t1), t2, sizeof(t2));
    fwrite(file, 1, fl, f);
    fclose(f);
    const int nn = loopfile_list(names, LOOPFILE_MAX);
    CHECK(nn == 2 && !strcmp(names[0], "a daw's") && !strcmp(names[1], "Groove 1"));
    looper_clear();
    looper_block(64, emit);
    looper_set_tempo(60);
    looper_set_bars(4);
    CHECK(loopfile_load("Groove 1", msg, sizeof(msg)) && looper_loading());
    looper_block(64, emit);
    looper_status(&st);
    printf("loaded back: %s; %d events, %d bars, %.0f BPM\n", msg, st.events, looper_bars(), (double)looper_tempo());
    CHECK(st.events == n && looper_bars() == 2 && looper_beats() == 3 && (int)(looper_tempo() + 0.5f) == 104);
    CHECK(loopfile_load("a daw's", msg, sizeof(msg)));
    looper_block(64, emit);
    looper_status(&st);
    CHECK(st.events == 5 && looper_bars() == 8 && looper_beats() == 3);
    CHECK(!loopfile_load("nothing here", msg, sizeof(msg)));
    CHECK(!loopfile_save("bad/name", msg, sizeof(msg)));
    looper_clear();
    looper_block(64, emit);
    CHECK(!loopfile_save("Empty", msg, sizeof(msg)));          /* nothing recorded */
    if (system("rm -rf " SD_ROOT)) printf("(couldn't tidy up)\n");

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
