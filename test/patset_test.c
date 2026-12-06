/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of step pattern sets on the card (patset.c): the 8 patterns saved, read back as they were
 * (notes, accents, ties, rests, lengths, note lengths, swing, drums and their accents), loaded in
 * place of the sequencer's, renamed and cleared. See the README for the build line. */
#include "patset.h"
#include "steps.h"
#include "sd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)
bool sd_mount(char *msg, int cap) { (void)msg; (void)cap; return true; }
void sd_unmount(void) {}

static bool same(const pattern_t *a, const pattern_t *b)
{
    if (a->len != b->len || a->gate != b->gate || a->swing != b->swing) return false;
    for (int i = 0; i < STEPS_MAX; i++) {
        if (a->s[i].flags != b->s[i].flags) return false;
        if ((a->s[i].flags & ST_ON) && a->s[i].note != b->s[i].note) return false;   /* (a rest's note isn't kept) */
        if (a->drums[i] != b->drums[i] || a->drum_acc[i] != b->drum_acc[i]) return false;
    }
    return true;
}

int main(void)
{
    if (system("rm -rf " SD_ROOT " && mkdir -p " SD_ROOT "/sienna")) return 1;
    /* note names both ways */
    char b[8];
    patset_note_name(61, b, sizeof(b)); CHECK(!strcmp(b, "C#4"));
    patset_note_name(5, b, sizeof(b)); CHECK(!strcmp(b, "F-1"));
    const char *e;
    CHECK(patset_note_parse("C#4a", &e) == 61 && *e == 'a' && patset_note_parse("F-1", NULL) == 5 && patset_note_parse("Bb2", NULL) == 46);
    CHECK(patset_note_parse("x", NULL) < 0);

    steps_init();                               /* the starting patterns: notes in 1 and 2, drums too */
    pattern_t *p3 = steps_pattern(2);
    p3->len = 7; p3->gate = 85; p3->swing = 66;
    p3->s[0] = (step_t){ 30, ST_ON | ST_ACCENT | ST_TIE };
    p3->s[6] = (step_t){ 100, ST_ON };
    p3->drums[3] = 0x2081; p3->drum_acc[3] = 0x0001;
    pattern_t *p4 = steps_pattern(3);           /* two bars: the second bar's steps and drums kept too */
    p4->len = 32;
    p4->s[25] = (step_t){ 62, ST_ON | ST_ACCENT };
    p4->drums[30] = 0x0005; p4->drum_acc[30] = 0x0004;
    static pattern_t before[STEPS_PATTERNS];
    for (int k = 0; k < STEPS_PATTERNS; k++) before[k] = *steps_pattern(k);
    char msg[96];
    CHECK(!patset_load());                      /* no file yet: all empty */
    CHECK(!patset_get(0)->used);
    CHECK(patset_store(4, NULL, msg, sizeof(msg)));
    printf("%s\n", msg);
    CHECK(!strcmp(patset_get(4)->name, "Set 5"));
    CHECK(patset_rename(4, "Grooves", msg, sizeof(msg)));
    CHECK(patset_load() && patset_get(4)->used && !strcmp(patset_get(4)->name, "Grooves") && !patset_get(3)->used);
    bool all = true;
    for (int k = 0; k < STEPS_PATTERNS; k++) all = all && same(&patset_get(4)->p[k], &before[k]);
    printf("read back from the card: the 8 patterns %s\n", all ? "as they were" : "NOT as they were");
    CHECK(all);
    /* load: in place of the sequencer's, marked to be kept */
    steps_clean(~0u);
    for (int k = 0; k < STEPS_PATTERNS; k++) { memset(steps_pattern(k), 0, sizeof(pattern_t)); steps_pattern(k)->len = 1; }
    patset_apply(4);
    all = true;
    for (int k = 0; k < STEPS_PATTERNS; k++) all = all && same(steps_pattern(k), &before[k]);
    CHECK(all && steps_dirty() == 0xFF);
    /* the file can be written by hand: a pattern left out is empty, accents only on hits */
    FILE *f = fopen(SD_ROOT "/" PATSET_PATH, "a");
    fprintf(f, "\n[set 9]\nname = Hand\np2 = 4 60 50\np2_notes = E2a - G2t A2\np2_drums = 1 0 2 0\np2_accents = 3 0 0 2\n");
    fclose(f);
    CHECK(patset_load() && patset_get(8)->used);
    const pattern_t *h = &patset_get(8)->p[1];
    CHECK(h->len == 4 && h->gate == 60 && h->s[0].note == 40 && h->s[0].flags == (ST_ON | ST_ACCENT) && !h->s[1].flags);
    CHECK(h->s[2].flags == (ST_ON | ST_TIE) && h->s[3].note == 45 && h->drums[0] == 1 && h->drum_acc[0] == 1 && h->drum_acc[3] == 0);
    CHECK(!(patset_get(8)->p[0].s[0].flags & ST_ON) && patset_get(8)->p[0].len == 16);
    CHECK(patset_clear(8, msg, sizeof(msg)) && !patset_get(8)->used);
    CHECK(patset_load() && !patset_get(8)->used && patset_get(4)->used);
    if (system("rm -rf " SD_ROOT)) printf("(couldn't tidy up)\n");
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
